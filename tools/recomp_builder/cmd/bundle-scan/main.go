// SPDX-License-Identifier: GPL-2.0-only

// bundle-scan checks that a packaged app contains nothing derived from the game
// (docs/decisions/0010-distribution-without-game-code.md, section 3). Development tool; it is not
// part of the app.
//
//	bundle-scan --bundle "Persona Dancing Recomp.app" [--game DIR] [--reference FILE ...]
//
// Failures (exit 1): game-like file names, translated-code symbols in Mach-O files, PS4 title ids
// or the game's TITLE/CONTENT_ID outside the allowed project-source folders, game-specific paths,
// and (with --game / --reference) any 64-byte window equal to one in the prepared executable,
// the PRX modules, sce_sys files or the reference files (e.g. guest_image.bin).
// Warnings: developer home-folder and Homebrew paths (privacy, not game content).
package main

import (
	"bytes"
	"debug/macho"
	"encoding/json"
	"flag"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strings"

	"personadancing/recompbuilder/internal/ps4"
)

type finding struct {
	Kind   string `json:"kind"`
	File   string `json:"file"`
	Detail string `json:"detail"`
}

type multi []string

func (m *multi) String() string     { return strings.Join(*m, ",") }
func (m *multi) Set(v string) error { *m = append(*m, v); return nil }

var (
	gameNames = regexp.MustCompile(`(?i)^(eboot\..*|.*\.sfo|.*\.s?prx|guest_image\.bin|pipelines\.bin|code_[0-9]+\.c|icon0\.(png|dds)|pic[0-9]\.(png|dds)|.*\.at9|.*\.pkg|param\.json|npbind\.dat|nptitle\.dat|playgo-.*)$`)
	titleIDs  = regexp.MustCompile(`(CUSA|PCAS|PCJS|PCKS|PLAS|PLJM|PLJS|PCSA|PCSE|PCSG|PCSH)[0-9]{5}`)
	gamePaths = regexp.MustCompile(`local/p3d|local/p5d|intake-[0-9]|extracted/CUSA|generated/p3d|generated/ios|game-files/`)
	// A user's home folder or the checkout in a shared package is an error (the libraries are built with
	// -ffile-prefix-map, so none should remain); Homebrew's prefix names no user and is a warning.
	privacy    = regexp.MustCompile(`/Users/[A-Za-z0-9._-]+|PersonaDancing(?:-recomp|Recomp)/`)
	homebrew   = regexp.MustCompile(`/opt/homebrew`)
	translated = regexp.MustCompile(`^_?(fn_0x[0-9a-f]+|recomp_register_guest_modules|ps4_guest_main|recomp_module_exports_[0-9]+|recomp_module_init_[0-9]+|recomp_dispatch)$`)
	// Project source and notices, the same text as in the public repository; they name the game the
	// project targets in comments and documentation.
	sourceTrees = []string{"Contents/Resources/toolchain/pkg/runtime/", "Contents/Resources/toolchain/macos/include/ps4gpu/",
		"Contents/Resources/profiles/", "Contents/Resources/licenses/Project/"}
)

// privacyAllowlist: developer paths a shared package may keep, by file (path suffix), the exact text and
// the reason. It is empty: the packager strips the build folders with -ffile-prefix-map.
var privacyAllowlist = []struct{ suffix, text, reason string }{}

// privacyAllowed reports whether a developer path in file rel is allowlisted.
func privacyAllowed(rel, text string) bool {
	for _, entry := range privacyAllowlist {
		if strings.HasSuffix(rel, entry.suffix) && entry.text == text {
			return true
		}
	}
	return false
}

// A shared run of at least failRun bytes, or failTotal bytes of shared runs in one file, fails. Smaller
// runs are reported as warnings: the game links common third-party code and data (libc, FreeType,
// zlib/CRC tables, license texts) that the bundled libraries contain too.
const (
	failRun   = 4096
	failTotal = 64 << 10
)

const (
	window = 64
	stride = 32
	base   = 1099511628211 // FNV prime as the polynomial base; arithmetic mod 2^64
)

type location struct {
	source int
	offset int
}

type index struct {
	sources []string
	data    [][]byte
	windows map[uint64]location
	pow     uint64 // base^(window-1)
}

func hashWindow(data []byte) uint64 {
	var h uint64
	for _, b := range data {
		h = h*base + uint64(b)
	}
	return h
}

// distinct reports whether a window is varied enough to be meaningful (no zero runs, fills or
// short repeated patterns).
func distinct(data []byte) bool {
	var seen [256]bool
	count := 0
	for _, b := range data {
		if !seen[b] {
			seen[b] = true
			count++
		}
	}
	return count >= 20
}

