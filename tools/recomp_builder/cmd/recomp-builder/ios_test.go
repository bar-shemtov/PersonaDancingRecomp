// SPDX-License-Identifier: GPL-2.0-only

package main

import "testing"

func TestVersionAtLeast(t *testing.T) {
	cases := []struct {
		version, minimum string
		want             bool
	}{
		{"27.1", "27.1", true}, {"27.2", "27.1", true}, {"28.0", "27.1", true}, {"27.1.1", "27.1", true},
		{"27.0", "27.1", false}, {"26.4", "27.1", false}, {"27", "27.1", false}, {"", "27.1", false},
		{"27.x", "27.1", false}, {" 27.1\n", "27.1", true},
	}
	for _, c := range cases {
		if got := versionAtLeast(c.version, c.minimum); got != c.want {
			t.Errorf("versionAtLeast(%q, %q) = %v, want %v", c.version, c.minimum, got, c.want)
		}
	}
}
