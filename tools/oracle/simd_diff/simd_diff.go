// SPDX-License-Identifier: GPL-2.0-or-later
// Development-only SIMD/FP differential oracle driver. Never linked into the app.
//
// Subcommands:
//
//	inventory -elf E -app-dir A -out DIR
//	    Decode every reachable function the translator would translate (main
//	    executable plus linked companion PRX modules) and write opcode-form and
//	    per-function SIMD histograms under DIR (game-derived; keep it ignored).
//	emit -cases FILE -object OBJ -out DIR
//	    Decode each assembled case instruction in OBJ (a Mach-O x86_64 object built
//	    from the generated cases.S), lift it with the real lifter and write the
//	    ARM64 C include plus a case manifest.
//	asm -cases FILE -out DIR
//	    Expand the case list into cases.S (x86_64, Intel syntax) and case metadata.
package main

import (
	"bufio"
	"debug/macho"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"

	"ps4-recomp/pkg/disasm"
	"ps4-recomp/pkg/elfloader"
	"ps4-recomp/pkg/lifter"

	"golang.org/x/arch/x86/x86asm"
)

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: simd_diff inventory|asm|emit ...")
		os.Exit(2)
	}
	var err error
	switch os.Args[1] {
	case "inventory":
		err = inventory(os.Args[2:])
	case "asm":
		err = asmCases(os.Args[2:])
	case "emit":
		err = emit(os.Args[2:])
	default:
		err = fmt.Errorf("unknown subcommand %q", os.Args[1])
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "simd_diff:", err)
		os.Exit(1)
	}
}

// ---------------------------------------------------------------------------
// Inventory

func regKind(r x86asm.Reg) string {
	switch {
	case r >= x86asm.X0 && r <= x86asm.X15:
		return "xmm"
	case r >= x86asm.Y0 && r <= x86asm.Y15:
		return "ymm"
	case r >= x86asm.M0 && r <= x86asm.M7:
		return "mm"
	case r >= x86asm.F0 && r <= x86asm.F7:
		return "st"
	case r >= x86asm.AL && r <= x86asm.R15B:
		return "r8"
	case r >= x86asm.AX && r <= x86asm.R15W:
		return "r16"
	case r >= x86asm.EAX && r <= x86asm.R15L:
		return "r32"
	case r >= x86asm.RAX && r <= x86asm.R15:
		return "r64"
	}
	return "reg"
}

func signature(inst x86asm.Inst) (string, bool) {
	var parts []string
	vector := false
	for _, a := range inst.Args {
		if a == nil {
			break
		}
		switch v := a.(type) {
		case x86asm.Reg:
			k := regKind(v)
			if k == "xmm" || k == "ymm" || k == "mm" || k == "st" {
				vector = true
			}
			parts = append(parts, k)
		case x86asm.Mem:
			parts = append(parts, "m"+strconv.Itoa(inst.MemBytes*8))
		case x86asm.Imm:
			parts = append(parts, "imm")
		case x86asm.Rel:
			parts = append(parts, "rel")
		default:
			parts = append(parts, "?")
		}
	}
	name := inst.Op.String()
	if strings.HasPrefix(name, "F") || strings.Contains(name, "MXCSR") || strings.HasPrefix(name, "FX") {
		vector = true
	}
	return name + " " + strings.Join(parts, ","), vector
}

type formStat struct {
	count int
	funcs map[uint64]bool
	first uint64
}

// Register pools for synthesized cases. r15 is the memory base and rsp is the
// host stack, so neither appears as an operand.
var (
	vecLow  = []int{1, 2, 3, 4}
	vecHigh = []int{9, 10, 11, 12}
	gprPool = map[string][]string{
		"r64": {"rcx", "rdx", "r9", "r11"},
		"r32": {"ecx", "edx", "r9d", "r11d"},
		"r16": {"cx", "dx", "r9w", "r11w"},
		"r8":  {"cl", "dl", "r9b", "r11b"},
	}
	memSize = map[int]string{1: "byte", 2: "word", 4: "dword", 8: "qword", 10: "tbyte", 16: "xmmword", 32: "ymmword"}
)