func newIndex() *index {
	pow := uint64(1)
	for i := 0; i < window-1; i++ {
		pow *= base
	}
	return &index{windows: map[uint64]location{}, pow: pow}
}

func (x *index) add(name string, data []byte) {
	source := len(x.sources)
	x.sources = append(x.sources, name)
	x.data = append(x.data, data)
	for offset := 0; offset+window <= len(data); offset += stride {
		w := data[offset : offset+window]
		if distinct(w) {
			if _, ok := x.windows[hashWindow(w)]; !ok {
				x.windows[hashWindow(w)] = location{source, offset}
			}
		}
	}
}

type match struct {
	text string
	size int
}

// scan returns confirmed matches (whole shared runs) of data against the index.
func (x *index) scan(data []byte, limit int) []match {
	if len(data) < window || len(x.windows) == 0 {
		return nil
	}
	var matches []match
	h := hashWindow(data[:window])
	for offset := 0; ; offset++ {
		if loc, ok := x.windows[h]; ok {
			if bytes.Equal(data[offset:offset+window], x.data[loc.source][loc.offset:loc.offset+window]) {
				// Extend to the whole shared run for the report.
				start, end := 0, window
				for offset-start-1 >= 0 && loc.offset-start-1 >= 0 && data[offset-start-1] == x.data[loc.source][loc.offset-start-1] {
					start++
				}
				for offset+end < len(data) && loc.offset+end < len(x.data[loc.source]) && data[offset+end] == x.data[loc.source][loc.offset+end] {
					end++
				}
				matches = append(matches, match{fmt.Sprintf("bytes %#x..%#x equal %s at %#x (%d bytes)",
					offset-start, offset+end, x.sources[loc.source], loc.offset-start, start+end), start + end})
				if len(matches) >= limit {
					return matches
				}
				offset += end - 1
				if offset+window >= len(data) {
					return matches
				}
				h = hashWindow(data[offset+1 : offset+1+window])
				continue
			}
		}
		if offset+window >= len(data) {
			return matches
		}
		h = (h-uint64(data[offset])*x.pow)*base + uint64(data[offset+window])
	}
}

func isMachO(data []byte) bool {
	if len(data) < 4 {
		return false
	}
	switch string(data[:4]) {
	case "\xcf\xfa\xed\xfe", "\xce\xfa\xed\xfe", "\xca\xfe\xba\xbe", "\xca\xfe\xba\xbf":
		return true
	}
	return bytes.HasPrefix(data, []byte("!<arch>\n"))
}

func definedSymbols(path string, data []byte) []string {
	if bytes.HasPrefix(data, []byte("!<arch>\n")) {
		out, err := exec.Command("/usr/bin/nm", "-U", "-j", path).Output()
		if err != nil {
			return nil
		}
		return strings.Fields(string(out))
	}
	file, err := macho.Open(path)
	if err != nil {
		fat, ferr := macho.OpenFat(path)
		if ferr != nil {
			return nil
		}
		defer fat.Close()
		var names []string
		for _, arch := range fat.Arches {
			names = append(names, symbols(arch.File)...)
		}
		return names
	}
	defer file.Close()
	return symbols(file)
}

func symbols(file *macho.File) []string {
	if file.Symtab == nil {
		return nil
	}
	var names []string
	for _, symbol := range file.Symtab.Syms {
		if symbol.Type&0x0e != 0 { // N_SECT etc.: defined
			names = append(names, symbol.Name)
		}
	}
	return names
}

