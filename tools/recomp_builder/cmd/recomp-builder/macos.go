// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"bytes"
	"context"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"syscall"
	"time"

	"personadancing/recompbuilder/internal/ninja"
)

const minFreeBytes = 2 << 30

// toolEnvironment: a predictable PATH for the system tools (Finder starts apps with a minimal one).
func toolEnvironment(developerDir string) []string {
	env := []string{}
	for _, item := range os.Environ() {
		if !strings.HasPrefix(item, "PATH=") && !strings.HasPrefix(item, "DEVELOPER_DIR=") &&
			!strings.HasPrefix(item, "SDKROOT=") && !strings.HasPrefix(item, "CPATH=") &&
			!strings.HasPrefix(item, "LIBRARY_PATH=") && !strings.HasPrefix(item, "MACOSX_DEPLOYMENT_TARGET=") {
			env = append(env, item)
		}
	}
	env = append(env, "PATH=/usr/bin:/bin:/usr/sbin:/sbin")
	if developerDir != "" {
		env = append(env, "DEVELOPER_DIR="+developerDir)
	}
	return env
}

// runLogged runs a command with its output appended to log; cancelling ctx kills its process group.
func runLogged(ctx context.Context, dir string, env []string, log io.Writer, name string, args ...string) error {
	fmt.Fprintf(log, "$ %s %s\n", name, strings.Join(args, " "))
	cmd := exec.Command(name, args...)
	cmd.Dir, cmd.Env, cmd.Stdout, cmd.Stderr = dir, env, log, log
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	if err := cmd.Start(); err != nil {
		return err
	}
	stop := context.AfterFunc(ctx, func() { _ = syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL) })
	defer stop()
	err := cmd.Wait()
	if ctx.Err() != nil {
		return ctx.Err()
	}
	if err != nil {
		return fmt.Errorf("%s failed (%v)", filepath.Base(name), err)
	}
	return nil
}

// toolsCheck: the macOS compiler and SDK (Command Line Tools or Xcode).
func toolsCheck(ctx context.Context) (string, error) {
	out, err := exec.CommandContext(ctx, "/usr/bin/xcode-select", "-p").Output()
	developer := strings.TrimSpace(string(out))
	if err != nil || developer == "" {
		return "", &userError{"no-clt", "Apple's Command Line Tools are not installed. They provide the C compiler that builds the game. Install them (xcode-select --install), then try again."}
	}
	if _, err := os.Stat(developer); err != nil {
		return "", &userError{"no-clt", "The selected developer tools folder " + developer + " is missing. Install the Command Line Tools (xcode-select --install)."}
	}
	cmd := exec.CommandContext(ctx, "/usr/bin/xcrun", "--sdk", "macosx", "clang", "--version")
	cmd.Env = toolEnvironment("")
	combined, err := cmd.CombinedOutput()
	if err != nil {
		text := string(combined)
		if strings.Contains(strings.ToLower(text), "license") {
			return "", &userError{"xcode-license", "The Xcode license has not been accepted. Run `sudo xcodebuild -license accept` in Terminal, then try again."}
		}
		return "", &userError{"no-clt", "The C compiler does not run: " + strings.TrimSpace(text) + ". Install the Command Line Tools (xcode-select --install)."}
	}
	return strings.SplitN(strings.TrimSpace(string(combined)), "\n", 2)[0], nil
}

func copyFile(source, destination string, mode os.FileMode) error {
	data, err := os.ReadFile(source)
	if err != nil {
		return err
	}
	return os.WriteFile(destination, data, mode)
}

func plistEscape(value string) string {
	var buffer bytes.Buffer
	_ = xml.EscapeText(&buffer, []byte(value))
	return buffer.String()
}

