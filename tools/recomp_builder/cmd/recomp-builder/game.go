// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"syscall"

	"personadancing/recompbuilder/internal/ninja"
	"personadancing/recompbuilder/internal/ps4"
)

// Profile is Resources/profiles/<TITLE_ID>/profile.json: one supported executable.
type Profile struct {
	TitleID       string `json:"title_id"`
	Name          string `json:"name"`
	ELFSHA256     string `json:"prepared_elf_sha256"`
	Hooks         string `json:"hooks"`
	IOSAppName    string `json:"ios_app_name"`
	IOSBundleID   string `json:"ios_bundle_id"`
	Optimization  string `json:"optimization"`
	SupportedNote string `json:"supported_note"`
	OtherGame     string `json:"other_game"` // name of the game whose songs can be added
	// Grafts: title ID of another game -> the file that says which of its functions to copy.
	Grafts map[string]string `json:"grafts"`
	// Persona4: title ID of Persona 4: Dancing All Night, where its songs can be added. Only profiles may hold title
	// IDs; bundle-scan refuses an app with one in a program.
	Persona4 string `json:"persona4_title_id"`
	// Persona4Hooks: the hooks in the functions copied from it, next to this profile.
	Persona4Hooks string `json:"persona4_hooks"`
	dir           string
}

// GameInfo is a validated game folder.
type GameInfo struct {
	Dir      string
	TitleID  string
	Title    string
	AppVer   string
	Profile  *Profile
	Image    *ps4.Image
	EbootSHA string
}

func (g *GameInfo) fields() map[string]any {
	return map[string]any{"dir": g.Dir, "title_id": g.TitleID, "title": g.Title, "app_ver": g.AppVer, "other_game": g.Profile.OtherGame,
		"container": g.Image.Container, "prepared_elf_sha256": g.Image.SHA256()}
}

func defaultSupport() string {
	home, _ := os.UserHomeDir()
	return filepath.Join(home, "Library/Application Support/PS4Recomp")
}

// defaultJobs: one compiler per performance core (the generated files are large; efficiency
// cores slow the last jobs), at most one per 2 GB of memory.
func defaultJobs() int {
	jobs := runtime.NumCPU()
	if out, err := exec.Command("/usr/sbin/sysctl", "-n", "hw.perflevel0.physicalcpu").Output(); err == nil {
		if n, err := strconv.Atoi(strings.TrimSpace(string(out))); err == nil && n > 0 {
			jobs = n
		}
	}
	if out, err := exec.Command("/usr/sbin/sysctl", "-n", "hw.memsize").Output(); err == nil {
		if bytes, err := strconv.ParseUint(strings.TrimSpace(string(out)), 10, 64); err == nil {
			jobs = max(1, min(jobs, int(bytes/(2<<30))))
		}
	}
	return max(1, jobs)
}

func loadProfiles(resources string) (map[string]*Profile, error) {
	profiles := map[string]*Profile{}
	entries, err := os.ReadDir(filepath.Join(resources, "profiles"))
	if err != nil {
		return nil, &userError{"broken-app", "The app's profiles are missing (" + err.Error() + "); reinstall the app."}
	}
	for _, entry := range entries {
		dir := filepath.Join(resources, "profiles", entry.Name())
		data, err := os.ReadFile(filepath.Join(dir, "profile.json"))
		if err != nil {
			continue
		}
		profile := &Profile{dir: dir}
		if err := json.Unmarshal(data, profile); err != nil || profile.TitleID == "" {
			return nil, &userError{"broken-app", "Unreadable profile " + dir}
		}
		profiles[profile.TitleID] = profile
	}
	return profiles, nil
}

var titleIDPattern = regexp.MustCompile(`^[A-Z]{4}[0-9]{5}$`)