func mnemonic(op x86asm.Op) string {
	switch op {
	case x86asm.MOVSD_XMM:
		return "movsd"
	case x86asm.CMPSD_XMM:
		return "cmpsd"
	}
	return strings.ToLower(op.String())
}

// caseText renders inst as an assembler line using canonical operand registers
// that preserve the instruction's register aliasing pattern. Immediates become
// "%IMM%" and are returned separately. ok is false for forms the harness cannot
// model (state-management memory images, implicit-register-only exceptions).
func caseText(inst x86asm.Inst, vec []int) (text string, imm int64, hasImm, ok bool) {
	var ops []string
	vecIdx := map[x86asm.Reg]int{}
	gprIdx := map[x86asm.Reg]int{}
	for _, a := range inst.Args {
		if a == nil {
			break
		}
		switch v := a.(type) {
		case x86asm.Reg:
			switch k := regKind(v); k {
			case "xmm", "ymm":
				var n int
				if k == "xmm" {
					n = int(v - x86asm.X0)
				} else {
					n = int(v - x86asm.Y0)
				}
				_ = n
				i, seen := vecIdx[v]
				if !seen {
					i = len(vecIdx)
					vecIdx[v] = i
				}
				if i >= len(vec) {
					return "", 0, false, false
				}
				ops = append(ops, fmt.Sprintf("%s%d", k, vec[i]))
			case "st":
				ops = append(ops, fmt.Sprintf("st(%d)", int(v-x86asm.F0)))
			case "r64", "r32", "r16", "r8":
				if inst.Op == x86asm.FNSTSW {
					ops = append(ops, "ax")
					continue
				}
				// Alias pattern is tracked across sizes by register number.
				base := v
				i, seen := gprIdx[base]
				if !seen {
					i = len(gprIdx)
					gprIdx[base] = i
				}
				ops = append(ops, gprPool[k][i])
			default:
				return "", 0, false, false
			}
		case x86asm.Mem:
			size, known := memSize[inst.MemBytes]
			switch {
			case known:
			case inst.Op == x86asm.FLD || inst.Op == x86asm.FSTP:
				size = "tbyte"
			default:
				return "", 0, false, false
			}
			ops = append(ops, size+" ptr [r15+0x20]")
		case x86asm.Imm:
			ops = append(ops, "%IMM%")
			imm, hasImm = int64(v), true
		default:
			return "", 0, false, false
		}
	}
	return strings.TrimSpace(mnemonic(inst.Op) + " " + strings.Join(ops, ", ")), imm, hasImm, true
}

// variantSet maps case text (with %IMM%) to observed immediates, in first-seen order.
type variantSet struct {
	imms  map[string]map[int64]bool
	op    map[string]x86asm.Op
	form  map[string]string
	order []string
}

func newVariantSet() *variantSet {
	return &variantSet{imms: map[string]map[int64]bool{}, op: map[string]x86asm.Op{}, form: map[string]string{}}
}

func (v *variantSet) add(text, sig string, op x86asm.Op, imm int64, hasImm bool) {
	set := v.imms[text]
	if set == nil {
		set = map[int64]bool{}
		v.imms[text] = set
		v.op[text] = op
		v.form[text] = sig
		v.order = append(v.order, text)
	}
	if hasImm {
		set[imm&0xff] = true
	}
}

