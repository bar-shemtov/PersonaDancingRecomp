// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"archive/zip"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"

	"personadancing/recompbuilder/internal/ninja"
)

// iosDeveloperDir finds a developer folder with the iPhoneOS SDK: the selected one, else an
// installed Xcode under /Applications (used through DEVELOPER_DIR; xcode-select is not changed).
func iosDeveloperDir(ctx context.Context) (string, string, error) {
	try := func(developer string) string {
		cmd := exec.CommandContext(ctx, "/usr/bin/xcrun", "--sdk", "iphoneos", "--show-sdk-path")
		cmd.Env = toolEnvironment(developer)
		out, err := cmd.Output()
		if err != nil {
			return ""
		}
		return strings.TrimSpace(string(out))
	}
	if sdk := try(""); sdk != "" {
		return "", sdk, nil
	}
	candidates, _ := filepath.Glob("/Applications/Xcode*.app/Contents/Developer")
	sort.Sort(sort.Reverse(sort.StringSlice(candidates)))
	for _, developer := range candidates {
		if sdk := try(developer); sdk != "" {
			return developer, sdk, nil
		}
	}
	return "", "", &userError{"no-ios-sdk", "Building the iPhone/iPad app needs Xcode with the iOS SDK (the Command Line Tools alone have no iOS SDK). Install Xcode from the App Store, open it once to install the iOS platform, then try again."}
}

var mainVFS = regexp.MustCompile(`ps4_vfs_init\("[^"\n]*"\);`)

// iosMinSDK is the oldest iPhoneOS SDK the app may be linked against (tools/ios_build.py MIN_SDK): iPhone Duo
// shows apps built with an older SDK at a compatibility size, and the host's reserved-region handling needs it.
const iosMinSDK = "27.1"

// versionAtLeast compares dotted version numbers ("27.1" >= "27.1"); false for anything unparsable.
func versionAtLeast(version, minimum string) bool {
	parse := func(text string) []int {
		var parts []int
		for _, field := range strings.Split(strings.TrimSpace(text), ".") {
			n, err := strconv.Atoi(field)
			if err != nil {
				return nil
			}
			parts = append(parts, n)
		}
		return parts
	}
	a, b := parse(version), parse(minimum)
	if a == nil || b == nil {
		return false
	}
	for i := 0; i < len(a) || i < len(b); i++ {
		x, y := 0, 0
		if i < len(a) {
			x = a[i]
		}
		if i < len(b) {
			y = b[i]
		}
		if x != y {
			return x > y
		}
	}
	return true
}

var buildSDK = regexp.MustCompile(`(?m)^\s*sdk (\S+)$`)

// checkIOSMachO requires an iPhoneOS Mach-O linked against iosMinSDK or newer (vtool -show-build).
func checkIOSMachO(ctx context.Context, path string) error {
	build, err := exec.CommandContext(ctx, "/usr/bin/xcrun", "vtool", "-show-build", path).Output()
	if err != nil || !strings.Contains(string(build), "platform IOS") {
		return fmt.Errorf("%s is not an iPhoneOS Mach-O: %s", filepath.Base(path), build)
	}
	sdks := buildSDK.FindAllStringSubmatch(string(build), -1)
	if len(sdks) != 1 || !versionAtLeast(sdks[0][1], iosMinSDK) {
		return fmt.Errorf("%s is not linked against the iOS %s SDK or newer: %s", filepath.Base(path), iosMinSDK, build)
	}
	return nil
}

// copyTree copies the generated sources (no objects) for the iOS build.
func copyTree(source, destination string) error {
	return filepath.WalkDir(source, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		rel, _ := filepath.Rel(source, path)
		target := filepath.Join(destination, rel)
		if entry.IsDir() {
			return os.MkdirAll(target, 0o755)
		}
		if entry.Type()&fs.ModeSymlink != 0 { // the .toolchain link is made again
			return nil
		}
		if strings.HasSuffix(path, ".o") || strings.HasSuffix(path, ".o.d") || rel == "build.ninja" || rel == "ps4_app" {
			return nil
		}
		info, err := entry.Info()
		if err != nil {
			return err
		}
		return copyFile(path, target, info.Mode().Perm())
	})
}