// readGameFolder reads the identity of an extracted game folder from its param.sfo.
func readGameFolder(dir string) (*GameInfo, error) {
	if dir == "" {
		return nil, &userError{"no-folder", "Choose the decrypted game folder."}
	}
	stat, err := os.Stat(dir)
	if err != nil {
		return nil, &userError{"no-folder", "The game folder cannot be read: " + err.Error()}
	}
	if !stat.IsDir() {
		if strings.EqualFold(filepath.Ext(dir), ".pkg") {
			return nil, &userError{"package", "This is a .pkg package. Extract it first and choose the folder that contains eboot.bin and sce_sys."}
		}
		return nil, &userError{"not-game", "Choose a folder, not a file."}
	}
	_, ebootErr := os.Stat(filepath.Join(dir, "eboot.bin"))
	sfoData, sfoErr := os.ReadFile(filepath.Join(dir, "sce_sys/param.sfo"))
	if ebootErr != nil || sfoErr != nil {
		missing := []string{}
		if ebootErr != nil {
			missing = append(missing, "eboot.bin")
		}
		if sfoErr != nil {
			missing = append(missing, "sce_sys/param.sfo")
		}
		hint := ""
		if pkgs, _ := filepath.Glob(filepath.Join(dir, "*.pkg")); len(pkgs) > 0 {
			hint = " The folder contains a .pkg package: extract it first."
		} else if sub := findGameBelow(dir); sub != "" {
			hint = " Did you mean " + sub + "?"
		}
		return nil, &userError{"not-game", "This folder is not an extracted PS4 game: " + strings.Join(missing, " and ") +
			" missing." + hint}
	}
	sfo, err := ps4.ParseSFO(sfoData)
	if err != nil {
		return nil, &userError{"not-game", "sce_sys/param.sfo is not readable: " + err.Error()}
	}
	info := &GameInfo{Dir: dir, TitleID: sfo["TITLE_ID"].Text, Title: strings.TrimSpace(sfo["TITLE"].Text),
		AppVer: sfo["APP_VER"].Text}
	if !titleIDPattern.MatchString(info.TitleID) {
		return nil, &userError{"not-game", fmt.Sprintf("param.sfo has no usable TITLE_ID (%q).", info.TitleID)}
	}
	return info, nil
}

// checkGame validates a decrypted game folder against the bundled profiles.
func checkGame(dir, resources string) (*GameInfo, error) {
	info, err := readGameFolder(dir)
	if err != nil {
		return nil, err
	}
	profiles, err := loadProfiles(resources)
	if err != nil {
		return nil, err
	}
	profile := profiles[info.TitleID]
	if profile == nil {
		supported := []string{}
		for id, p := range profiles {
			supported = append(supported, p.Name+" ("+id+")")
		}
		sort.Strings(supported)
		return nil, &userError{"unsupported-title", fmt.Sprintf("%s (%s) is not supported by this app. Supported: %s.",
			info.Title, info.TitleID, strings.Join(supported, ", "))}
	}
	info.Profile = profile
	data, err := os.ReadFile(filepath.Join(dir, "eboot.bin"))
	if err != nil {
		return nil, &userError{"not-game", "eboot.bin cannot be read: " + err.Error()}
	}
	sum := sha256.Sum256(data)
	info.EbootSHA = hex.EncodeToString(sum[:])
	image, err := ps4.ExecutableImage(data)
	if err != nil {
		var fe *ps4.FormatError
		if errors.As(err, &fe) && (strings.Contains(fe.Msg, "encrypted") || strings.Contains(fe.Msg, "not backed by plaintext") ||
			strings.Contains(fe.Msg, "Unsupported executable magic")) {
			return nil, &userError{"encrypted", "eboot.bin is encrypted or not a PS4 executable (" + err.Error() +
				"). This app needs decrypted game files: dump the game with a decrypting dump tool."}
		}
		return nil, &userError{"bad-executable", "eboot.bin is not a supported executable: " + err.Error()}
	}
	info.Image = image
	if image.SHA256() != profile.ELFSHA256 {
		return nil, &userError{"unsupported-version", fmt.Sprintf(
			"This copy of %s (%s, version %s) has a different executable than the one this app supports. %s",
			info.Title, info.TitleID, info.AppVer, profile.SupportedNote)}
	}
	return info, nil
}

