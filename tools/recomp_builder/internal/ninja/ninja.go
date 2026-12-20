// SPDX-License-Identifier: GPL-2.0-only

// Package ninja edits and executes the build.ninja the PS4Recomp translator writes (-compile=false).
//
// The edits are Go ports of tools/full_boot_build.py (tune_ninja, runtime_cflags),
// tools/build_ps4gpu.py (wire_ninja) and tools/ios_build.py (ios_ninja); the developer flow keeps
// using the Python functions and tests/runtime/recomp_builder_test.py checks that both produce
// the same text. The executor runs the subset of ninja the translator emits: top-level variables,
// rules, build edges with explicit and implicit inputs, indented per-edge variables and `default`.
// It always performs a full build (no dependency logs).
package ninja

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"syscall"
)

// TuneNinja is full_boot_build.tune_ninja: compiler and linker settings every full build uses.
// runtimeOpt "" keeps the runtime at opt.
func TuneNinja(text, opt, runtimeOpt string) (string, error) {
	text = strings.ReplaceAll(text, "-Wno-parentheses-equality",
		"-Wno-parentheses-equality -fno-strict-aliasing -ffp-contract=off")
	text = strings.ReplaceAll(text, "-Wl,-x", "")
	text = strings.Replace(text, "ldflags = ", "ldflags = -lc++ ", 1)
	if runtimeOpt != "" {
		return runtimeCflags(text, opt, runtimeOpt)
	}
	return text, nil
}

func runtimeCflags(text, opt, runtimeOpt string) (string, error) {
	// Python's splitlines() has no element after the final newline; Split after TrimSuffix matches.
	lines := strings.Split(strings.TrimSuffix(text, "\n"), "\n")
	cflags := ""
	for _, line := range lines {
		if strings.HasPrefix(line, "cflags = ") {
			cflags = line
			break
		}
	}
	if !strings.Contains(cflags, " -O"+opt+" ") {
		return "", errors.New("build.ninja cflags do not carry the expected -O flag")
	}
	override := "  " + strings.Replace(cflags, " -O"+opt+" ", " -O"+runtimeOpt+" ", 1)
	var out []string
	for _, line := range lines {
		out = append(out, line)
		if strings.HasPrefix(line, "build runtime/") && strings.Contains(line, ": compile_") {
			out = append(out, override)
		}
	}
	return strings.Join(out, "\n") + "\n", nil
}

// GPUStage is the part of a ps4gpu-build.json manifest that wiring uses.
type GPUStage struct {
	Include string   `json:"include"`
	Link    []string `json:"link"`
}

// WireNinja is build_ps4gpu.wire_ninja: the shadPS4 GPU backend define, include and link inputs.
func WireNinja(text string, stage GPUStage) (string, error) {
	if strings.Contains(text, "PS4_GPU_BACKEND_SHADPS4") {
		return "", errors.New("build.ninja is already wired")
	}
	define := " -DPS4_GPU_BACKEND_SHADPS4=1 -I" + stage.Include
	var out []string
	for _, line := range strings.Split(strings.TrimSuffix(text, "\n"), "\n") {
		switch {
		case strings.HasPrefix(line, "cflags = ") || strings.HasPrefix(line, "  cflags = "):
			line += define
		case strings.HasPrefix(line, "ldflags = "):
			line += " " + strings.Join(stage.Link, " ")
		case strings.HasPrefix(line, "build ps4_app: link_bin "):
			line += " | " + stage.Link[0]
		}
		out = append(out, line)
	}
	return strings.Join(out, "\n") + "\n", nil
}

var (
	homebrewInclude = regexp.MustCompile(` -I/opt/homebrew\S*`)
	iosLinkStrip    = regexp.MustCompile(` -L/opt/homebrew\S*| -lfreetype| \S*/libatrac9\.a| -framework \S+`)
	macLinkStrip    = regexp.MustCompile(` -L/opt/homebrew\S*| -lfreetype`)
)

// IOSFrameworks is ios_build.FRAMEWORKS.
var IOSFrameworks = []string{"Metal", "UIKit", "Foundation", "CoreGraphics", "ImageIO", "AVFoundation", "CoreMotion",
	"QuartzCore", "GameController", "AudioToolbox", "VideoToolbox", "CoreMedia", "CoreVideo"}

