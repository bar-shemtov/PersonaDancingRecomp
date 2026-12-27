// SPDX-License-Identifier: GPL-2.0-only

package ps4

import (
	"bytes"
	"encoding/binary"
	"testing"
)

// smallELF is a program without code, as a dump tool writes it: with or without the place of its section table.
func smallELF(sections bool) []byte {
	data := make([]byte, 64+56+16)
	copy(data, "\x7fELF\x02\x01\x01\x09")
	le := binary.LittleEndian
	le.PutUint16(data[16:], 0xfe10)
	le.PutUint16(data[18:], 62)
	le.PutUint32(data[20:], 1)
	le.PutUint64(data[32:], 64) // the program headers
	le.PutUint16(data[52:], 64)
	le.PutUint16(data[54:], 56)
	le.PutUint16(data[56:], 1)
	data[120] = 0xc3
	le.PutUint32(data[64:], 1) // PT_LOAD
	le.PutUint32(data[68:], 5)
	le.PutUint64(data[72:], 120)
	le.PutUint64(data[96:], 16)
	le.PutUint64(data[104:], 16)
	le.PutUint64(data[112:], 1)
	if sections {
		le.PutUint64(data[40:], uint64(len(data)))
		le.PutUint16(data[58:], 64)
		le.PutUint16(data[62:], 0)
	}
	return data
}

func TestExecutableImageIsTheSameFromEveryDumpTool(t *testing.T) {
	plain, err := ExecutableImage(smallELF(false))
	if err != nil {
		t.Fatal(err)
	}
	input := smallELF(true)
	before := bytes.Clone(input)
	named, err := ExecutableImage(input)
	if err != nil {
		t.Fatal(err)
	}
	if named.SHA256() != plain.SHA256() {
		t.Error("a header that names a section table changes the image")
	}
	if !bytes.Equal(input, before) {
		t.Error("the input was changed")
	}
	other := smallELF(true)
	other[121] = 1
	if changed, err := ExecutableImage(other); err != nil || changed.SHA256() == plain.SHA256() {
		t.Error("a change of the loaded data is not seen", err)
	}
}