// findGameBelow returns a subfolder (two levels deep at most) that looks like an extracted game.
func findGameBelow(dir string) string {
	for _, pattern := range []string{"*", "*/*"} {
		matches, _ := filepath.Glob(filepath.Join(dir, pattern, "sce_sys/param.sfo"))
		for _, sfo := range matches {
			sub := filepath.Dir(filepath.Dir(sfo))
			if _, err := os.Stat(filepath.Join(sub, "eboot.bin")); err == nil {
				return sub
			}
		}
	}
	return ""
}

// inputHashes: SHA-256 of eboot.bin, param.sfo and every sce_module file (the translator inputs).
func inputHashes(dir string) (map[string]string, error) {
	hashes := map[string]string{}
	paths := []string{"eboot.bin", "sce_sys/param.sfo"}
	modules, _ := filepath.Glob(filepath.Join(dir, "sce_module", "*"))
	for _, module := range modules {
		paths = append(paths, filepath.Join("sce_module", filepath.Base(module)))
	}
	for _, rel := range paths {
		digest, err := fileSHA256(filepath.Join(dir, rel))
		if err != nil {
			return nil, err
		}
		hashes[rel] = digest
	}
	return hashes, nil
}

func fileSHA256(path string) (string, error) {
	file, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer file.Close()
	hash := sha256.New()
	if _, err := io.Copy(hash, file); err != nil {
		return "", err
	}
	return hex.EncodeToString(hash.Sum(nil)), nil
}

// Toolchain is Resources/toolchain/manifest.json.
type Toolchain struct {
	ID           string         `json:"toolchain_id"`
	MacOSTarget  string         `json:"macos_target"`
	IOSTarget    string         `json:"ios_target"`
	HasIOS       bool           `json:"ios"`
	Revisions    map[string]any `json:"revisions"`
	MacOSGPULink []string       `json:"macos_gpu_link"`
	IOSGPULink   []string       `json:"ios_gpu_link"`
	dir          string
}

func loadToolchain(resources string) (*Toolchain, error) {
	dir := filepath.Join(resources, "toolchain")
	data, err := os.ReadFile(filepath.Join(dir, "manifest.json"))
	if err != nil {
		return nil, &userError{"broken-app", "The app's build toolchain is missing; reinstall the app."}
	}
	tc := &Toolchain{dir: dir}
	if err := json.Unmarshal(data, tc); err != nil || tc.ID == "" {
		return nil, &userError{"broken-app", "The app's build toolchain manifest is unreadable; reinstall the app."}
	}
	return tc, nil
}

// expand resolves "@toolchain/..." in manifest link entries against ref, the toolchain path the
// build commands use.
func (t *Toolchain) expand(items []string, ref string) []string {
	out := make([]string, len(items))
	for i, item := range items {
		out[i] = strings.Replace(item, "@toolchain", ref, 1)
	}
	return out
}

// toolchainRef: build.ninja commands are shell strings and the translator writes absolute paths
// unquoted, but the app ("Persona Dancing Recomp.app") and the support folder ("Application
// Support") contain spaces. A symlink in the build folder gives the toolchain a space-free relative
// path; the commands run in that folder. Returns the rewritten build.ninja text.
func (t *Toolchain) toolchainRef(src, text string) (string, string, error) {
	const ref = ".toolchain"
	link := filepath.Join(src, ref)
	_ = os.Remove(link)
	if err := os.Symlink(t.dir, link); err != nil {
		return "", "", err
	}
	text = strings.ReplaceAll(text, t.dir+"/", ref+"/")
	if strings.Contains(text, t.dir) {
		return "", "", fmt.Errorf("build.ninja refers to the toolchain in an unexpected form")
	}
	return text, ref, nil
}

