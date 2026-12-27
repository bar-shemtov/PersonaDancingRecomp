// SPDX-License-Identifier: GPL-2.0-only

// Package ps4 reads the PS4 formats the app needs before translation: param.sfo and plaintext
// ELF/SELF executables. It is a Go port of tools/ps4_intake.py (parse_sfo, elf_headers,
// plaintext_image) with the same checks and the same reconstruction; it does not decrypt anything.
// tests/runtime/recomp_builder_test.py compares both implementations.
package ps4

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"math/bits"
	"unicode/utf8"
)

// MaxELF is the input and reconstructed-image budget (ps4_intake.MAX_ELF).
const MaxELF = 512 * 1024 * 1024

// FormatError is an unsupported or malformed input.
type FormatError struct{ Msg string }

func (e *FormatError) Error() string { return e.Msg }

func fail(format string, args ...any) error { return &FormatError{fmt.Sprintf(format, args...)} }

func checkedRange(offset, size, limit uint64, label string) error {
	if offset > limit || size > limit-offset {
		return fail("%s: range %#x+%#x exceeds %#x", label, offset, size, limit)
	}
	return nil
}

func span(data []byte, offset, size uint64, label string) ([]byte, error) {
	if err := checkedRange(offset, size, uint64(len(data)), label); err != nil {
		return nil, err
	}
	return data[offset : offset+size], nil
}

// SFOValue is a text, integer or binary param.sfo value.
type SFOValue struct {
	Text   string
	Int    uint32
	Kind   uint16
	Binary []byte
}

// ParseSFO parses a param.sfo file like ps4_intake.parse_sfo.
func ParseSFO(data []byte) (map[string]SFOValue, error) {
	header, err := span(data, 0, 20, "SFO header")
	if err != nil {
		return nil, err
	}
	version := binary.LittleEndian.Uint32(header[4:])
	keys := uint64(binary.LittleEndian.Uint32(header[8:]))
	values := uint64(binary.LittleEndian.Uint32(header[12:]))
	count := uint64(binary.LittleEndian.Uint32(header[16:]))
	if !bytes.Equal(header[:4], []byte("\x00PSF")) || version != 0x101 || count > 4096 {
		return nil, fail("Unsupported SFO header/version/count")
	}
	tableEnd := 20 + count*16
	if !(tableEnd <= keys && keys <= values && values <= uint64(len(data))) {
		return nil, fail("SFO tables overlap or exceed file")
	}
	result := map[string]SFOValue{}
	for index := uint64(0); index < count; index++ {
		entry, err := span(data, 20+index*16, 16, "SFO entry")
		if err != nil {
			return nil, err
		}
		key := uint64(binary.LittleEndian.Uint16(entry[0:]))
		kind := binary.LittleEndian.Uint16(entry[2:])
		length := uint64(binary.LittleEndian.Uint32(entry[4:]))
		capacity := uint64(binary.LittleEndian.Uint32(entry[8:]))
		offset := uint64(binary.LittleEndian.Uint32(entry[12:]))
		if err := checkedRange(keys+key, 1, values, "SFO key"); err != nil {
			return nil, err
		}
		end := bytes.IndexByte(data[keys+key:values], 0)
		if end < 0 {
			return nil, fail("SFO key: unterminated string")
		}
		nameBytes := data[keys+key : keys+key+uint64(end)]
		if !utf8.Valid(nameBytes) {
			return nil, fail("SFO key: invalid UTF-8")
		}
		name := string(nameBytes)
		if _, dup := result[name]; dup || length > capacity {
			return nil, fail("Duplicate SFO key or value exceeds capacity")
		}
		if err := checkedRange(values+offset, capacity, uint64(len(data)), "SFO value capacity"); err != nil {
			return nil, err
		}
		value, err := span(data, values+offset, length, "SFO value")
		if err != nil {
			return nil, err
		}
		switch {
		case kind == 0x404 && length == 4:
			result[name] = SFOValue{Kind: kind, Int: binary.LittleEndian.Uint32(value)}
		case kind == 0x204:
			if len(value) == 0 || value[len(value)-1] != 0 {
				return nil, fail("SFO text %s: missing terminator", name)
			}
			text := bytes.TrimRight(value, "\x00")
			if !utf8.Valid(text) {
				return nil, fail("SFO text %s: invalid UTF-8", name)
			}
			result[name] = SFOValue{Kind: kind, Text: string(text)}
		case kind == 0x004:
			result[name] = SFOValue{Kind: kind, Binary: append([]byte(nil), value...)}
		default:
			return nil, fail("Unsupported SFO type/size for %s: %#x/%d", name, kind, length)
		}
	}
	return result, nil
}

// Program is one ELF program header.
type Program struct {
	Index                                      int
	Type, Flags                                uint32
	Offset, Vaddr, Paddr, Filesz, Memsz, Align uint64
}

type elfHeader struct {
	entry, phoff uint64
	sectionCount uint16
}