// writePlist writes a flat Info.plist; values are strings or bools.
func writePlist(path string, entries [][2]any) error {
	var b strings.Builder
	b.WriteString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n")
	for _, entry := range entries {
		fmt.Fprintf(&b, "\t<key>%s</key>\n", plistEscape(entry[0].(string)))
		switch value := entry[1].(type) {
		case bool:
			if value {
				b.WriteString("\t<true/>\n")
			} else {
				b.WriteString("\t<false/>\n")
			}
		case map[string]bool:
			b.WriteString("\t<dict>")
			for key, on := range value {
				fmt.Fprintf(&b, "<key>%s</key><%t/>", plistEscape(key), on)
			}
			b.WriteString("</dict>\n")
		default:
			fmt.Fprintf(&b, "\t<string>%s</string>\n", plistEscape(fmt.Sprint(value)))
		}
	}
	b.WriteString("</dict>\n</plist>\n")
	return os.WriteFile(path, []byte(b.String()), 0o644)
}

var unsafeName = regexp.MustCompile(`[/:\\*?"<>|\x00-\x1f]`)

// bundleName mirrors run_p3d.title_bundle: the game's title as a folder name.
func bundleName(title string) string {
	name := strings.Trim(unsafeName.ReplaceAllString(title, "-"), " .")
	if name == "" {
		return "ps4_app"
	}
	return name
}

type stageClock struct {
	seconds map[string]any
	current string
	started time.Time
}

func (c *stageClock) enter(stage, message string, extra map[string]any) {
	c.close()
	c.current, c.started = stage, time.Now()
	fields := map[string]any{"stage": stage, "message": message}
	for k, v := range extra {
		fields[k] = v
	}
	emit("stage", fields)
}

func (c *stageClock) close() {
	if c.current != "" {
		c.seconds[c.current] = float64(time.Since(c.started).Milliseconds()) / 1000
	}
	c.current = ""
}

// compileAndLink runs the object edges with progress, then the link edge.
func compileAndLink(ctx context.Context, dir string, text string, jobs int, log *os.File, clock *stageClock) error {
	file, err := ninja.Parse(text)
	if err != nil {
		return err
	}
	objects, link := &ninja.File{Vars: file.Vars, Rules: file.Rules}, &ninja.File{Vars: file.Vars, Rules: file.Rules}
	for _, edge := range file.Edges {
		if len(edge.Outputs) == 1 && strings.HasSuffix(edge.Outputs[0], ".o") {
			objects.Edges = append(objects.Edges, edge)
		} else {
			link.Edges = append(link.Edges, edge)
		}
	}
	if len(link.Edges) != 1 || link.Edges[0].Outputs[0] != "ps4_app" {
		return fmt.Errorf("build.ninja: expected one ps4_app link edge besides the objects")
	}
	clock.enter("compile", fmt.Sprintf("Compiling %d files with %d jobs", len(objects.Edges), jobs), map[string]any{"total": len(objects.Edges)})
	lastPercent := -1
	err = objects.Run(ctx, dir, jobs, log, func(done, total int, edge *ninja.Edge) {
		percent := done * 100 / total
		if percent != lastPercent || done == total {
			lastPercent = percent
			emit("progress", map[string]any{"stage": "compile", "done": done, "total": total, "percent": percent,
				"file": edge.Inputs[0]})
		}
	})
	if err != nil {
		return err
	}
	clock.enter("link", "Linking the game", nil)
	return link.Run(ctx, dir, 1, log, nil)
}

func removeObjects(dir string) {
	_ = filepath.WalkDir(dir, func(path string, entry os.DirEntry, err error) error {
		if err == nil && !entry.IsDir() && (strings.HasSuffix(path, ".o") || strings.HasSuffix(path, ".o.d")) {
			_ = os.Remove(path)
		}
		return nil
	})
}