// Stamp is app-build/current/stamp.json.
type Stamp struct {
	Key        map[string]any `json:"key"`
	TitleID    string         `json:"title_id"`
	Title      string         `json:"title"`
	Executable string         `json:"executable"` // relative to the build folder
	WorkingDir string         `json:"working_dir"`
	Seconds    map[string]any `json:"stage_seconds"`
	Jobs       int            `json:"jobs"`
}

// otherGame is the other game whose own display functions this build gets (the translator's pkg/graft): the one
// chosen in the title's config.toml. nil without one, and when its executable is not the supported one: its songs
// then play with this game's display.
func otherGame(game *GameInfo, resources, support string) *GameInfo {
	data, err := os.ReadFile(filepath.Join(titleDir(support, game.TitleID), "config.toml"))
	if err != nil {
		return nil
	}
	folder := getTOMLString(string(data), "otherGame", "folder")
	if folder == "" {
		return nil
	}
	other, err := checkGame(folder, resources)
	if err != nil || other.TitleID == game.TitleID || game.Profile.Grafts[other.TitleID] == "" {
		return nil
	}
	return other
}

// persona4 is the prepared executable of Persona 4: Dancing All Night, whose own display functions this build gets for
// its songs: the one chosen in the title's config.toml. nil without one, and when it cannot be used: its songs are then
// not added.
func persona4(game *GameInfo, support string) *ps4.Image {
	data, err := os.ReadFile(filepath.Join(titleDir(support, game.TitleID), "config.toml"))
	if err != nil {
		return nil
	}
	folder := getTOMLString(string(data), "persona4", "folder")
	if folder == "" {
		return nil
	}
	image, err := checkPersona4(folder, game.Profile)
	if err != nil {
		return nil
	}
	return image
}

// checkPersona4 accepts an extracted folder of the version whose functions the profile can copy: unlike the other
// game's, its songs need them.
func checkPersona4(dir string, profile *Profile) (*ps4.Image, error) {
	info, err := readGameFolder(dir)
	if err != nil {
		return nil, err
	}
	if profile.Grafts[profile.Persona4] == "" {
		return nil, &userError{"unsupported-title", "Persona 4's songs cannot be added to " + profile.Name + " yet."}
	}
	if info.TitleID != profile.Persona4 {
		return nil, &userError{"unsupported-title", fmt.Sprintf("This is %s (%s), not Persona 4: Dancing All Night (%s).",
			info.Title, info.TitleID, profile.Persona4)}
	}
	data, err := os.ReadFile(filepath.Join(profile.dir, profile.Grafts[profile.Persona4]))
	var graft struct {
		From string `json:"from_executable_sha256"`
	}
	if err != nil || json.Unmarshal(data, &graft) != nil || graft.From == "" {
		return nil, &userError{"broken-app", "The app's profile of Persona 4 is unreadable; reinstall the app."}
	}
	eboot, err := os.ReadFile(filepath.Join(dir, "eboot.bin"))
	if err != nil {
		return nil, &userError{"not-game", "eboot.bin cannot be read: " + err.Error()}
	}
	image, err := ps4.ExecutableImage(eboot)
	if err != nil {
		return nil, &userError{"encrypted", "eboot.bin of Persona 4 is encrypted or not a PS4 executable (" + err.Error() + ")."}
	}
	if image.SHA256() != graft.From {
		return nil, &userError{"unsupported-version", fmt.Sprintf(
			"This copy of Persona 4 (version %s) has a different executable than the one this app supports (version 01.00).", info.AppVer)}
	}
	return image, nil
}

func rebuildKey(game, other *GameInfo, four *ps4.Image, tc *Toolchain, appVersion string) (map[string]any, error) {
	hashes, err := inputHashes(game.Dir)
	if err != nil {
		return nil, err
	}
	display := ""
	if other != nil {
		display = other.Image.SHA256()
	}
	fourth := ""
	if four != nil {
		fourth = four.SHA256()
	}
	return map[string]any{"app_version": appVersion, "builder_version": Version, "toolchain_id": tc.ID,
		"profile": game.TitleID, "prepared_elf_sha256": game.Profile.ELFSHA256,
		"optimization": game.Profile.Optimization, "inputs": hashes, "other_game": display, "persona4": fourth}, nil
}