func main() {
	bundle := flag.String("bundle", "", "app bundle to scan")
	game := flag.String("game", "", "local game folder: its identity strings and bytes are searched for")
	var references multi
	flag.Var(&references, "reference", "game-derived file whose bytes must not appear (repeatable)")
	flag.Parse()
	if *bundle == "" {
		fmt.Fprintln(os.Stderr, "usage: bundle-scan --bundle APP [--game DIR] [--reference FILE ...]")
		os.Exit(2)
	}
	var failures, warnings []finding
	idx := newIndex()
	gameStrings := []string{}
	if *game != "" {
		if data, err := os.ReadFile(filepath.Join(*game, "sce_sys/param.sfo")); err == nil {
			if sfo, err := ps4.ParseSFO(data); err == nil {
				for _, key := range []string{"TITLE", "CONTENT_ID", "TITLE_ID"} {
					if value := strings.TrimSpace(sfo[key].Text); len(value) >= 6 {
						gameStrings = append(gameStrings, value)
					}
				}
				for _, part := range strings.Split(sfo["TITLE"].Text, ":") {
					if part = strings.TrimSpace(part); len(part) >= 10 {
						gameStrings = append(gameStrings, part)
					}
				}
			}
		}
		if data, err := os.ReadFile(filepath.Join(*game, "eboot.bin")); err == nil {
			if image, err := ps4.PlaintextImage(data); err == nil {
				idx.add("prepared eboot.elf", image.ELF)
			}
			idx.add("eboot.bin", data)
		}
		for _, pattern := range []string{"sce_module/*", "sce_sys/*"} {
			paths, _ := filepath.Glob(filepath.Join(*game, pattern))
			for _, path := range paths {
				if info, err := os.Stat(path); err == nil && info.Mode().IsRegular() && info.Size() < 64<<20 {
					data, _ := os.ReadFile(path)
					idx.add(filepath.Join(filepath.Base(filepath.Dir(path)), filepath.Base(path)), data)
					if strings.HasSuffix(path, ".prx") || strings.HasSuffix(path, ".sprx") {
						if image, err := ps4.PlaintextImage(data); err == nil {
							idx.add(filepath.Base(path)+" (prepared)", image.ELF)
						}
					}
				}
			}
		}
	}
	for _, ref := range references {
		data, err := os.ReadFile(ref)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(2)
		}
		idx.add(filepath.Base(ref), data)
	}
	files, total := 0, int64(0)
	err := filepath.WalkDir(*bundle, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		rel, _ := filepath.Rel(*bundle, path)
		if gameNames.MatchString(entry.Name()) || strings.EqualFold(entry.Name(), "sce_sys") || strings.EqualFold(entry.Name(), "sce_module") {
			failures = append(failures, finding{"game-file-name", rel, entry.Name()})
		}
		if entry.IsDir() || entry.Type()&fs.ModeSymlink != 0 {
			return nil
		}
		data, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		files++
		total += int64(len(data))
		inSource := false
		for _, tree := range sourceTrees {
			if strings.HasPrefix(filepath.ToSlash(rel)+"/", tree) || strings.HasPrefix(filepath.ToSlash(rel), tree) {
				inSource = true
			}
		}
		if !inSource {
			if m := titleIDs.Find(data); m != nil {
				failures = append(failures, finding{"title-id", rel, string(m)})
			}
			for _, s := range gameStrings {
				if bytes.Contains(data, []byte(s)) {
					failures = append(failures, finding{"game-string", rel, s})
				}
			}
		}
		if m := gamePaths.Find(data); m != nil {
			failures = append(failures, finding{"game-path", rel, string(m)})
		}
		if m := privacy.FindAll(data, -1); len(m) > 0 {
			kinds := map[string]bool{}
			allowed := 0
			for _, item := range m {
				if privacyAllowed(rel, string(item)) {
					allowed++
				} else {
					kinds[string(item)] = true
				}
			}
			if len(kinds) > 0 {
				list := []string{}
				for k := range kinds {
					list = append(list, k)
				}
				sort.Strings(list)
				failures = append(failures, finding{"developer-path", rel, fmt.Sprintf("%d occurrences: %s", len(m)-allowed, strings.Join(list, ", "))})
			}
		}
		if m := homebrew.FindAll(data, -1); len(m) > 0 {
			warnings = append(warnings, finding{"homebrew-path", rel, fmt.Sprintf("%d occurrences of %s", len(m), m[0])})
		}
		if isMachO(data) {
			for _, name := range definedSymbols(path, data) {
				if translated.MatchString(name) {
					failures = append(failures, finding{"translated-symbol", rel, name})
					break
				}
			}
		}
		matches := idx.scan(data, 100000)
		largest, sum := 0, 0
		for _, m := range matches {
			largest, sum = max(largest, m.size), sum+m.size
		}
		if len(matches) > 0 {
			sort.Slice(matches, func(i, j int) bool { return matches[i].size > matches[j].size })
			top := []string{}
			for _, m := range matches[:min(3, len(matches))] {
				top = append(top, m.text)
			}
			item := finding{"game-bytes", rel, fmt.Sprintf("%d shared runs, %d bytes, largest %d: %s", len(matches), sum, largest,
				strings.Join(top, "; "))}
			if largest >= failRun || sum >= failTotal {
				failures = append(failures, item)
			} else {
				item.Kind = "shared-bytes"
				warnings = append(warnings, item)
			}
		}
		return nil
	})
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	report := map[string]any{"bundle": *bundle, "files": files, "bytes": total, "reference_sources": idx.sources,
		"reference_windows": len(idx.windows), "game_strings_checked": len(gameStrings),
		"failures": failures, "warnings": warnings, "ok": len(failures) == 0}
	data, _ := json.MarshalIndent(report, "", "  ")
	fmt.Println(string(data))
	if len(failures) > 0 {
		os.Exit(1)
	}
}