func elfHeaders(data []byte, base uint64) (elfHeader, []Program, error) {
	raw, err := span(data, base, 64, "ELF header")
	if err != nil {
		return elfHeader{}, nil, err
	}
	le := binary.LittleEndian
	machine, version := le.Uint16(raw[18:]), le.Uint32(raw[20:])
	entry, phoff := le.Uint64(raw[24:]), le.Uint64(raw[32:])
	ehsize, phsize, count := le.Uint16(raw[52:]), le.Uint16(raw[54:]), le.Uint16(raw[56:])
	shcount := le.Uint16(raw[60:])
	if !bytes.Equal(raw[:7], []byte("\x7fELF\x02\x01\x01")) || machine != 62 || version != 1 {
		return elfHeader{}, nil, fail("Expected little-endian ELF64 AMD64")
	}
	if ehsize != 64 || phsize != 56 || count == 0 || count > 1024 || phoff < 64 {
		return elfHeader{}, nil, fail("Unsupported ELF header/program-table layout")
	}
	if phoff > uint64(len(data)) {
		return elfHeader{}, nil, fail("ELF program headers: range %#x+%#x exceeds %#x", base+phoff, uint64(count)*56, len(data))
	}
	if err := checkedRange(base+phoff, uint64(count)*56, uint64(len(data)), "ELF program headers"); err != nil {
		return elfHeader{}, nil, err
	}
	programs := make([]Program, 0, count)
	for index := 0; index < int(count); index++ {
		p := data[base+phoff+uint64(index)*56:]
		program := Program{Index: index, Type: le.Uint32(p[0:]), Flags: le.Uint32(p[4:]),
			Offset: le.Uint64(p[8:]), Vaddr: le.Uint64(p[16:]), Paddr: le.Uint64(p[24:]),
			Filesz: le.Uint64(p[32:]), Memsz: le.Uint64(p[40:]), Align: le.Uint64(p[48:])}
		if sum, carry := bits.Add64(program.Offset, program.Filesz, 0); carry != 0 || sum > MaxELF {
			return elfHeader{}, nil, fail("ELF file image exceeds 512 MiB budget")
		}
		if _, carry := bits.Add64(program.Vaddr, program.Memsz, 0); carry != 0 {
			// Python checks vaddr + memsz > 1 << 64, which only a carry can exceed.
			return elfHeader{}, nil, fail("ELF virtual address range overflows AMD64")
		}
		if (program.Type == 1 || program.Type == 7 || program.Type == 0x61000010) && program.Filesz > program.Memsz {
			return elfHeader{}, nil, fail("ELF initialized data exceeds memory segment")
		}
		if program.Align != 0 && program.Align&(program.Align-1) != 0 {
			return elfHeader{}, nil, fail("ELF alignment is not a power of two")
		}
		programs = append(programs, program)
	}
	return elfHeader{entry: entry, phoff: phoff, sectionCount: shcount}, programs, nil
}

// SELF segment flags (ps4_intake.plaintext_image).
const (
	selfEncrypted  = 0x2
	selfCompressed = 0x8
	selfBlocked    = 0x800
)

// Image is a validated plaintext executable.
type Image struct {
	ELF       []byte
	Container string // "ELF" or "SELF"
	Programs  []Program
	Entry     uint64
}

// ExecutableImage is PlaintextImage without what differs between dump tools: whether the header names the section
// table, which no loaded code or data depends on. Profiles name the SHA-256 of this image, and
// tools/full_boot_build.py prepares the same one.
func ExecutableImage(data []byte) (*Image, error) {
	image, err := PlaintextImage(data)
	if err != nil {
		return nil, err
	}
	image.ELF = bytes.Clone(image.ELF)
	clear(image.ELF[40:48]) // e_shoff
	clear(image.ELF[58:64]) // e_shentsize, e_shnum, e_shstrndx
	return image, nil
}

// SHA256 is the hex digest of the reconstructed ELF.
func (i *Image) SHA256() string {
	sum := sha256.Sum256(i.ELF)
	return hex.EncodeToString(sum[:])
}

type interval struct{ a, b uint64 }