func (v *variantSet) render(group string) string {
	order := append([]string(nil), v.order...)
	sort.SliceStable(order, func(i, j int) bool { return v.form[order[i]] < v.form[order[j]] })
	var cb strings.Builder
	cb.WriteString("# Generated by simd_diff inventory from the local executable; keep ignored.\n@" + group + "\n")
	for _, text := range order {
		if !strings.Contains(text, "%IMM%") {
			cb.WriteString(text + "\n")
			continue
		}
		set := map[int64]bool{}
		for k := range v.imms[text] {
			set[k] = true
		}
		for _, e := range extraImms(v.op[text]) {
			set[e] = true
		}
		imms := make([]int64, 0, len(set))
		for k := range set {
			imms = append(imms, k)
		}
		sort.Slice(imms, func(i, j int) bool { return imms[i] < imms[j] })
		alts := make([]string, len(imms))
		for i, k := range imms {
			alts[i] = fmt.Sprintf("0x%x", k)
		}
		cb.WriteString(strings.Replace(text, "%IMM%", "{"+strings.Join(alts, "|")+"}", 1) + "\n")
	}
	return cb.String()
}

// extraImms widens observed immediates with semantic edges: every shift count
// up to and beyond the element width, and every comparison predicate.
func extraImms(op x86asm.Op) []int64 {
	name := op.String()
	switch {
	case strings.HasPrefix(name, "VPSLL") || strings.HasPrefix(name, "VPSRL") || strings.HasPrefix(name, "VPSRA") ||
		strings.HasPrefix(name, "PSLL") || strings.HasPrefix(name, "PSRL") || strings.HasPrefix(name, "PSRA"):
		return []int64{0, 1, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 255}
	case strings.HasPrefix(name, "VCMP") || strings.HasPrefix(name, "CMP"):
		v := make([]int64, 32)
		for i := range v {
			v[i] = int64(i)
		}
		return v
	case strings.HasPrefix(name, "VROUND") || strings.HasPrefix(name, "ROUND"):
		return []int64{0, 1, 2, 3, 4, 8, 9, 10, 11, 12}
	}
	return nil
}