func zipDir(root, prefix, output string) error {
	file, err := os.Create(output)
	if err != nil {
		return err
	}
	defer file.Close()
	archive := zip.NewWriter(file)
	err = filepath.WalkDir(root, func(path string, entry fs.DirEntry, err error) error {
		if err != nil || entry.IsDir() {
			return err
		}
		info, err := entry.Info()
		if err != nil {
			return err
		}
		rel, _ := filepath.Rel(filepath.Dir(root), path)
		header, err := zip.FileInfoHeader(info)
		if err != nil {
			return err
		}
		header.Name = filepath.ToSlash(filepath.Join(prefix, rel))
		header.Method = zip.Deflate
		writer, err := archive.CreateHeader(header)
		if err != nil {
			return err
		}
		source, err := os.Open(path)
		if err != nil {
			return err
		}
		defer source.Close()
		_, err = io.Copy(writer, source)
		return err
	})
	if err != nil {
		return err
	}
	return archive.Close()
}

// IOS icon files (ios_build.ICON_FILES).
var iosIcons = []struct {
	name   string
	pixels string
}{{"AppIcon60x60@2x.png", "120"}, {"AppIcon60x60@3x.png", "180"}, {"AppIcon76x76@2x~ipad.png", "152"}, {"AppIcon83.5x83.5@2x~ipad.png", "167"}}

