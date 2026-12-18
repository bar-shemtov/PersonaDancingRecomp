// SPDX-License-Identifier: GPL-2.0-only

package ninja

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

const sample = `cflags = -O2 -I.

rule cc
  command = cp $in $out && echo $cflags >> $out
  description = CC $in

rule link
  command = cat $in > $out
  description = LINK $out

build a.o: cc a.c
build sub/b.o: cc b.c
  cflags = -O1
build app: link a.o sub/b.o | extra.a
default app
`

func TestParseAndRun(t *testing.T) {
	dir := t.TempDir()
	for _, name := range []string{"a.c", "b.c", "extra.a"} {
		if err := os.WriteFile(filepath.Join(dir, name), []byte(name+"\n"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	f, err := Parse(sample)
	if err != nil {
		t.Fatal(err)
	}
	if len(f.Edges) != 3 || f.Edges[2].Implicit[0] != "extra.a" || f.Edges[1].Vars["cflags"] != "-O1" {
		t.Fatalf("unexpected parse: %+v", f.Edges)
	}
	log, _ := os.Create(filepath.Join(dir, "log"))
	defer log.Close()
	var seen []string
	if err := f.Run(context.Background(), dir, 2, log, func(done, total int, e *Edge) { seen = append(seen, e.Outputs[0]) }); err != nil {
		t.Fatal(err)
	}
	if seen[len(seen)-1] != "app" || len(seen) != 3 {
		t.Fatalf("link must run last after both objects: %v", seen)
	}
	out, _ := os.ReadFile(filepath.Join(dir, "app"))
	if string(out) != "a.c\n-O2 -I.\nb.c\n-O1\n" {
		t.Fatalf("unexpected output %q", out)
	}
}

func TestRunStopsOnFailure(t *testing.T) {
	dir := t.TempDir()
	f, err := Parse(strings.Replace(sample, "build a.o: cc a.c", "build a.o: cc missing.c", 1))
	if err != nil {
		t.Fatal(err)
	}
	log, _ := os.Create(filepath.Join(dir, "log"))
	defer log.Close()
	_ = os.WriteFile(filepath.Join(dir, "b.c"), []byte("b"), 0o644)
	if err := f.Run(context.Background(), dir, 1, log, nil); err == nil || !strings.Contains(err.Error(), "a.o failed") {
		t.Fatalf("expected a.o failure, got %v", err)
	}
	if _, err := os.Stat(filepath.Join(dir, "app")); err == nil {
		t.Fatal("link ran after a failed object")
	}
}

func TestParseRejectsUnsupported(t *testing.T) {
	for _, text := range []string{"include other.ninja\n", "build x: nosuchrule y\n", "rule r\n  command = x\nbuild a: r b || c\n"} {
		if _, err := Parse(text); err == nil {
			t.Fatalf("accepted %q", text)
		}
	}
}

func TestRunCancel(t *testing.T) {
	dir := t.TempDir()
	f, err := Parse("rule s\n  command = sleep 30\nbuild x: s\n")
	if err != nil {
		t.Fatal(err)
	}
	log, _ := os.Create(filepath.Join(dir, "log"))
	defer log.Close()
	ctx, cancel := context.WithCancel(context.Background())
	go cancel()
	if err := f.Run(ctx, dir, 1, log, nil); err == nil {
		t.Fatal("cancelled run reported success")
	}
}