// buildMacOS: translate, compile, link and package the game under <support>/<TITLE_ID>/app-build.
func buildMacOS(ctx context.Context, gameDir, resources, support, appVersion string, jobs int) int {
	clock := &stageClock{seconds: map[string]any{}}
	clock.enter("check", "Checking the game files and the developer tools", nil)
	game, err := checkGame(gameDir, resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	tc, err := loadToolchain(resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	compiler, err := toolsCheck(ctx)
	if err != nil {
		return failWith(err, "check", "")
	}
	other := otherGame(game, resources, support)
	four := persona4(game, support)
	key, err := rebuildKey(game, other, four, tc, appVersion)
	if err != nil {
		return failWith(err, "check", "")
	}
	base := filepath.Join(titleDir(support, game.TitleID), "app-build")
	if err := os.MkdirAll(base, 0o755); err != nil {
		return failWith(err, "check", "")
	}
	if free := freeBytes(base); free < minFreeBytes {
		return failWith(&userError{"disk-space", fmt.Sprintf("Building needs about 2 GB of free disk space; %.1f GB are free.", float64(free)/(1<<30))}, "check", "")
	}
	staging := filepath.Join(base, "staging")
	_ = os.RemoveAll(staging)
	src := filepath.Join(staging, "src")
	if err := os.MkdirAll(src, 0o755); err != nil {
		return failWith(err, "check", "")
	}
	logPath := filepath.Join(staging, "build.log")
	log, err := os.Create(logPath)
	if err != nil {
		return failWith(err, "check", "")
	}
	defer log.Close()
	failed := func(err error) int {
		stage := clock.current
		clock.close()
		failedLog := filepath.Join(base, "last-failed-build.log")
		fmt.Fprintf(log, "\nFAILED in stage %s: %v\n", stage, err)
		log.Close()
		_ = os.Rename(logPath, failedLog)
		_ = os.RemoveAll(staging)
		return failWith(err, stage, failedLog)
	}
	fmt.Fprintf(log, "recomp-builder %s, app %s, toolchain %s\ngame %s: %s (%s) version %s, %s, prepared ELF %s\ncompiler: %s\njobs: %d\n\n",
		Version, appVersion, tc.ID, game.Dir, game.Title, game.TitleID, game.AppVer, game.Image.Container, game.Image.SHA256(), compiler, jobs)
	env := toolEnvironment("")

	clock.enter("prepare", "Preparing the executable", nil)
	elf := filepath.Join(staging, "eboot.elf")
	if err := os.WriteFile(elf, game.Image.ELF, 0o644); err != nil {
		return failed(err)
	}

	clock.enter("translate", "Translating the game code (PS4Recomp)", nil)
	opt := game.Profile.Optimization
	if opt == "" {
		opt = "2"
	}
	arguments := []string{"-elf", elf, "-out", src, "-app-dir", game.Dir, "-compile=false", "-opt", opt,
		"-hooks", filepath.Join(game.Profile.dir, game.Profile.Hooks)}
	if other != nil {
		otherELF := filepath.Join(staging, "other.elf")
		if err := os.WriteFile(otherELF, other.Image.ELF, 0o644); err != nil {
			return failed(err)
		}
		arguments = append(arguments, "-graft", filepath.Join(game.Profile.dir, game.Profile.Grafts[other.TitleID]),
			"-graft-elf", otherELF, "-graft-hooks", filepath.Join(other.Profile.dir, other.Profile.Hooks))
	}
	if four != nil {
		fourELF := filepath.Join(staging, "persona4.elf")
		if err := os.WriteFile(fourELF, four.ELF, 0o644); err != nil {
			return failed(err)
		}
		arguments = append(arguments, "-graft", filepath.Join(game.Profile.dir, game.Profile.Grafts[game.Profile.Persona4]),
			"-graft-elf", fourELF, "-graft-hooks", filepath.Join(game.Profile.dir, game.Profile.Persona4Hooks))
	}
	if err := runLogged(ctx, tc.dir, env, log, filepath.Join(tc.dir, "bin/ps4-recomp"), arguments...); err != nil {
		return failed(err)
	}
	for _, name := range []string{"eboot.elf", "other.elf", "persona4.elf"} {
		_ = os.Remove(filepath.Join(staging, name))
	}

	clock.enter("configure", "Configuring the build", nil)
	ninjaPath := filepath.Join(src, "build.ninja")
	data, err := os.ReadFile(ninjaPath)
	if err != nil {
		return failed(err)
	}
	text, ref, err := tc.toolchainRef(src, string(data))
	if err == nil {
		// The translator's output with the toolchain as ".toolchain": the iOS build starts from it.
		err = os.WriteFile(ninjaPath+".translator", []byte(text), 0o644)
	}
	if err == nil {
		text, err = ninja.TuneNinja(text, opt, "")
	}
	if err == nil {
		text, err = ninja.WireNinja(text, ninja.GPUStage{Include: ref + "/macos/include/ps4gpu",
			Link: tc.expand(tc.MacOSGPULink, ref)})
	}
	if err == nil {
		// the build folder and the user's home folder leave __FILE__ and debug paths as "." and "~";
		// the build folder is named as $PWD (resolved when the compiler runs) because the build is
		// staged and then moved, so build.ninja must not contain its absolute path
		remap := []string{"$$PWD=."}
		if home, herr := os.UserHomeDir(); herr == nil && home != "" {
			remap = append(remap, home+"=~")
		}
		text, err = ninja.MacAppNinja(text, ninja.MacAppOptions{Target: tc.MacOSTarget, FreeType: ref + "/macos/freetype", Remap: remap})
	}
	if err == nil && strings.Contains(text, support) {
		err = fmt.Errorf("build.ninja refers to the support folder by absolute path")
	}
	if err != nil {
		return failed(err)
	}
	if err := os.WriteFile(ninjaPath, []byte(text), 0o644); err != nil {
		return failed(err)
	}

	if err := compileAndLink(ctx, src, text, jobs, log, clock); err != nil {
		return failed(err)
	}

	clock.enter("package", "Assembling and signing the game app", nil)
	gameOut := filepath.Join(staging, "game")
	appName := bundleName(game.Title) + ".app"
	contents := filepath.Join(gameOut, appName, "Contents")
	macos := filepath.Join(contents, "MacOS")
	if err := os.MkdirAll(macos, 0o755); err != nil {
		return failed(err)
	}
	if err := os.MkdirAll(filepath.Join(contents, "Resources"), 0o755); err != nil {
		return failed(err)
	}
	// Signed before it enters the bundle: inside it, codesign treats the main executable as the bundle
	// (see below).
	for _, args := range [][]string{{"--force", "--sign", "-", "--timestamp=none"}, {"--verify", "--strict"}} {
		if err := runLogged(ctx, staging, env, log, "/usr/bin/codesign", append(args, filepath.Join(src, "ps4_app"))...); err != nil {
			return failed(err)
		}
	}
	if err := os.Rename(filepath.Join(src, "ps4_app"), filepath.Join(macos, "ps4_app")); err != nil {
		return failed(err)
	}
	for _, name := range []string{"libvulkan.1.dylib", "libvulkan_kosmickrisp.dylib", "kosmickrisp_mesa_icd.json"} {
		if err := copyFile(filepath.Join(tc.dir, "macos/gpu", name), filepath.Join(macos, name), 0o755); err != nil {
			return failed(err)
		}
	}
	if err := os.Rename(filepath.Join(src, "guest_image.bin"), filepath.Join(gameOut, "guest_image.bin")); err != nil {
		return failed(err)
	}
	entries := [][2]any{{"CFBundleExecutable", "ps4_app"}, {"CFBundleIdentifier", "local.ps4recomp.game." + strings.ToLower(game.TitleID)},
		{"CFBundleName", game.Title}, {"CFBundleDisplayName", game.Title}, {"CFBundlePackageType", "APPL"},
		{"CFBundleInfoDictionaryVersion", "6.0"}, {"CFBundleShortVersionString", game.AppVer}, {"CFBundleVersion", "1"},
		{"LSMinimumSystemVersion", strings.TrimPrefix(tc.MacOSTarget, "arm64-apple-macos")},
		{"NSHighResolutionCapable", true}, {"NSPrincipalClass", "NSApplication"},
		// CROSS-SAVE with a server at home
		{"NSAppTransportSecurity", map[string]bool{"NSAllowsLocalNetworking": true}},
		{"NSLocalNetworkUsageDescription", "CROSS-SAVE uses this when your save server is on your home network."}}
	icon := filepath.Join(game.Dir, "sce_sys/icon0.png")
	if _, err := os.Stat(icon); err == nil {
		if runLogged(ctx, staging, env, log, "/usr/bin/sips", "-s", "format", "icns", icon, "--out",
			filepath.Join(contents, "Resources/AppIcon.icns")) == nil {
			entries = append(entries, [2]any{"CFBundleIconFile", "AppIcon"})
		}
	}
	if err := writePlist(filepath.Join(contents, "Info.plist"), entries); err != nil {
		return failed(err)
	}
	// Each Mach-O is signed ad hoc on its own. The bundle as a whole is not sealed: the Vulkan loader
	// expects the ICD manifest (a JSON file) next to the executable in Contents/MacOS, which codesign
	// does not accept inside a sealed bundle. The game is started by path, so only the executable's
	// and the dylibs' signatures are checked.
	for _, name := range []string{"libvulkan.1.dylib", "libvulkan_kosmickrisp.dylib"} {
		file := filepath.Join(macos, name)
		if err := runLogged(ctx, staging, env, log, "/usr/bin/codesign", "--force", "--sign", "-", "--timestamp=none", file); err != nil {
			return failed(err)
		}
		if err := runLogged(ctx, staging, env, log, "/usr/bin/codesign", "--verify", "--strict", file); err != nil {
			return failed(err)
		}
	}
	removeObjects(src)
	clock.close()
	stamp := Stamp{Key: key, TitleID: game.TitleID, Title: game.Title, Seconds: clock.seconds, Jobs: jobs,
		Executable: filepath.Join("game", appName, "Contents/MacOS/ps4_app"), WorkingDir: "game"}
	stampData, _ := json.MarshalIndent(stamp, "", "  ")
	if err := os.WriteFile(filepath.Join(staging, "stamp.json"), append(stampData, '\n'), 0o644); err != nil {
		return failed(err)
	}
	fmt.Fprintf(log, "\nstage seconds: %v\n", clock.seconds)
	log.Close()
	current, old := filepath.Join(base, "current"), filepath.Join(base, "previous")
	_ = os.RemoveAll(old)
	if _, err := os.Stat(current); err == nil {
		if err := os.Rename(current, old); err != nil {
			return failWith(err, "package", logPath)
		}
	}
	if err := os.Rename(staging, current); err != nil {
		return failWith(err, "package", logPath)
	}
	_ = os.RemoveAll(old)
	_ = os.Remove(filepath.Join(base, "last-failed-build.log"))
	emit("done", map[string]any{"executable": filepath.Join(current, stamp.Executable), "working_dir": filepath.Join(current, "game"),
		"log": filepath.Join(current, "build.log"), "stage_seconds": clock.seconds, "title": game.Title})
	return 0
}

func doctor(ios bool) int {
	ctx := context.Background()
	fields := map[string]any{}
	compiler, err := toolsCheck(ctx)
	if err != nil {
		return failWith(err, "doctor", "")
	}
	fields["compiler"] = compiler
	if ios {
		developer, sdk, err := iosDeveloperDir(ctx)
		if err != nil {
			return failWith(err, "doctor", "")
		}
		fields["ios_developer_dir"], fields["ios_sdk"] = developer, sdk
	}
	emit("doctor", fields)
	return 0
}