// PlaintextImage validates an ELF or a SELF with plaintext segments and returns the ELF image,
// byte for byte what ps4_intake.plaintext_image returns.
func PlaintextImage(data []byte) (*Image, error) {
	if len(data) > MaxELF {
		return nil, fail("Executable exceeds 512 MiB budget")
	}
	var header elfHeader
	var programs []Program
	var image []byte
	var err error
	container := ""
	switch {
	case len(data) >= 4 && bytes.Equal(data[:4], []byte("\x7fELF")):
		header, programs, err = elfHeaders(data, 0)
		if err != nil {
			return nil, err
		}
		image = data
		container = "ELF"
	case len(data) >= 4 && bytes.Equal(data[:4], []byte("O\x15=\x1d")):
		if _, err := span(data, 0, 32, "SELF header"); err != nil {
			return nil, err
		}
		if data[6] != 1 {
			return nil, fail("Unsupported SELF byte order")
		}
		declared := binary.LittleEndian.Uint64(data[16:])
		count := uint64(binary.LittleEndian.Uint16(data[24:]))
		if !(32 <= declared && declared <= uint64(len(data))) || count > 4096 {
			return nil, fail("SELF declared size exceeds input or segment budget exceeded")
		}
		trailer := data[declared:]
		data = data[:declared]
		base := 32 + count*32
		header, programs, err = elfHeaders(data, base)
		if err != nil {
			return nil, err
		}
		headerEnd := header.phoff + uint64(len(programs))*56
		end := headerEnd
		for _, p := range programs {
			end = max(end, p.Offset+p.Filesz)
		}
		if end > MaxELF {
			return nil, fail("Reconstructed ELF exceeds image budget")
		}
		out := make([]byte, end)
		headers, err := span(data, base, headerEnd, "Embedded ELF headers")
		if err != nil {
			return nil, err
		}
		copy(out, headers)
		covered := []interval{{0, headerEnd}}
		mapped := map[uint64]bool{}
		for index := uint64(0); index < count; index++ {
			entry, err := span(data, 32+index*32, 32, "SELF segment")
			if err != nil {
				return nil, err
			}
			flags := binary.LittleEndian.Uint64(entry[0:])
			offset := binary.LittleEndian.Uint64(entry[8:])
			size := binary.LittleEndian.Uint64(entry[16:])
			memorySize := binary.LittleEndian.Uint64(entry[24:])
			if err := checkedRange(offset, size, uint64(len(data)), "SELF segment payload"); err != nil {
				return nil, err
			}
			target := (flags >> 20) & 0xfff
			if flags&selfBlocked == 0 {
				continue
			}
			if flags&selfEncrypted != 0 {
				return nil, fail("SELF segment %d is encrypted; plaintext required", index)
			}
			if flags&selfCompressed != 0 {
				return nil, fail("SELF segment %d is compressed; layout unsupported", index)
			}
			if target >= uint64(len(programs)) || mapped[target] {
				return nil, fail("Invalid or duplicate SELF program mapping")
			}
			p := programs[target]
			if size != memorySize || size != p.Filesz {
				return nil, fail("Unsupported SELF blocked segment sizes")
			}
			if err := checkedRange(p.Offset, size, uint64(len(out)), "SELF destination"); err != nil {
				return nil, err
			}
			for _, c := range covered {
				if size != 0 && c.a < p.Offset+size && p.Offset < c.b {
					return nil, fail("Overlapping SELF destination segments")
				}
			}
			copy(out[p.Offset:p.Offset+size], data[offset:offset+size])
			covered = append(covered, interval{p.Offset, p.Offset + size})
			mapped[target] = true
		}
		trailerMapped := false
		for _, p := range programs {
			if p.Filesz == 0 {
				continue
			}
			inside := false
			for _, c := range covered {
				if c.a <= p.Offset && p.Offset+p.Filesz <= c.b {
					inside = true
					break
				}
			}
			if inside {
				continue
			}
			if p.Type == 0x6fffff01 && p.Memsz == 0 && p.Vaddr == 0 && p.Flags == 0 &&
				uint64(len(trailer)) == p.Filesz && !trailerMapped {
				for _, c := range covered {
					if c.a < p.Offset+p.Filesz && p.Offset < c.b {
						return nil, fail("SELF library-version metadata overlaps mapped payload")
					}
				}
				copy(out[p.Offset:p.Offset+p.Filesz], trailer)
				covered = append(covered, interval{p.Offset, p.Offset + p.Filesz})
				trailerMapped = true
			} else {
				return nil, fail("SELF program %d is not backed by plaintext", p.Index)
			}
		}
		if header.sectionCount != 0 {
			return nil, fail("SELF section reconstruction unsupported; program-only input required")
		}
		image = out
		container = "SELF"
	default:
		return nil, fail("Unsupported executable magic; expected ELF or PS4 SELF")
	}
	executable := 0
	for _, p := range programs {
		if err := checkedRange(p.Offset, p.Filesz, uint64(len(image)), "ELF file segment"); err != nil {
			return nil, err
		}
		if p.Type == 1 && p.Flags&1 != 0 && p.Filesz != 0 {
			if len(bytes.Trim(image[p.Offset:p.Offset+p.Filesz], "\x00")) == 0 {
				return nil, fail("Executable segment contains only zero bytes")
			}
			executable++
		}
	}
	if executable == 0 {
		return nil, fail("No nonempty executable PT_LOAD segment")
	}
	if header.entry != 0 {
		backed := false
		for _, p := range programs {
			if p.Type == 1 && p.Flags&1 != 0 && p.Filesz != 0 && p.Vaddr <= header.entry && header.entry < p.Vaddr+p.Filesz {
				backed = true
			}
		}
		if !backed {
			return nil, fail("ELF entry point is not backed by executable file bytes")
		}
	}
	return &Image{ELF: image, Container: container, Programs: programs, Entry: header.entry}, nil
}