// IOSOptions are ios_ninja's inputs.
type IOSOptions struct {
	TargetFlags string    // "-target arm64-apple-ios26.0 -isysroot <sdk>"
	Atrac9      string    // iPhoneOS libatrac9.a
	FreeType    string    // iPhoneOS FreeType prefix (include/freetype2, lib/libfreetype.a)
	PrefixMap   string    // the path replaced by "." in __FILE__ and debug info
	GPU         *GPUStage // nil: metal-compute backend
}

// IOSNinja is ios_build.ios_ninja: the translator's macOS build.ninja rewritten for iPhoneOS.
func IOSNinja(text string, o IOSOptions) (string, error) {
	if !strings.Contains(text, "-target arm64-apple-darwin -mcpu=apple-m1") || !strings.Contains(text, "ldflags = ") {
		return "", errors.New("build.ninja does not look like the translator's macOS output")
	}
	text = strings.ReplaceAll(text, "-target arm64-apple-darwin -mcpu=apple-m1", o.TargetFlags)
	text = strings.ReplaceAll(text, "-target arm64-apple-darwin", o.TargetFlags)
	var out []string
	for _, line := range strings.Split(strings.TrimSuffix(text, "\n"), "\n") {
		switch {
		case strings.HasPrefix(line, "cflags = ") || strings.HasPrefix(line, "  cflags = "):
			line = homebrewInclude.ReplaceAllString(line, "") + " -I" + o.FreeType + "/include/freetype2 -ffile-prefix-map=" + o.PrefixMap + "=."
			if o.GPU != nil {
				line += " -DPS4_GPU_BACKEND_SHADPS4=1 -I" + o.GPU.Include
			}
		case strings.HasPrefix(line, "ldflags = "):
			line = iosLinkStrip.ReplaceAllString(line, "")
			for _, name := range IOSFrameworks {
				line += " -framework " + name
			}
			line += " " + o.Atrac9 + " " + o.FreeType + "/lib/libfreetype.a -Wl,-rpath,@executable_path/Frameworks"
			if o.GPU != nil {
				line += " " + strings.Join(o.GPU.Link, " ")
			}
		case o.GPU != nil && strings.HasPrefix(line, "build ps4_app: link_bin "):
			line += " | " + o.GPU.Link[0]
		}
		out = append(out, line)
	}
	text = strings.Join(out, "\n") + "\n"
	if strings.Contains(text, "/opt/homebrew") {
		return "", errors.New("the iOS build.ninja still refers to Homebrew (macOS) files")
	}
	return text, nil
}

// MacAppOptions are the app-only edits after TuneNinja and WireNinja.
type MacAppOptions struct {
	Target   string   // "arm64-apple-macos26.0"
	FreeType string   // FreeType prefix (include/freetype2, lib/libfreetype.a)
	Remap    []string // "prefix=replacement" pairs for -ffile-prefix-map (the first match wins); no " ` or \\
}

// MacAppNinja swaps what the developer flow takes from Homebrew for the app's bundled static
// libraries and pins the deployment target; the compiled sources and every other flag stay.
func MacAppNinja(text string, o MacAppOptions) (string, error) {
	if !strings.Contains(text, "-target arm64-apple-darwin") {
		return "", errors.New("build.ninja does not look like the translator's macOS output")
	}
	text = strings.ReplaceAll(text, "-target arm64-apple-darwin", "-target "+o.Target)
	var out []string
	for _, line := range strings.Split(strings.TrimSuffix(text, "\n"), "\n") {
		switch {
		case strings.HasPrefix(line, "cflags = ") || strings.HasPrefix(line, "  cflags = "):
			line = homebrewInclude.ReplaceAllString(line, "") + " -I" + o.FreeType + "/include/freetype2"
			for _, pair := range o.Remap {
				// double-quoted: the folder may contain spaces (Application Support), and a pair may
				// name the build folder as $$PWD, which the shell resolves when the command runs
				line += ` "-ffile-prefix-map=` + pair + `"`
			}
		case strings.HasPrefix(line, "ldflags = "):
			line = macLinkStrip.ReplaceAllString(line, "") + " " + o.FreeType + "/lib/libfreetype.a"
		}
		out = append(out, line)
	}
	text = strings.Join(out, "\n") + "\n"
	if strings.Contains(text, "/opt/homebrew") {
		return "", errors.New("the app build.ninja still refers to Homebrew files")
	}
	return text, nil
}