// buildIOS: the personal IPA from the current macOS build's generated sources.
func buildIOS(ctx context.Context, gameDir, resources, support, output string, jobs int) int {
	clock := &stageClock{seconds: map[string]any{}}
	clock.enter("check", "Checking Xcode, the game files and the macOS build", nil)
	game, err := checkGame(gameDir, resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	tc, err := loadToolchain(resources)
	if err != nil {
		return failWith(err, "check", "")
	}
	if !tc.HasIOS {
		return failWith(&userError{"no-ios-toolchain", "This copy of the app was packaged without the iOS libraries."}, "check", "")
	}
	developer, sdk, err := iosDeveloperDir(ctx)
	if err != nil {
		return failWith(err, "check", "")
	}
	if output == "" {
		return failWith(&userError{"no-output", "Choose a folder for the iPhone/iPad app."}, "check", "")
	}
	current := filepath.Join(titleDir(support, game.TitleID), "app-build", "current")
	translated, err := os.ReadFile(filepath.Join(current, "src/build.ninja.translator"))
	if err != nil {
		return failWith(&userError{"no-macos-build", "Build the game for this Mac first; the iPhone/iPad app uses the same translated code."}, "check", "")
	}
	if stamp, err := readStamp(filepath.Join(current, "stamp.json")); err != nil || stamp.Key["inputs"] == nil {
		return failWith(&userError{"no-macos-build", "Build the game for this Mac first."}, "check", "")
	} else if fmt.Sprint(stamp.Key["toolchain_id"]) != tc.ID || fmt.Sprint(stamp.Key["builder_version"]) != Version {
		// The iPhone/iPad build reuses the Mac build's translated sources, which list the runtime
		// files of the toolchain they were made with; an older Mac build would leave newer runtime
		// files out of the IPA.
		return failWith(&userError{"stale-macos-build", "The app was updated since the Mac build; build the game for this Mac again (Rebuild) first."}, "check", "")
	} else if hashes, err := inputHashes(game.Dir); err != nil || !sameKey(map[string]any{"i": stamp.Key["inputs"]}, map[string]any{"i": hashes}) {
		return failWith(&userError{"stale-macos-build", "The game files changed since the Mac build; build the game for this Mac again first."}, "check", "")
	}
	work := filepath.Join(titleDir(support, game.TitleID), "ios-build")
	_ = os.RemoveAll(work)
	src := filepath.Join(work, "src")
	if err := os.MkdirAll(src, 0o755); err != nil {
		return failWith(err, "check", "")
	}
	logPath := filepath.Join(work, "build.log")
	log, err := os.Create(logPath)
	if err != nil {
		return failWith(err, "check", "")
	}
	defer log.Close()
	failed := func(err error) int {
		stage := clock.current
		clock.close()
		fmt.Fprintf(log, "\nFAILED in stage %s: %v\n", stage, err)
		return failWith(err, stage, logPath)
	}
	env := toolEnvironment(developer)
	sdkInfo := func(flag string) string {
		cmd := exec.CommandContext(ctx, "/usr/bin/xcrun", "--sdk", "iphoneos", flag)
		cmd.Env = env
		out, _ := cmd.Output()
		return strings.TrimSpace(string(out))
	}
	sdkVersion, sdkBuild := sdkInfo("--show-sdk-version"), sdkInfo("--show-sdk-build-version")
	fmt.Fprintf(log, "recomp-builder %s iOS, toolchain %s, developer dir %q, SDK %s (%s %s)\n\n", Version, tc.ID, developer, sdk,
		sdkVersion, sdkBuild)
	if !versionAtLeast(sdkVersion, iosMinSDK) {
		return failed(&userError{"old-ios-sdk", fmt.Sprintf("Building the iPhone/iPad app needs Xcode with the iOS %s SDK or newer (found iOS %q). Update Xcode from the App Store, open it once, then try again.", iosMinSDK, sdkVersion)})
	}

	clock.enter("configure", "Preparing the iPhoneOS build", nil)
	if err := copyTree(filepath.Join(current, "src"), src); err != nil {
		return failed(err)
	}
	if err := copyFile(filepath.Join(current, "game/guest_image.bin"), filepath.Join(work, "guest_image.bin"), 0o644); err != nil {
		return failed(err)
	}
	// The translator embedded the Mac's game folder as the VFS hint; the iOS host sets PS4_APP_DIR.
	mainC := filepath.Join(src, "main.c")
	mainText, err := os.ReadFile(mainC)
	if err != nil {
		return failed(err)
	}
	if len(mainVFS.FindAll(mainText, -1)) != 1 {
		return failed(fmt.Errorf("expected one ps4_vfs_init(\"...\") in main.c"))
	}
	mainText = mainVFS.ReplaceAll(mainText, []byte("ps4_vfs_init(NULL);"))
	if strings.Contains(string(mainText), game.Dir) {
		return failed(fmt.Errorf("the Mac game folder is still embedded in main.c"))
	}
	if err := os.WriteFile(mainC, mainText, 0o644); err != nil {
		return failed(err)
	}
	opt := game.Profile.Optimization
	if opt == "" {
		opt = "2"
	}
	iosTC := filepath.Join(tc.dir, "ios")
	text, ref, err := tc.toolchainRef(src, string(translated))
	if err == nil {
		text, err = ninja.TuneNinja(text, opt, "")
	}
	if err == nil {
		// The translator's absolute paths point at the Mac build's folder; this build runs in src.
		// (it was generated in app-build/staging and then moved to app-build/current).
		for _, dir := range []string{filepath.Join(current, "src"), filepath.Join(filepath.Dir(current), "staging/src")} {
			text = strings.ReplaceAll(text, dir+"/", src+"/")
		}
		text, err = ninja.IOSNinja(text, ninja.IOSOptions{
			TargetFlags: "-target " + tc.IOSTarget + " -isysroot '" + sdk + "'",
			Atrac9:      ref + "/ios/lib/libatrac9.a", FreeType: ref + "/ios/freetype",
			// Quoted: the work folder is under "Application Support".
			PrefixMap: "'" + work + "'", GPU: &ninja.GPUStage{Include: ref + "/macos/include/ps4gpu", Link: tc.expand(tc.IOSGPULink, ref)}})
	}
	if err != nil {
		return failed(err)
	}
	if err := os.WriteFile(filepath.Join(src, "build.ninja"), []byte(text), 0o644); err != nil {
		return failed(err)
	}
	if err := compileAndLink(ctx, src, text, jobs, log, clock); err != nil {
		return failed(err)
	}
	if err := checkIOSMachO(ctx, filepath.Join(src, "ps4_app")); err != nil {
		return failed(err)
	}

	clock.enter("package", "Assembling and signing the iPhone/iPad app", nil)
	appName := game.Profile.IOSAppName
	if appName == "" {
		appName = "PS4Recomp"
	}
	payload := filepath.Join(work, "Payload")
	app := filepath.Join(payload, appName+".app")
	if err := os.MkdirAll(filepath.Join(app, "Frameworks"), 0o755); err != nil {
		return failed(err)
	}
	if err := os.Rename(filepath.Join(src, "ps4_app"), filepath.Join(app, "ps4_app")); err != nil {
		return failed(err)
	}
	if err := copyFile(filepath.Join(iosTC, "Frameworks/libvulkan_kosmickrisp.dylib"), filepath.Join(app, "Frameworks/libvulkan_kosmickrisp.dylib"), 0o755); err != nil {
		return failed(err)
	}
	// Game-derived and only in this personal IPA: the guest memory image (decision 0010).
	if err := os.Rename(filepath.Join(work, "guest_image.bin"), filepath.Join(app, "guest_image.bin")); err != nil {
		return failed(err)
	}
	// The shaders the game met on this Mac (docs/dev/pipeline-cache.md), so the iPhone builds them while the
	// game starts. The app checks that they fit its version and graphics device.
	pipelines := filepath.Join(titleDir(support, game.TitleID), "pipelines.bin")
	if _, err := os.Stat(pipelines); err == nil {
		if err := copyFile(pipelines, filepath.Join(app, "pipelines.bin"), 0o644); err != nil {
			return failed(err)
		}
	}
	plist := filepath.Join(app, "Info.plist")
	if err := copyFile(filepath.Join(iosTC, "Info.plist"), plist, 0o644); err != nil {
		return failed(err)
	}
	bundleID := game.Profile.IOSBundleID
	if bundleID == "" {
		bundleID = "com.personadancing.recomp." + strings.ToLower(game.TitleID)
	}
	plutil := func(args ...string) error {
		return runLogged(ctx, work, env, log, "/usr/bin/plutil", append(args, plist)...)
	}
	steps := [][]string{{"-replace", "CFBundleIdentifier", "-string", bundleID}, {"-replace", "CFBundleName", "-string", game.Title},
		{"-replace", "CFBundleDisplayName", "-string", game.Title}, {"-replace", "PS4RecompTitleID", "-string", game.TitleID},
		{"-replace", "CFBundleSupportedPlatforms", "-json", `["iPhoneOS"]`}, {"-replace", "DTPlatformName", "-string", "iphoneos"},
		// The SDK the app is built with, as Xcode records it (the system reads the Mach-O's LC_BUILD_VERSION).
		{"-replace", "DTSDKName", "-string", "iphoneos" + sdkVersion}, {"-replace", "DTSDKBuild", "-string", sdkBuild},
		{"-replace", "DTPlatformVersion", "-string", sdkVersion}, {"-replace", "DTPlatformBuild", "-string", sdkBuild}}
	icon := filepath.Join(game.Dir, "sce_sys/icon0.png")
	if _, err := os.Stat(icon); err == nil {
		for _, item := range iosIcons {
			if err := runLogged(ctx, work, env, log, "/usr/bin/sips", "-s", "format", "png", "-z", item.pixels, item.pixels, icon,
				"--out", filepath.Join(app, item.name)); err != nil {
				return failed(err)
			}
		}
		steps = append(steps, []string{"-replace", "CFBundleIcons", "-json", `{"CFBundlePrimaryIcon":{"CFBundleIconFiles":["AppIcon60x60"]}}`},
			[]string{"-replace", "CFBundleIcons~ipad", "-json", `{"CFBundlePrimaryIcon":{"CFBundleIconFiles":["AppIcon60x60","AppIcon76x76","AppIcon83.5x83.5"]}}`})
	}
	steps = append(steps, []string{"-convert", "binary1"})
	for _, step := range steps {
		if err := plutil(step...); err != nil {
			return failed(err)
		}
	}
	if err := os.WriteFile(filepath.Join(app, "PkgInfo"), []byte("APPL????"), 0o644); err != nil {
		return failed(err)
	}
	if err := checkIOSMachO(ctx, filepath.Join(app, "Frameworks/libvulkan_kosmickrisp.dylib")); err != nil {
		return failed(err)
	}
	if err := runLogged(ctx, work, env, log, "/usr/bin/codesign", "--force", "--sign", "-", "--timestamp=none",
		filepath.Join(app, "Frameworks/libvulkan_kosmickrisp.dylib")); err != nil {
		return failed(err)
	}
	if err := runLogged(ctx, work, env, log, "/usr/bin/codesign", "--force", "--sign", "-", "--entitlements",
		filepath.Join(iosTC, "ps4recomp.entitlements"), "--timestamp=none", app); err != nil {
		return failed(err)
	}
	if err := runLogged(ctx, work, env, log, "/usr/bin/codesign", "--verify", "--deep", "--strict", app); err != nil {
		return failed(err)
	}
	if err := os.MkdirAll(output, 0o755); err != nil {
		return failed(err)
	}
	ipa := filepath.Join(output, bundleName(game.Title)+".ipa")
	if err := zipDir(app, "Payload", ipa+".partial"); err != nil {
		return failed(err)
	}
	if err := os.Rename(ipa+".partial", ipa); err != nil {
		return failed(err)
	}
	clock.close()
	removeObjects(src)
	fmt.Fprintf(log, "\nstage seconds: %v\nIPA: %s\n", clock.seconds, ipa)
	summary, _ := json.Marshal(clock.seconds)
	_ = os.WriteFile(filepath.Join(work, "stage-seconds.json"), summary, 0o644)
	emit("done", map[string]any{"ipa": ipa, "log": logPath, "stage_seconds": clock.seconds, "title": game.Title})
	return 0
}
