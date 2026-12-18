// SPDX-License-Identifier: GPL-2.0-or-later
// Development-only driver: emit actual lifter statements for synthetic ALU instructions.
package main

import (
	"fmt"
	"strings"

	"ps4-recomp/pkg/disasm"
	"ps4-recomp/pkg/lifter"

	"golang.org/x/arch/x86/x86asm"
)

func main() {
	l := lifter.NewLifter(nil)
	ops := []x86asm.Op{x86asm.ADD, x86asm.SUB, x86asm.ADC, x86asm.SBB, x86asm.AND, x86asm.OR, x86asm.XOR, x86asm.INC, x86asm.DEC}
	for i, bits := range []int{8, 16, 32, 64} {
		dst := []x86asm.Reg{x86asm.AL, x86asm.AX, x86asm.EAX, x86asm.RAX}[i]
		src := []x86asm.Reg{x86asm.BL, x86asm.BX, x86asm.EBX, x86asm.RBX}[i]
		for opID, op := range ops {
			args := x86asm.Args{dst, src}
			if op == x86asm.INC || op == x86asm.DEC {
				args[1] = nil
			}
			inst := disasm.Instruction{Inst: x86asm.Inst{Op: op, Args: args, MemBytes: bits / 8}}
			lines, err := l.LiftInstruction(inst, 0, nil)
			if err != nil {
				panic(err)
			}
			fmt.Printf("static void lifted_%d_%d(GuestContext *ctx) {\n%s\n}\n", bits, opID, strings.Join(lines, "\n"))
		}
	}
	fmt.Println("static void lifted(GuestContext *ctx, unsigned bits, unsigned op) {")
	fmt.Println("switch (bits * 16 + op) {")
	for _, bits := range []int{8, 16, 32, 64} {
		for opID := range ops {
			fmt.Printf("case %d: lifted_%d_%d(ctx); break;\n", bits*16+opID, bits, opID)
		}
	}
	fmt.Println("default: abort(); } }")
}