func inventory(argv []string) error {
	fs := flag.NewFlagSet("inventory", flag.ExitOnError)
	elfPath := fs.String("elf", "", "decrypted executable")
	appDir := fs.String("app-dir", "", "extracted application directory")
	out := fs.String("out", "", "output directory (ignored local path)")
	priority := fs.String("priority", "", "LO-HI function entry range (hex) for a separate priority case list")
	if err := fs.Parse(argv); err != nil {
		return err
	}
	if *elfPath == "" || *out == "" {
		return fmt.Errorf("-elf and -out are required")
	}
	var prioLo, prioHi uint64
	if *priority != "" {
		lo, hi, ok := strings.Cut(*priority, "-")
		a, err1 := strconv.ParseUint(strings.TrimPrefix(lo, "0x"), 16, 64)
		b, err2 := strconv.ParseUint(strings.TrimPrefix(hi, "0x"), 16, 64)
		if !ok || err1 != nil || err2 != nil || b <= a {
			return fmt.Errorf("bad -priority range %q", *priority)
		}
		prioLo, prioHi = a, b
	}
	loaded, err := elfloader.LoadELF(*elfPath)
	if err != nil {
		return err
	}
	// Mirror pkg/cli loadCompanionModules: link every discovered companion module.
	var exports []elfloader.Symbol
	if *appDir != "" {
		refs := elfloader.DiscoverCompanionModules(*elfPath, *appDir, loaded.MemoryImage)
		nextBase := (loaded.MaxVAddr + 0xFFFF) &^ 0xFFFF
		for _, ref := range refs {
			mod, err := elfloader.LoadELF(ref.Path)
			if err != nil {
				fmt.Fprintf(os.Stderr, "skipping module %s: %v\n", ref.Path, err)
				continue
			}
			if elfloader.Overlaps(loaded, mod) {
				if err := mod.ApplyBias(nextBase - mod.MinVAddr); err != nil {
					return err
				}
			}
			if err := elfloader.MergeImages(loaded, mod); err != nil {
				return err
			}
			nextBase = (loaded.MaxVAddr + 0xFFFF) &^ 0xFFFF
			exports = append(exports, mod.ExportedFunctions()...)
			fmt.Fprintf(os.Stderr, "linked %s 0x%x-0x%x\n", filepath.Base(ref.Path), mod.MinVAddr, mod.MaxVAddr)
		}
	}
	if err := elfloader.ResolveModuleRelocations(loaded, exports); err != nil {
		return err
	}
	d, err := disasm.NewDisassembler(loaded)
	if err != nil {
		return err
	}
	d.SkipFlagLiveness = true
	forms := map[string]*formStat{}
	all, prio := newVariantSet(), newVariantSet()
	skipped := map[string]int{}
	type fnStat struct {
		entry, end  uint64
		insts, simd int
		ops         map[string]int
	}
	var fns []fnStat
	totalInsts := 0
	err = d.WalkReachable(disasm.SeedEntryPoints(loaded, false), func(fn *disasm.Function) error {
		st := fnStat{entry: fn.EntryAddr, end: fn.EndAddr, ops: map[string]int{}}
		for _, b := range fn.Blocks {
			for _, in := range b.Insts {
				st.insts++
				sig, vector := signature(in.Inst)
				if !vector {
					continue
				}
				st.simd++
				st.ops[in.Inst.Op.String()]++
				for _, vec := range [][]int{vecLow, vecHigh} {
					text, imm, hasImm, ok := caseText(in.Inst, vec)
					if !ok {
						skipped[sig]++
						continue
					}
					all.add(text, sig, in.Inst.Op, imm, hasImm)
					if fn.EntryAddr >= prioLo && fn.EntryAddr < prioHi {
						prio.add(text, sig, in.Inst.Op, imm, hasImm)
					}
				}
				f := forms[sig]
				if f == nil {
					f = &formStat{funcs: map[uint64]bool{}, first: in.Address}
					forms[sig] = f
				}
				f.count++
				f.funcs[fn.EntryAddr] = true
				if in.Address < f.first {
					f.first = in.Address
				}
			}
		}
		totalInsts += st.insts
		fns = append(fns, st)
		return nil
	})
	if err != nil {
		return err
	}
	if err := os.MkdirAll(*out, 0o755); err != nil {
		return err
	}
	keys := make([]string, 0, len(forms))
	for k := range forms {
		keys = append(keys, k)
	}
	sort.Slice(keys, func(i, j int) bool { return forms[keys[i]].count > forms[keys[j]].count })
	w, err := os.Create(filepath.Join(*out, "forms.tsv"))
	if err != nil {
		return err
	}
	fmt.Fprintf(w, "op\toperands\tcount\tfunctions\tfirst_addr\n")
	for _, k := range keys {
		f := forms[k]
		op, operands, _ := strings.Cut(k, " ")
		fmt.Fprintf(w, "%s\t%s\t%d\t%d\t0x%x\n", op, operands, f.count, len(f.funcs), f.first)
	}
	if err := w.Close(); err != nil {
		return err
	}
	sort.Slice(fns, func(i, j int) bool { return fns[i].entry < fns[j].entry })
	w, err = os.Create(filepath.Join(*out, "functions.tsv"))
	if err != nil {
		return err
	}
	fmt.Fprintf(w, "entry\tend\tinsts\tsimd\tops\n")
	for _, f := range fns {
		if f.simd == 0 {
			continue
		}
		ops := make([]string, 0, len(f.ops))
		for k, v := range f.ops {
			ops = append(ops, fmt.Sprintf("%s:%d", k, v))
		}
		sort.Strings(ops)
		fmt.Fprintf(w, "0x%x\t0x%x\t%d\t%d\t%s\n", f.entry, f.end, f.insts, f.simd, strings.Join(ops, " "))
	}
	if err := w.Close(); err != nil {
		return err
	}
	// Case lists: every observed form, aliasing pattern and immediate.
	if err := os.WriteFile(filepath.Join(*out, "cases-p3d.txt"), []byte(all.render("p3d")), 0o644); err != nil {
		return err
	}
	if prioHi > prioLo {
		if err := os.WriteFile(filepath.Join(*out, "cases-priority.txt"), []byte(prio.render("priority")), 0o644); err != nil {
			return err
		}
	}
	for k, v := range skipped {
		fmt.Fprintf(os.Stderr, "not modeled by the harness: %s (%d)\n", k, v)
	}
	fmt.Printf("functions=%d instructions=%d vector/fp forms=%d case variants=%d priority variants=%d\n", len(fns), totalInsts, len(keys), len(all.order), len(prio.order))
	return nil
}

