// SPDX-License-Identifier: GPL-2.0-or-later
package disasm

import (
	"golang.org/x/arch/x86/x86asm"
	"testing"
)

func copyBeforeGuard() []Instruction {
	return []Instruction{
		{Inst: x86asm.Inst{Op: x86asm.MOV, Args: x86asm.Args{x86asm.EDX, x86asm.ECX}}},
		{Inst: x86asm.Inst{Op: x86asm.CMP, Args: x86asm.Args{x86asm.ECX, x86asm.Imm(6)}}},
		{Inst: x86asm.Inst{Op: x86asm.JA, Args: x86asm.Args{x86asm.Rel(16)}}},
	}
}

func TestCopiedIndexBeforeGuardHasSevenEntries(t *testing.T) {
	if count := switchTableCount(copyBeforeGuard(), x86asm.RDX); count != 7 {
		t.Fatalf("copied index bound = %d, want seven entries", count)
	}
}

func TestChangedSourceDoesNotBoundOlderCopy(t *testing.T) {
	window := copyBeforeGuard()
	window = append(window[:1], append([]Instruction{{Inst: x86asm.Inst{
		Op: x86asm.ADD, Args: x86asm.Args{x86asm.ECX, x86asm.Imm(1)}}}}, window[1:]...)...)
	if count := switchTableCount(window, x86asm.RDX); count != 0 {
		t.Fatalf("obsolete source value incorrectly bounded: %d", count)
	}
}

func TestPartialByteCopyDoesNotProveFullIndexBound(t *testing.T) {
	window := copyBeforeGuard()
	window[0].Inst.Args = x86asm.Args{x86asm.DL, x86asm.CL}
	if count := switchTableCount(window, x86asm.RDX); count != 0 {
		t.Fatalf("partial register copy incorrectly bounded full index: %d", count)
	}
}