func titleDir(support, titleID string) string { return filepath.Join(support, titleID) }

func readStamp(path string) (*Stamp, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	stamp := &Stamp{}
	return stamp, json.Unmarshal(data, stamp)
}

func sameKey(a, b map[string]any) bool {
	x, _ := json.Marshal(a)
	y, _ := json.Marshal(b)
	return string(x) == string(y)
}

// status reports whether the current build matches the game folder and this app.
func status(gameDir, resources, support, appVersion string) int {
	game, err := checkGame(gameDir, resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	tc, err := loadToolchain(resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	key, err := rebuildKey(game, otherGame(game, resources, support), persona4(game, support), tc, appVersion)
	if err != nil {
		return failWith(err, "check", "")
	}
	current := filepath.Join(titleDir(support, game.TitleID), "app-build", "current")
	fields := game.fields()
	fields["build_dir"] = current
	if config, err := os.ReadFile(filepath.Join(titleDir(support, game.TitleID), "config.toml")); err == nil {
		for name, key := range folderKeys {
			fields[name] = getTOMLString(string(config), key[0], key[1])
		}
		fields["menus"] = getTOMLString(string(config), "display", "menuLook")
	}
	stamp, err := readStamp(filepath.Join(current, "stamp.json"))
	switch {
	case err != nil:
		fields["state"], fields["reason"] = "missing", "The game has not been built yet."
	case !sameKey(stamp.Key, key):
		fields["state"], fields["reason"] = "stale", staleReason(stamp.Key, key)
	default:
		exe := filepath.Join(current, stamp.Executable)
		if _, err := os.Stat(exe); err != nil {
			fields["state"], fields["reason"] = "missing", "The built game is incomplete."
		} else {
			fields["state"] = "ready"
			fields["executable"] = exe
			fields["working_dir"] = filepath.Join(current, stamp.WorkingDir)
		}
	}
	emit("status", fields)
	return 0
}

func staleReason(old, now map[string]any) string {
	for _, field := range []string{"app_version", "builder_version", "toolchain_id"} {
		if fmt.Sprint(old[field]) != fmt.Sprint(now[field]) {
			return "The app was updated; the game is built again."
		}
	}
	if fmt.Sprint(old["other_game"]) != fmt.Sprint(now["other_game"]) {
		return "The other game was added or changed; the game is built again."
	}
	if fmt.Sprint(old["persona4"]) != fmt.Sprint(now["persona4"]) {
		return "Persona 4 was added or removed; the game is built again."
	}
	return "The game files changed; the game is built again."
}

// folders are the choices of set-folders; an empty one leaves its key as it is. clear names the ones to empty.
type folders struct {
	dlc, saves, otherGame, otherDLC, menus, clear string
	persona4, persona4DLC, persona4Japanese       string
}

// folderKeys are the folders' names in events and --clear, with their section and key in config.toml.
var folderKeys = map[string][2]string{"dlc": {"dlc", "folder"}, "saves": {"saves", "folder"},
	"other-game": {"otherGame", "folder"}, "other-dlc": {"otherGame", "dlcFolder"},
	"persona4": {"persona4", "folder"}, "persona4-dlc": {"persona4", "dlcFolder"}, "persona4-japanese": {"persona4", "japaneseFolder"}}

// setFolders writes the folders into the title's config.toml, the keys the in-game menu and the
// game read (folderKeys).
func setFolders(gameDir, resources, support string, chosen folders) int {
	game, err := checkGame(gameDir, resources)
	if err == nil && chosen.otherGame != "" {
		err = checkOtherGame(chosen.otherGame, game.TitleID, resources)
	}
	if err == nil && chosen.persona4 != "" {
		_, err = checkPersona4(chosen.persona4, game.Profile)
	}
	if err == nil && chosen.persona4Japanese != "" { // only its sounds are used, whatever its executable is
		var info *GameInfo
		if info, err = readGameFolder(chosen.persona4Japanese); err == nil && info.TitleID != game.Profile.Persona4 {
			err = &userError{"unsupported-title", "This is " + info.Title + ", not Persona 4: Dancing All Night."}
		}
	}
	if err == nil && chosen.menus != "" && chosen.menus != "auto" && chosen.menus != "p3" && chosen.menus != "p5" {
		err = &userError{"settings", "Unknown menu style " + chosen.menus + "."}
	}
	cleared := strings.FieldsFunc(chosen.clear, func(r rune) bool { return r == ',' })
	for _, name := range cleared {
		if _, known := folderKeys[name]; err == nil && !known {
			err = &userError{"settings", "Unknown folder " + name + "."}
		}
	}
	for _, dir := range []string{chosen.dlc, chosen.otherDLC, chosen.persona4DLC} {
		if err == nil && dir != "" {
			err = checkDLC(dir)
		}
	}
	if err != nil {
		return failWith(err, "settings", "")
	}
	path := filepath.Join(titleDir(support, game.TitleID), "config.toml")
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return failWith(err, "settings", "")
	}
	text := ""
	if data, err := os.ReadFile(path); err == nil {
		text = string(data)
	}
	for _, item := range [][3]string{{"dlc", "folder", chosen.dlc}, {"saves", "folder", chosen.saves},
		{"otherGame", "folder", chosen.otherGame}, {"otherGame", "dlcFolder", chosen.otherDLC},
		{"persona4", "folder", chosen.persona4}, {"persona4", "dlcFolder", chosen.persona4DLC},
		{"persona4", "japaneseFolder", chosen.persona4Japanese}, {"display", "menuLook", chosen.menus}} {
		if item[2] != "" {
			text = setTOMLString(text, item[0], item[1], item[2])
		}
	}
	for _, name := range cleared {
		if key := folderKeys[name]; getTOMLString(text, key[0], key[1]) != "" {
			text = setTOMLString(text, key[0], key[1], "")
		}
	}
	if err := os.WriteFile(path, []byte(text), 0o644); err != nil {
		return failWith(err, "settings", "")
	}
	emit("settings", map[string]any{"config": path})
	return 0
}

// checkOtherGame accepts an extracted folder of another supported game. Only its data is read, so
// its executable may be any version.
func checkOtherGame(dir, titleID, resources string) error {
	info, err := readGameFolder(dir)
	if err != nil {
		return err
	}
	profiles, err := loadProfiles(resources)
	if err != nil {
		return err
	}
	if info.TitleID == titleID {
		return &userError{"same-game", "The other game's folder is this game again (" + titleID + "). Choose the other game's folder."}
	}
	if profiles[info.TitleID] == nil {
		return &userError{"unsupported-title", fmt.Sprintf("Songs of %s (%s) cannot be added.", info.Title, info.TitleID)}
	}
	return nil
}

// checkDLC refuses a folder of packages that were not extracted: the game would list no add-ons.
func checkDLC(dir string) error {
	if info, err := os.Stat(dir); err != nil || !info.IsDir() {
		return &userError{"no-folder", "The DLC folder " + dir + " does not exist."}
	}
	packages, _ := filepath.Glob(filepath.Join(dir, "*.pkg"))
	extracted, _ := filepath.Glob(filepath.Join(dir, "*", "sce_sys", "param.sfo"))
	if len(packages) > 0 && len(extracted) == 0 {
		return &userError{"package", "The DLC folder " + dir + " contains .pkg packages. Extract them first, one folder per add-on."}
	}
	return nil
}

func tomlString(value string) string {
	value = strings.ReplaceAll(value, `\`, `\\`)
	return `"` + strings.ReplaceAll(value, `"`, `\"`) + `"`
}

// getTOMLString reads `key = "..."` in [section]; "" when it is missing.
func getTOMLString(text, section, key string) string {
	in := false
	for _, line := range strings.Split(text, "\n") {
		line = strings.TrimSpace(line)
		if strings.HasPrefix(line, "[") {
			in = line == "["+section+"]"
			continue
		}
		name, value, found := strings.Cut(line, "=")
		value = strings.TrimSpace(value)
		if !in || !found || strings.TrimSpace(name) != key || len(value) < 2 || value[0] != '"' || value[len(value)-1] != '"' {
			continue
		}
		return strings.NewReplacer(`\\`, `\`, `\"`, `"`).Replace(value[1 : len(value)-1])
	}
	return ""
}

// setTOMLString sets `key = "..."` in [section], adding the key or the section when missing.
func setTOMLString(text, section, key, value string) string {
	lines := strings.Split(text, "\n")
	line := key + " = " + tomlString(value)
	present := regexp.MustCompile(`^\s*` + regexp.QuoteMeta(key) + `\s*=`)
	in, sectionAt := false, -1
	for i, l := range lines {
		trimmed := strings.TrimSpace(l)
		if strings.HasPrefix(trimmed, "[") {
			if in {
				lines = append(lines[:i], append([]string{line}, lines[i:]...)...)
				return strings.Join(lines, "\n")
			}
			in = trimmed == "["+section+"]"
			if in {
				sectionAt = i
			}
			continue
		}
		if in && present.MatchString(l) {
			lines[i] = line
			return strings.Join(lines, "\n")
		}
	}
	if sectionAt >= 0 {
		return strings.TrimRight(text, "\n") + "\n" + line + "\n"
	}
	if text != "" && !strings.HasSuffix(text, "\n") {
		text += "\n"
	}
	if text != "" {
		text += "\n"
	}
	return text + "[" + section + "]\n" + line + "\n"
}

func freeBytes(path string) uint64 {
	var stat syscall.Statfs_t
	for dir := path; ; dir = filepath.Dir(dir) {
		if err := syscall.Statfs(dir, &stat); err == nil {
			return stat.Bavail * uint64(stat.Bsize)
		}
		if dir == filepath.Dir(dir) {
			return 0
		}
	}
}

func prepareELFCommand(in, out string) int {
	data, err := os.ReadFile(in)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	image, err := ps4.PlaintextImage(data)
	if err != nil {
		fmt.Fprintln(os.Stderr, "FormatError:", err)
		return 1
	}
	if err := os.WriteFile(out, image.ELF, 0o644); err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	emit("elf", map[string]any{"container": image.Container, "sha256": image.SHA256()})
	return 0
}

// ninjaEditCommand applies a JSON list of edits: {"op":"tune","opt":"2","runtime_opt":""},
// {"op":"wire","include":..,"link":[..]}, {"op":"ios",...IOSOptions}, {"op":"mac",...}.
func ninjaEditCommand(in, out, opsPath string) int {
	data, err := os.ReadFile(in)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	raw, err := os.ReadFile(opsPath)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	var ops []map[string]json.RawMessage
	if err := json.Unmarshal(raw, &ops); err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	text := string(data)
	for _, op := range ops {
		var name string
		_ = json.Unmarshal(op["op"], &name)
		str := func(key string) string {
			var s string
			_ = json.Unmarshal(op[key], &s)
			return s
		}
		switch name {
		case "tune":
			text, err = ninja.TuneNinja(text, str("opt"), str("runtime_opt"))
		case "wire":
			var stage ninja.GPUStage
			_ = json.Unmarshal(op["stage"], &stage)
			text, err = ninja.WireNinja(text, stage)
		case "ios":
			var o ninja.IOSOptions
			_ = json.Unmarshal(op["options"], &o)
			text, err = ninja.IOSNinja(text, o)
		case "mac":
			var o ninja.MacAppOptions
			_ = json.Unmarshal(op["options"], &o)
			text, err = ninja.MacAppNinja(text, o)
		default:
			err = fmt.Errorf("unknown op %q", name)
		}
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
	}
	if err := os.WriteFile(out, []byte(text), 0o644); err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	return 0
}