// ---------------------------------------------------------------------------
// Case list handling
//
// cases.txt: one instruction form per line in Intel syntax. Blank lines and
// '#' comments are ignored. "{a|b|c}" expands to one case per alternative
// (several groups form a cross product), used for immediates. An optional
// "@group" first token tags the case.

type caseDef struct {
	Group string
	Text  string
}

func expand(text string) []string {
	open := strings.IndexByte(text, '{')
	if open < 0 {
		return []string{text}
	}
	end := strings.IndexByte(text[open:], '}')
	if end < 0 {
		return []string{text}
	}
	end += open
	var out []string
	for _, alt := range strings.Split(text[open+1:end], "|") {
		out = append(out, expand(text[:open]+alt+text[end+1:])...)
	}
	return out
}

func readCases(path string) ([]caseDef, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	var cases []caseDef
	group := "misc"
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if i := strings.Index(line, "#"); i >= 0 {
			line = strings.TrimSpace(line[:i])
		}
		if line == "" {
			continue
		}
		if strings.HasPrefix(line, "@") {
			group = strings.TrimPrefix(line, "@")
			continue
		}
		for _, t := range expand(line) {
			cases = append(cases, caseDef{Group: group, Text: t})
		}
	}
	return cases, sc.Err()
}

func asmCases(argv []string) error {
	fs := flag.NewFlagSet("asm", flag.ExitOnError)
	casesPath := fs.String("cases", "", "case list")
	out := fs.String("out", "", "output directory")
	if err := fs.Parse(argv); err != nil {
		return err
	}
	cases, err := readCases(*casesPath)
	if err != nil {
		return err
	}
	var b strings.Builder
	b.WriteString("// Generated by simd_diff asm; development-only oracle cases.\n")
	b.WriteString(".intel_syntax noprefix\n.text\n")
	for i, c := range cases {
		fmt.Fprintf(&b, ".globl _simd_case_%d\n.p2align 4\n_simd_case_%d:\n    %s\n    jmp _simd_case_exit\n", i, i, c.Text)
	}
	if err := os.MkdirAll(*out, 0o755); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(*out, "cases.S"), []byte(b.String()), 0o644)
}

// ---------------------------------------------------------------------------
// Emission of lifted ARM64 code

// caseFlags mirrors the CASE_* input-shaping flags in runner.c.
func caseFlags(text string) int {
	m := strings.ToLower(strings.Fields(text)[0])
	flags := 0
	if strings.HasPrefix(m, "f") {
		flags |= 1
	}
	if m == "ldmxcsr" || m == "vldmxcsr" {
		flags |= 2
	}
	if m == "fldcw" {
		flags |= 4
	}
	if strings.Contains(text, "st(6)") {
		flags |= 8
	}
	return flags
}

func flagsTable(cases []caseDef) string {
	var b strings.Builder
	b.WriteString("static const unsigned char case_flags[] = {")
	for i, c := range cases {
		if i%32 == 0 {
			b.WriteString("\n   ")
		}
		fmt.Fprintf(&b, " %d,", caseFlags(c.Text))
	}
	b.WriteString("\n};\n")
	return b.String()
}