// Edge is one build statement.
type Edge struct {
	Outputs  []string
	Rule     string
	Inputs   []string
	Implicit []string
	Vars     map[string]string
}

// File is a parsed build.ninja.
type File struct {
	Vars     map[string]string
	Rules    map[string]map[string]string
	Edges    []*Edge
	Defaults []string
}

// Parse reads the translator's build.ninja dialect; anything else is an error.
func Parse(text string) (*File, error) {
	f := &File{Vars: map[string]string{}, Rules: map[string]map[string]string{}}
	var rule map[string]string
	var edge *Edge
	for number, line := range strings.Split(text, "\n") {
		if strings.TrimSpace(line) == "" || strings.HasPrefix(strings.TrimSpace(line), "#") {
			continue
		}
		if strings.HasPrefix(line, "  ") {
			key, value, ok := strings.Cut(strings.TrimSpace(line), " = ")
			if !ok {
				key, value, ok = strings.Cut(strings.TrimSpace(line), "=")
				key, value = strings.TrimSpace(key), strings.TrimSpace(value)
			}
			switch {
			case !ok:
				return nil, fmt.Errorf("build.ninja:%d: unsupported indented line", number+1)
			case rule != nil:
				rule[key] = value
			case edge != nil:
				edge.Vars[key] = value
			default:
				return nil, fmt.Errorf("build.ninja:%d: indented line outside a rule or build", number+1)
			}
			continue
		}
		rule, edge = nil, nil
		switch {
		case strings.HasPrefix(line, "rule "):
			rule = map[string]string{}
			f.Rules[strings.TrimSpace(line[5:])] = rule
		case strings.HasPrefix(line, "build "):
			outs, rest, ok := strings.Cut(line[6:], ":")
			if !ok {
				return nil, fmt.Errorf("build.ninja:%d: build line without ':'", number+1)
			}
			fields := strings.Fields(rest)
			if len(fields) == 0 {
				return nil, fmt.Errorf("build.ninja:%d: build line without a rule", number+1)
			}
			edge = &Edge{Outputs: strings.Fields(outs), Rule: fields[0], Vars: map[string]string{}}
			implicit := false
			for _, field := range fields[1:] {
				switch {
				case field == "|":
					implicit = true
				case field == "||" || strings.HasPrefix(field, "|@"):
					return nil, fmt.Errorf("build.ninja:%d: unsupported dependency kind %q", number+1, field)
				case implicit:
					edge.Implicit = append(edge.Implicit, field)
				default:
					edge.Inputs = append(edge.Inputs, field)
				}
			}
			f.Edges = append(f.Edges, edge)
		case strings.HasPrefix(line, "default "):
			f.Defaults = append(f.Defaults, strings.Fields(line[8:])...)
		case strings.HasPrefix(line, "include ") || strings.HasPrefix(line, "subninja ") || strings.HasPrefix(line, "pool "):
			return nil, fmt.Errorf("build.ninja:%d: unsupported statement", number+1)
		default:
			key, value, ok := strings.Cut(line, "=")
			if !ok {
				return nil, fmt.Errorf("build.ninja:%d: unsupported line", number+1)
			}
			f.Vars[strings.TrimSpace(key)] = strings.TrimSpace(value)
		}
	}
	for _, e := range f.Edges {
		if _, ok := f.Rules[e.Rule]; !ok {
			return nil, fmt.Errorf("build.ninja: unknown rule %q", e.Rule)
		}
	}
	return f, nil
}

var varRef = regexp.MustCompile(`\$(\$|\{[A-Za-z0-9_.-]+\}|[A-Za-z0-9_-]+)`)

