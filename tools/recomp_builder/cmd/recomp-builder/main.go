// SPDX-License-Identifier: GPL-2.0-only

// recomp-builder builds the game on the user's Mac from the user's own decrypted game files
// (docs/decisions/0010-distribution-without-game-code.md). The launcher app runs it; it prints one
// JSON object per line on stdout (events) and writes the detailed log to a file.
//
//	recomp-builder doctor [--ios]
//	recomp-builder check-game --game DIR --resources DIR
//	recomp-builder status --game DIR --resources DIR --support DIR --app-version V
//	recomp-builder build-macos --game DIR --resources DIR --support DIR --app-version V [--jobs N]
//	recomp-builder build-ios --game DIR --resources DIR --support DIR --output DIR [--jobs N]
//	recomp-builder set-folders --game DIR --resources DIR --support DIR [--dlc DIR] [--saves DIR]
//	                           [--other-game DIR] [--other-dlc DIR] [--menus auto|p3|p5]
//	                           [--persona4 DIR] [--persona4-dlc DIR] [--persona4-japanese DIR]
//	                           [--clear dlc,saves,other-game,other-dlc,persona4,persona4-dlc,persona4-japanese]
//
// Development and test commands (tests/runtime/recomp_builder_test.py):
//
//	recomp-builder prepare-elf --in eboot.bin --out eboot.elf
//	recomp-builder ninja-edit --in build.ninja --out build.ninja --ops ops.json
package main

import (
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
)

// Version identifies this builder; it is part of the rebuild key.
const Version = "2"

// emit writes one JSON event line on stdout.
func emit(event string, fields map[string]any) {
	if fields == nil {
		fields = map[string]any{}
	}
	fields["event"] = event
	data, _ := json.Marshal(fields)
	fmt.Println(string(data))
}

// userError is a failure with a message for the user and an optional kind the launcher can act on.
type userError struct {
	Kind    string
	Message string
}

func (e *userError) Error() string { return e.Message }

func failWith(err error, stage, logPath string) int {
	fields := map[string]any{"message": err.Error(), "stage": stage}
	var ue *userError
	if errors.As(err, &ue) {
		fields["kind"] = ue.Kind
	}
	if errors.Is(err, context.Canceled) {
		fields["kind"] = "cancelled"
		fields["message"] = "The build was cancelled."
	}
	if logPath != "" {
		fields["log"] = logPath
	}
	emit("error", fields)
	return 1
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: recomp-builder doctor|check-game|status|build-macos|build-ios|set-folders|prepare-elf|ninja-edit ...")
		os.Exit(2)
	}
	command, args := os.Args[1], os.Args[2:]
	fs := flag.NewFlagSet(command, flag.ExitOnError)
	game := fs.String("game", "", "decrypted game folder (eboot.bin, sce_sys/param.sfo)")
	resources := fs.String("resources", "", "the app's Resources folder (toolchain/, profiles/)")
	support := fs.String("support", defaultSupport(), "settings root (~/Library/Application Support/PS4Recomp)")
	appVersion := fs.String("app-version", "dev", "launcher version (part of the rebuild key)")
	jobs := fs.Int("jobs", defaultJobs(), "parallel compiler jobs")
	output := fs.String("output", "", "build-ios: folder for the IPA")
	ios := fs.Bool("ios", false, "doctor: also check for the iOS SDK")
	dlc := fs.String("dlc", "", "set-folders: DLC folder")
	saves := fs.String("saves", "", "set-folders: save-data root")
	otherGame := fs.String("other-game", "", "set-folders: decrypted folder of the other game, for its songs")
	otherDLC := fs.String("other-dlc", "", "set-folders: DLC folder of the other game")
	four := fs.String("persona4", "", "set-folders: decrypted folder of Persona 4: Dancing All Night, for its songs")
	fourDLC := fs.String("persona4-dlc", "", "set-folders: DLC folder of Persona 4")
	fourJapanese := fs.String("persona4-japanese", "", "set-folders: a folder of Persona 4 with Japanese voices")
	menus := fs.String("menus", "", "set-folders: whose menus the game shows, auto, p3 or p5")
	clear := fs.String("clear", "", "set-folders: comma-separated folders to forget: dlc, saves, other-game, other-dlc, persona4, persona4-dlc, persona4-japanese")
	in := fs.String("in", "", "input file")
	out := fs.String("out", "", "output file")
	ops := fs.String("ops", "", "ninja-edit: JSON list of edits")
	_ = fs.Parse(args)

	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer stop()

	absolute := func(path string) string {
		if path == "" {
			return ""
		}
		resolved, err := filepath.Abs(path)
		if err != nil {
			return path
		}
		return resolved
	}
	*game, *resources, *support, *output = absolute(*game), absolute(*resources), absolute(*support), absolute(*output)

	switch command {
	case "doctor":
		os.Exit(doctor(*ios))
	case "check-game":
		info, err := checkGame(*game, *resources)
		if err != nil {
			os.Exit(failWith(err, "check", ""))
		}
		emit("game", info.fields())
	case "status":
		os.Exit(status(*game, *resources, *support, *appVersion))
	case "build-macos":
		os.Exit(buildMacOS(ctx, *game, *resources, *support, *appVersion, *jobs))
	case "build-ios":
		os.Exit(buildIOS(ctx, *game, *resources, *support, *output, *jobs))
	case "set-folders":
		os.Exit(setFolders(*game, *resources, *support,
			folders{dlc: *dlc, saves: *saves, otherGame: *otherGame, otherDLC: *otherDLC, menus: *menus, clear: *clear,
				persona4: *four, persona4DLC: *fourDLC, persona4Japanese: *fourJapanese}))
	case "prepare-elf":
		os.Exit(prepareELFCommand(*in, *out))
	case "ninja-edit":
		os.Exit(ninjaEditCommand(*in, *out, *ops))
	default:
		fmt.Fprintf(os.Stderr, "unknown command %q\n", command)
		os.Exit(2)
	}
}
