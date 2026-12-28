// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestSetTOMLString(t *testing.T) {
	cases := []struct{ in, section, key, value, want string }{
		{"", "dlc", "folder", "/a", "[dlc]\nfolder = \"/a\"\n"},
		{"[dlc]\n# c\nfolder = \"\"\n\n[saves]\nfolder = \"\"\n", "saves", "folder", `C:\x "q"`,
			"[dlc]\n# c\nfolder = \"\"\n\n[saves]\nfolder = \"C:\\\\x \\\"q\\\"\"\n"},
		{"[dlc]\n# only a comment\n\n[input]\nmouse = true\n", "dlc", "folder", "/d", "[dlc]\n# only a comment\n\nfolder = \"/d\"\n[input]\nmouse = true\n"},
		{"[system]\nisPS4Pro = false", "saves", "folder", "/s", "[system]\nisPS4Pro = false\n\n[saves]\nfolder = \"/s\"\n"},
		{"[saves]\n", "saves", "folder", "/s", "[saves]\nfolder = \"/s\"\n"},
		{"[otherGame]\nfolder = \"/g\"\n", "otherGame", "dlcFolder", "/d", "[otherGame]\nfolder = \"/g\"\ndlcFolder = \"/d\"\n"},
		{"[otherGame]\ndlcFolder = \"/d\"\n", "otherGame", "folder", "/g", "[otherGame]\ndlcFolder = \"/d\"\nfolder = \"/g\"\n"},
	}
	for _, c := range cases {
		if got := setTOMLString(c.in, c.section, c.key, c.value); got != c.want {
			t.Errorf("setTOMLString(%q, %q, %q, %q) = %q, want %q", c.in, c.section, c.key, c.value, got, c.want)
		}
	}
}

func TestBundleName(t *testing.T) {
	if got := bundleName("A: B/C?"); got != "A- B-C-" {
		t.Errorf("bundleName = %q", got)
	}
	if got := bundleName(" . "); got != "ps4_app" {
		t.Errorf("bundleName empty = %q", got)
	}
}

func TestCheckDLC(t *testing.T) {
	dir := t.TempDir()
	write := func(name string) {
		path := filepath.Join(dir, name)
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, nil, 0o644); err != nil {
			t.Fatal(err)
		}
	}
	if err := checkDLC(dir); err != nil {
		t.Errorf("empty folder: %v", err)
	}
	write("a.pkg")
	if err := checkDLC(dir); err == nil {
		t.Error("a folder of packages was accepted")
	}
	write("ADDON/sce_sys/param.sfo")
	if err := checkDLC(dir); err != nil {
		t.Errorf("extracted add-ons: %v", err)
	}
	if checkDLC(filepath.Join(dir, "none")) == nil || checkDLC(filepath.Join(dir, "a.pkg")) == nil {
		t.Error("something that is no folder was accepted")
	}
}

func TestGetTOMLString(t *testing.T) {
	for _, value := range []string{"/games/P5D", `/a "b"\c`, ""} {
		text := setTOMLString("[display]\nfolder = \"/no\"\n", "otherGame", "folder", value)
		if got := getTOMLString(text, "otherGame", "folder"); got != value {
			t.Errorf("read back %q as %q from %q", value, got, text)
		}
	}
	for _, text := range []string{"", "[otherGame]\ndlcFolder = \"/x\"\n", "[otherGame]\nfolder = 3\n", "folder = \"/x\"\n"} {
		if got := getTOMLString(text, "otherGame", "folder"); got != "" {
			t.Errorf("%q gives %q", text, got)
		}
	}
}
