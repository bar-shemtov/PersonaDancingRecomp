// SPDX-License-Identifier: GPL-2.0-or-later
// Project-owned bounded adapter around the pinned PS4Recomp packages.
package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strings"

	"golang.org/x/arch/x86/x86asm"
	"ps4-recomp/pkg/disasm"
	"ps4-recomp/pkg/elfloader"
	"ps4-recomp/pkg/lifter"
)

const expectedELF = "b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4"

func outputPolicy(path string) error {
	rootBytes, err := exec.Command("git", "rev-parse", "--show-toplevel").Output()
	if err != nil {
		return err
	}
	root := strings.TrimSpace(string(rootBytes))
	absolute, err := filepath.Abs(path)
	if err != nil {
		return err
	}
	ancestor := absolute
	tail := []string{}
	for {
		if _, err := os.Stat(ancestor); err == nil {
			break
		}
		tail = append([]string{filepath.Base(ancestor)}, tail...)
		parent := filepath.Dir(ancestor)
		if parent == ancestor {
			return fmt.Errorf("no output ancestor")
		}
		ancestor = parent
	}
	resolved, err := filepath.EvalSymlinks(ancestor)
	if err != nil {
		return err
	}
	resolved = filepath.Join(append([]string{resolved}, tail...)...)
	relative, err := filepath.Rel(root, resolved)
	if err != nil {
		return err
	}
	if !strings.HasPrefix(relative, "local"+string(filepath.Separator)) && !strings.HasPrefix(relative, "generated"+string(filepath.Separator)) {
		return fmt.Errorf("game-derived outputs must stay in ignored local/ or generated/")
	}
	return nil
}

type decoded struct {
	Address uint64 `json:"address"`
	Length  int    `json:"length"`
	Opcode  string `json:"opcode"`
	Text    string `json:"text"`
}

type candidate struct {
	Start        uint64    `json:"start"`
	End          uint64    `json:"end"`
	Instructions []decoded `json:"instructions"`
	Memory       bool      `json:"memory"`
	Branches     int       `json:"branches"`
}

func allowed(op x86asm.Op) bool {
	switch op {
	case x86asm.MOV, x86asm.MOVZX, x86asm.MOVSX, x86asm.MOVSXD,
		x86asm.LEA, x86asm.PUSH, x86asm.POP, x86asm.RET, x86asm.NOP,
		x86asm.ADD, x86asm.SUB, x86asm.AND, x86asm.OR, x86asm.XOR,
		x86asm.CMP, x86asm.TEST, x86asm.NOT, x86asm.NEG:
		return true
	default:
		name := op.String()
		return lifter.IsJcc(op) || strings.HasPrefix(name, "CMOV") || strings.HasPrefix(name, "SET") || op == x86asm.JMP
	}
}

func inspect(loaded *elfloader.LoadedELF, start, end uint64) (*candidate, error) {
	if start >= end || end-start > 256 || end > uint64(len(loaded.MemoryImage)) {
		return nil, fmt.Errorf("invalid bounded extent %#x..%#x", start, end)
	}
	c := &candidate{Start: start, End: end}
	boundaries := make(map[uint64]bool)
	targets := make([]uint64, 0)
	returns := 0
	for pc := start; pc < end; {
		inst, err := x86asm.Decode(loaded.MemoryImage[pc:end], 64)
		if err != nil || inst.Len == 0 || inst.Op == 0 {
			return nil, fmt.Errorf("decode failed at %#x: %v", pc, err)
		}
		if !allowed(inst.Op) || !lifter.IsOpcodeSupported(inst.Op) {
			return nil, fmt.Errorf("unsupported slice opcode %s at %#x", inst.Op, pc)
		}
		for _, prefix := range inst.Prefix {
			if prefix&0xff == x86asm.PrefixLOCK || prefix&0xff == x86asm.PrefixREP || prefix&0xff == x86asm.PrefixREPN {
				return nil, fmt.Errorf("unsupported prefix at %#x", pc)
			}
		}
		if inst.Op == x86asm.RET {
			if inst.Args[0] != nil {
				return nil, fmt.Errorf("RET immediate unsupported")
			}
			returns++
		}
		if inst.Op == x86asm.JMP || lifter.IsJcc(inst.Op) {
			if _, ok := inst.Args[0].(x86asm.Rel); !ok {
				return nil, fmt.Errorf("indirect control flow unsupported at %#x", pc)
			}
		}
		for _, arg := range inst.Args {
			switch a := arg.(type) {
			case x86asm.Reg:
				if a >= x86asm.X0 {
					return nil, fmt.Errorf("non-GPR register at %#x", pc)
				}
			case x86asm.Mem:
				if a.Segment != 0 || a.Base == x86asm.RIP {
					return nil, fmt.Errorf("global/TLS dependency at %#x", pc)
				}
				if inst.Op != x86asm.LEA && a.Base != x86asm.RSP && a.Base != x86asm.RBP {
					c.Memory = true
				}
			case x86asm.Rel:
				target := uint64(int64(pc) + int64(inst.Len) + int64(a))
				if target < start || target >= end {
					return nil, fmt.Errorf("external control target %#x at %#x", target, pc)
				}
				targets = append(targets, target)
				c.Branches++
			}
		}
		boundaries[pc] = true
		c.Instructions = append(c.Instructions, decoded{pc, inst.Len, inst.Op.String(), x86asm.IntelSyntax(inst, pc, nil)})
		pc += uint64(inst.Len)
	}
	for _, target := range targets {
		if !boundaries[target] {
			return nil, fmt.Errorf("branch into instruction at %#x", target)
		}
	}
	if returns == 0 || len(c.Instructions) < 8 || len(c.Instructions) > 80 {
		return nil, fmt.Errorf("not a bounded nontrivial returning slice")
	}
	return c, nil
}