// Command is the expanded command of an edge.
func (f *File) Command(e *Edge) string {
	lookup := func(name string) string {
		switch name {
		case "in":
			return strings.Join(e.Inputs, " ")
		case "out":
			return strings.Join(e.Outputs, " ")
		}
		if v, ok := e.Vars[name]; ok {
			return v
		}
		return f.Vars[name]
	}
	return varRef.ReplaceAllStringFunc(f.Rules[e.Rule]["command"], func(ref string) string {
		name := ref[1:]
		if name == "$" {
			return "$"
		}
		return lookup(strings.Trim(name, "{}"))
	})
}

// Progress reports finished and total edges of a Run.
type Progress func(done, total int, edge *Edge)

// Run builds every edge in dir: edges whose inputs are produced by other edges wait for them.
// jobs commands run at once; output goes to log. The first failure stops scheduling; running
// commands finish. Cancelling ctx kills the running commands' process groups.
func (f *File) Run(ctx context.Context, dir string, jobs int, log *os.File, progress Progress) error {
	producer := map[string]*Edge{}
	for _, e := range f.Edges {
		for _, o := range e.Outputs {
			producer[o] = e
		}
	}
	type state struct {
		waiting int
		users   []*Edge
	}
	states := map[*Edge]*state{}
	for _, e := range f.Edges {
		states[e] = &state{}
	}
	for _, e := range f.Edges {
		for _, in := range append(append([]string{}, e.Inputs...), e.Implicit...) {
			if p := producer[in]; p != nil && p != e {
				states[e].waiting++
				states[p].users = append(states[p].users, e)
			}
		}
	}
	ready := make(chan *Edge, len(f.Edges))
	for _, e := range f.Edges {
		if states[e].waiting == 0 {
			ready <- e
		}
	}
	type result struct {
		edge *Edge
		err  error
	}
	results := make(chan result)
	var logMutex sync.Mutex
	running, done, total := 0, 0, len(f.Edges)
	var firstErr error
	for done < total {
		for firstErr == nil && running < jobs && len(ready) > 0 {
			e := <-ready
			running++
			go func(e *Edge) {
				results <- result{e, runCommand(ctx, dir, f.Command(e), f.Rules[e.Rule]["description"], e, log, &logMutex)}
			}(e)
		}
		if running == 0 {
			break
		}
		r := <-results
		running--
		if r.err != nil {
			if firstErr == nil {
				firstErr = r.err
			}
			continue
		}
		done++
		if progress != nil {
			progress(done, total, r.edge)
		}
		for _, u := range states[r.edge].users {
			states[u].waiting--
			if states[u].waiting == 0 {
				ready <- u
			}
		}
	}
	if firstErr != nil {
		return firstErr
	}
	if err := ctx.Err(); err != nil {
		return err
	}
	if done < total {
		return errors.New("build.ninja has a dependency cycle")
	}
	return nil
}

func runCommand(ctx context.Context, dir, command, description string, e *Edge, log *os.File, mu *sync.Mutex) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	for _, o := range e.Outputs {
		if err := os.MkdirAll(filepath.Dir(filepath.Join(dir, o)), 0o755); err != nil {
			return err
		}
	}
	cmd := exec.Command("/bin/sh", "-c", command)
	cmd.Dir = dir
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	stop := context.AfterFunc(ctx, func() {
		if cmd.Process != nil {
			_ = syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL)
		}
	})
	defer stop()
	output, err := cmd.CombinedOutput()
	label := strings.ReplaceAll(strings.ReplaceAll(description, "$in", strings.Join(e.Inputs, " ")), "$out", strings.Join(e.Outputs, " "))
	if label == "" {
		label = strings.Join(e.Outputs, " ")
	}
	mu.Lock()
	fmt.Fprintf(log, "%s\n", label)
	if len(output) > 0 {
		log.Write(output)
	}
	if err != nil {
		fmt.Fprintf(log, "FAILED: %s\n%s\n", strings.Join(e.Outputs, " "), command)
	}
	mu.Unlock()
	if err != nil {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		return fmt.Errorf("%s failed: %w", strings.Join(e.Outputs, " "), err)
	}
	return nil
}
