// SPDX-License-Identifier: GPL-2.0-only

package main

import "testing"

func TestSetTOMLFolder(t *testing.T) {
	cases := []struct{ in, section, value, want string }{
		{"", "dlc", "/a", "[dlc]\nfolder = \"/a\"\n"},
		{"[dlc]\n# c\nfolder = \"\"\n\n[saves]\nfolder = \"\"\n", "saves", `C:\x "q"`,
			"[dlc]\n# c\nfolder = \"\"\n\n[saves]\nfolder = \"C:\\\\x \\\"q\\\"\"\n"},
		{"[dlc]\n# only a comment\n\n[input]\nmouse = true\n", "dlc", "/d", "[dlc]\n# only a comment\n\nfolder = \"/d\"\n[input]\nmouse = true\n"},
		{"[system]\nisPS4Pro = false", "saves", "/s", "[system]\nisPS4Pro = false\n\n[saves]\nfolder = \"/s\"\n"},
		{"[saves]\n", "saves", "/s", "[saves]\nfolder = \"/s\"\n"},
	}
	for _, c := range cases {
		if got := setTOMLFolder(c.in, c.section, c.value); got != c.want {
			t.Errorf("setTOMLFolder(%q, %q, %q) = %q, want %q", c.in, c.section, c.value, got, c.want)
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