func run() error {
	input := flag.String("elf", "", "validated P3D prepared ELF")
	output := flag.String("output", "", "fresh ignored output directory")
	start := flag.Uint64("start", 0, "selected guest start (0 for discovery)")
	end := flag.Uint64("end", 0, "selected guest end")
	contract := flag.String("contract", "", "fixture contract: any-nonzero-u64-four-fields")
	flag.Parse()
	if *input == "" || *output == "" {
		return fmt.Errorf("--elf and --output required")
	}
	if err := outputPolicy(*output); err != nil {
		return err
	}
	data, err := os.ReadFile(*input)
	if err != nil {
		return err
	}
	digest := sha256.Sum256(data)
	if hex.EncodeToString(digest[:]) != expectedELF {
		return fmt.Errorf("P3D executable identity mismatch")
	}
	loaded, err := elfloader.LoadELF(*input)
	if err != nil {
		return err
	}
	if len(loaded.FuncBounds) == 0 {
		return fmt.Errorf("no unwind function bounds found")
	}
	if _, err := os.Stat(*output); !os.IsNotExist(err) {
		return fmt.Errorf("output must be fresh")
	}
	if err := os.MkdirAll(*output, 0755); err != nil {
		return err
	}
	if *start == 0 {
		candidates := make([]candidate, 0)
		for _, bounds := range loaded.FuncBounds {
			c, err := inspect(loaded, bounds.Start, bounds.End)
			if err == nil {
				candidates = append(candidates, *c)
			}
		}
		sort.Slice(candidates, func(i, j int) bool { return candidates[i].Start < candidates[j].Start })
		result := map[string]any{"elf_sha256": expectedELF, "unwind_extents": len(loaded.FuncBounds), "candidates": candidates}
		encoded, err := json.MarshalIndent(result, "", "  ")
		if err != nil {
			return err
		}
		if err := os.WriteFile(filepath.Join(*output, "candidates.json"), append(encoded, '\n'), 0644); err != nil {
			return err
		}
		fmt.Printf("Unwind extents: %d; bounded integer candidates: %d\n", len(loaded.FuncBounds), len(candidates))
		return nil
	}
	c, err := inspect(loaded, *start, *end)
	if err != nil {
		return err
	}
	if *contract != "any-nonzero-u64-four-fields" {
		return fmt.Errorf("an explicit supported fixture contract is required")
	}
	fieldSet := make(map[uint64]bool)
	for _, info := range c.Instructions {
		inst, err := x86asm.Decode(loaded.MemoryImage[info.Address:*end], 64)
		if err != nil {
			return err
		}
		switch inst.Op {
		case x86asm.MOV, x86asm.CMP, x86asm.SETNE, x86asm.JE, x86asm.JNE, x86asm.RET:
		default:
			return fmt.Errorf("opcode %s not enabled by the minimal runtime", inst.Op)
		}
		for _, arg := range inst.Args {
			if memory, ok := arg.(x86asm.Mem); ok {
				if memory.Base != x86asm.RDI || memory.Index != 0 || memory.Disp < 0 || memory.Disp > 2048 || inst.MemBytes != 8 {
					return fmt.Errorf("unsupported fixture memory contract at %#x", info.Address)
				}
				fieldSet[uint64(memory.Disp)] = true
			}
		}
	}
	if len(fieldSet) != 4 || len(c.Instructions) > 64 {
		return fmt.Errorf("fixture requires four fields and <=64 instructions")
	}
	var matched bool
	for _, bounds := range loaded.FuncBounds {
		if bounds.Start == *start && bounds.End == *end {
			matched = true
		}
	}
	if !matched {
		return fmt.Errorf("selected bounds do not match unwind extent")
	}
	d, err := disasm.NewDisassembler(loaded)
	if err != nil {
		return err
	}
	d.SkipFlagLiveness = true
	fn, calls, err := d.DisasmFunction(*start)
	if err != nil {
		return err
	}
	if len(calls) != 0 || d.CapHits != 0 || d.PrivilegedStops != 0 {
		return fmt.Errorf("incomplete/escaping decode")
	}
	// Preserve all final architectural flags, not only those used by the guest CFG.
	l := lifter.NewLifter(map[uint64]bool{*start: true})
	emitted := make(map[uint64]bool)
	var body strings.Builder
	fmt.Fprintf(&body, "#include \"slice_context.h\"\nvoid fn_0x%x(GuestContext *ctx) {\n", *start)
	for _, blockAddr := range fn.BlockOrder {
		fmt.Fprintf(&body, "loc_0x%x:;\n", blockAddr)
		for _, inst := range fn.Blocks[blockAddr].Insts {
			if inst.Address < *start || inst.Address+uint64(inst.Inst.Len) > *end {
				return fmt.Errorf("CFG leaves selected bounds")
			}
			if emitted[inst.Address] {
				return fmt.Errorf("duplicate CFG instruction")
			}
			emitted[inst.Address] = true
			inst.SkipFlags = false
			lines, err := l.LiftInstruction(inst, inst.Address+uint64(inst.Inst.Len), fn)
			if err != nil {
				return err
			}
			fmt.Fprintf(&body, "ctx->rip = 0x%xULL; slice_step(ctx);\n", inst.Address)
			for _, line := range lines {
				body.WriteString(line)
				body.WriteByte('\n')
			}
		}
	}
	for _, info := range c.Instructions {
		if !emitted[info.Address] {
			return fmt.Errorf("CFG omits instruction at %#x", info.Address)
		}
	}
	body.WriteString("slice_fail(ctx, \"fell out of function\", ctx->rip);\n}\n")
	if strings.Contains(body.String(), "recomp_dispatch") {
		return fmt.Errorf("slice requires external dispatch")
	}
	if err := os.WriteFile(filepath.Join(*output, "slice.c"), []byte(body.String()), 0644); err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(*output, "original.bin"), loaded.MemoryImage[*start:*end], 0644); err != nil {
		return err
	}
	fields := make([]uint64, 0, 4)
	for offset := range fieldSet {
		fields = append(fields, offset)
	}
	sort.Slice(fields, func(i, j int) bool { return fields[i] < fields[j] })
	var header strings.Builder
	fmt.Fprintf(&header, "#ifndef SLICE_GENERATED_H\n#define SLICE_GENERATED_H\n#define SLICE_FUNCTION fn_0x%x\n#define SLICE_GUEST_START 0x%xULL\n#define SLICE_GUEST_END 0x%xULL\n#define SLICE_ELF_SHA256 \"%s\"\n", *start, *start, *end, expectedELF)
	header.WriteString("static const uint64_t slice_field_offsets[4] = {")
	for _, offset := range fields {
		fmt.Fprintf(&header, "0x%xULL,", offset)
	}
	header.WriteString("};\nstatic const uint64_t slice_instruction_addresses[] = {")
	for _, info := range c.Instructions {
		fmt.Fprintf(&header, "0x%xULL,", info.Address)
	}
	fmt.Fprintf(&header, "};\n#define SLICE_INSTRUCTION_COUNT %d\nvoid SLICE_FUNCTION(GuestContext *ctx);\n#endif\n", len(c.Instructions))
	if err := os.WriteFile(filepath.Join(*output, "slice_generated.h"), []byte(header.String()), 0644); err != nil {
		return err
	}
	codeHash := sha256.Sum256(loaded.MemoryImage[*start:*end])
	encoded, err := json.MarshalIndent(map[string]any{"elf_sha256": expectedELF, "candidate": c, "flags_liveness_disabled": true, "emission": "public lifter; no emitter/shim rewriting", "function_sha256": hex.EncodeToString(codeHash[:]), "fixture_contract": *contract, "field_offsets": fields, "bounds_source": "PS4Recomp recovered unwind extent; linear and CFG instruction sets agree"}, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(*output, "slice-manifest.json"), append(encoded, '\n'), 0644)
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, "Slice generation failed:", err)
		os.Exit(2)
	}
}