func emit(argv []string) error {
	fs := flag.NewFlagSet("emit", flag.ExitOnError)
	casesPath := fs.String("cases", "", "case list")
	object := fs.String("object", "", "assembled x86_64 Mach-O object of cases.S")
	out := fs.String("out", "", "output directory")
	if err := fs.Parse(argv); err != nil {
		return err
	}
	cases, err := readCases(*casesPath)
	if err != nil {
		return err
	}
	mf, err := macho.Open(*object)
	if err != nil {
		return err
	}
	defer mf.Close()
	text := mf.Section("__text")
	if text == nil {
		return fmt.Errorf("no __text section")
	}
	code, err := text.Data()
	if err != nil {
		return err
	}
	offsets := map[int]uint64{}
	for _, s := range mf.Symtab.Syms {
		if n, ok := strings.CutPrefix(s.Name, "_simd_case_"); ok {
			if i, err := strconv.Atoi(n); err == nil {
				offsets[i] = s.Value - text.Addr
			}
		}
	}
	l := lifter.NewLifter(nil)
	var inc, manifest strings.Builder
	inc.WriteString("// Generated by simd_diff emit from the real lifter; development-only.\n")
	manifest.WriteString("index\tgroup\tasm\tdecoded\tstatus\n")
	status := make([]string, len(cases))
	for i, c := range cases {
		off, ok := offsets[i]
		if !ok || off >= uint64(len(code)) {
			return fmt.Errorf("case %d (%s) missing from object", i, c.Text)
		}
		in, err := x86asm.Decode(code[off:], 64)
		decoded := ""
		if err != nil {
			status[i] = "decode-error: " + err.Error()
		} else {
			decoded = x86asm.IntelSyntax(in, 0, nil)
			// The case stub must be exactly one instruction followed by the jmp.
			if next := code[off+uint64(in.Len):]; len(next) == 0 || (next[0] != 0xE9 && next[0] != 0xEB) {
				status[i] = "decode-length-mismatch"
			}
		}
		if status[i] == "" {
			inst := disasm.Instruction{Address: 0x10000 + off, Inst: in}
			lines, lerr := l.LiftInstruction(inst, inst.Address+uint64(in.Len), nil)
			if lerr != nil {
				status[i] = "lift-error: " + strings.ReplaceAll(lerr.Error(), "\t", " ")
			} else {
				status[i] = "ok"
				fmt.Fprintf(&inc, "static void lifted_%d(GuestContext *ctx) {\n%s\n}\n", i, strings.Join(lines, "\n"))
			}
		}
		fmt.Fprintf(&manifest, "%d\t%s\t%s\t%s\t%s\n", i, c.Group, c.Text, decoded, status[i])
	}
	inc.WriteString("static void (*const lifted_cases[])(GuestContext *) = {\n")
	for i := range cases {
		if status[i] == "ok" {
			fmt.Fprintf(&inc, "    lifted_%d,\n", i)
		} else {
			inc.WriteString("    0,\n")
		}
	}
	inc.WriteString("};\n")
	inc.WriteString("static const char *const case_names[] = {\n")
	for _, c := range cases {
		fmt.Fprintf(&inc, "    %s,\n", strconv.Quote(c.Group+": "+c.Text))
	}
	inc.WriteString("};\n")
	inc.WriteString(flagsTable(cases))
	fmt.Fprintf(&inc, "#define CASE_COUNT %d\n", len(cases))
	if err := os.WriteFile(filepath.Join(*out, "lifted_cases.inc"), []byte(inc.String()), 0o644); err != nil {
		return err
	}
	// The x86 side needs the same names table and count.
	var names strings.Builder
	names.WriteString("// Generated by simd_diff emit.\n")
	for i := range cases {
		fmt.Fprintf(&names, "extern void simd_case_%d(void);\n", i)
	}
	names.WriteString("static void (*const x86_cases[])(void) = {\n")
	for i := range cases {
		fmt.Fprintf(&names, "    simd_case_%d,\n", i)
	}
	names.WriteString("};\n")
	names.WriteString("static const char *const case_names[] = {\n")
	for _, c := range cases {
		fmt.Fprintf(&names, "    %s,\n", strconv.Quote(c.Group+": "+c.Text))
	}
	names.WriteString("};\n")
	names.WriteString(flagsTable(cases))
	fmt.Fprintf(&names, "#define CASE_COUNT %d\n", len(cases))
	if err := os.WriteFile(filepath.Join(*out, "x86_cases.inc"), []byte(names.String()), 0o644); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(*out, "manifest.tsv"), []byte(manifest.String()), 0o644)
}
