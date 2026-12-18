// SPDX-License-Identifier: GPL-2.0-or-later
package main

import (
	"ps4-recomp/pkg/elfloader"
	"strings"
	"testing"
)

func TestRejectUnsupportedInstruction(t *testing.T) {
	// Project-owned UD2 format fixture, not bytes from any game.
	image := &elfloader.LoadedELF{MemoryImage: []byte{0x0f, 0x0b}}
	_, err := inspect(image, 0, 2)
	if err == nil || !strings.Contains(err.Error(), "unsupported slice opcode UD2") {
		t.Fatalf("expected explicit UD2 rejection, got %v", err)
	}
}

func TestRejectExternalCall(t *testing.T) {
	image := &elfloader.LoadedELF{MemoryImage: []byte{0xe8, 0, 0, 0, 0}}
	_, err := inspect(image, 0, 5)
	if err == nil || !strings.Contains(err.Error(), "CALL") {
		t.Fatalf("expected explicit call rejection, got %v", err)
	}
}

func TestRejectIndirectDispatch(t *testing.T) {
	image := &elfloader.LoadedELF{MemoryImage: []byte{0xff, 0xe0}}
	_, err := inspect(image, 0, 2)
	if err == nil || !strings.Contains(err.Error(), "indirect control flow") {
		t.Fatalf("expected indirect jump rejection, got %v", err)
	}
}

func TestRejectEscapingBranch(t *testing.T) {
	image := &elfloader.LoadedELF{MemoryImage: []byte{0xeb, 0x10}}
	_, err := inspect(image, 0, 2)
	if err == nil || !strings.Contains(err.Error(), "external control target") {
		t.Fatalf("expected external branch rejection, got %v", err)
	}
}
