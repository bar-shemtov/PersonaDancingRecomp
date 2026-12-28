// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"crypto/sha256"
	"crypto/subtle"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

var (
	errUnknown  = errors.New("unknown code")
	errConflict = errors.New("another version is newer")
	errNoSave   = errors.New("no save")
	errFull     = errors.New("no new codes are accepted")
)

// A store is a folder: one folder for each link code, named by the id made from it, with the file "secret" (the hash of the
// code's secret) and a folder for each game with its saves, "00000012-1767225600.save": version and time.
type store struct {
	root  string
	codes int // how many codes there may be, 0 = no new ones
	keep  int // how many versions of a save
	mu    sync.RWMutex
}

type version struct {
	Number int64 `json:"version"`
	Time   int64 `json:"time"` // seconds since 1970, by the server's clock
	Size   int64 `json:"size"`
	path   string
}

func newStore(root string, codes, keep int) (*store, error) {
	if keep < 1 {
		return nil, errors.New("at least one version has to be kept")
	}
	if err := os.MkdirAll(root, 0o700); err != nil {
		return nil, err
	}
	probe, err := os.CreateTemp(root, ".probe-*") // a wrong owner of the folder is told now and not with the first save
	if err != nil {
		return nil, err
	}
	probe.Close()
	return &store{root: root, codes: codes, keep: keep}, os.Remove(probe.Name())
}

func hashOf(secret string) string { return fmt.Sprintf("%x", sha256.Sum256([]byte(secret))) }

func (s *store) allowed(id, secret string) error {
	want, err := os.ReadFile(filepath.Join(s.root, id, "secret"))
	if errors.Is(err, fs.ErrNotExist) {
		return errUnknown
	}
	if err != nil {
		return err
	}
	if subtle.ConstantTimeCompare([]byte(hashOf(secret)), want) != 1 {
		return errUnknown
	}
	return nil
}

// link makes a new code known. Doing it again with the same secret changes nothing.
func (s *store) link(id, secret string) (created bool, err error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, err := os.Stat(filepath.Join(s.root, id, "secret")); err == nil {
		return false, s.allowed(id, secret)
	}
	folders, err := os.ReadDir(s.root)
	if err != nil {
		return false, err
	}
	known := 0
	for _, folder := range folders {
		if folder.IsDir() {
			known++
		}
	}
	if known >= s.codes {
		return false, errFull
	}
	if err := os.MkdirAll(filepath.Join(s.root, id), 0o700); err != nil {
		return false, err
	}
	return true, writeFile(filepath.Join(s.root, id, "secret"), []byte(hashOf(secret)))
}

// versions of a save, the newest first.
func (s *store) versions(id, game string) ([]version, error) {
	files, err := os.ReadDir(filepath.Join(s.root, id, game))
	if errors.Is(err, fs.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	var found []version
	for _, file := range files {
		number, when, ok := strings.Cut(strings.TrimSuffix(file.Name(), ".save"), "-")
		n, err1 := strconv.ParseInt(number, 10, 64)
		t, err2 := strconv.ParseInt(when, 10, 64)
		if !ok || err1 != nil || err2 != nil || !strings.HasSuffix(file.Name(), ".save") {
			continue
		}
		info, err := file.Info()
		if err != nil {
			return nil, err
		}
		found = append(found, version{n, t, info.Size(), filepath.Join(s.root, id, game, file.Name())})
	}
	sort.Slice(found, func(a, b int) bool { return found[a].Number > found[b].Number })
	return found, nil
}

func (s *store) list(id, secret, game string) ([]version, error) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	if err := s.allowed(id, secret); err != nil {
		return nil, err
	}
	return s.versions(id, game)
}

// get reads a version, or the newest for number 0.
func (s *store) get(id, secret, game string, number int64) (version, []byte, error) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	if err := s.allowed(id, secret); err != nil {
		return version{}, nil, err
	}
	all, err := s.versions(id, game)
	if err != nil {
		return version{}, nil, err
	}
	for _, v := range all {
		if number == 0 || v.Number == number {
			data, err := os.ReadFile(v.path)
			return v, data, err
		}
	}
	return version{}, nil, errNoSave
}

// put stores data as the version after `after`, which has to be the newest there is; 0 = there is none.
func (s *store) put(id, secret, game string, after int64, data []byte, now time.Time) (version, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if err := s.allowed(id, secret); err != nil {
		return version{}, err
	}
	all, err := s.versions(id, game)
	if err != nil {
		return version{}, err
	}
	var newest int64
	if len(all) > 0 {
		newest = all[0].Number
	}
	if newest != after {
		return version{Number: newest}, errConflict
	}
	folder := filepath.Join(s.root, id, game)
	if err := os.MkdirAll(folder, 0o700); err != nil {
		return version{}, err
	}
	next := version{Number: newest + 1, Time: now.Unix(), Size: int64(len(data))}
	next.path = filepath.Join(folder, fmt.Sprintf("%08d-%d.save", next.Number, next.Time))
	if err := writeFile(next.path, data); err != nil {
		return version{}, err
	}
	for i := s.keep - 1; i < len(all); i++ {
		os.Remove(all[i].path) // a file that stays is only room
	}
	return next, nil
}

// remove deletes a code with all its saves.
func (s *store) remove(id, secret string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if err := s.allowed(id, secret); err != nil {
		return err
	}
	return os.RemoveAll(filepath.Join(s.root, id))
}

// writeFile leaves the whole file or none, also when the power goes.
func writeFile(path string, data []byte) error {
	file, err := os.CreateTemp(filepath.Dir(path), ".new-*")
	if err != nil {
		return err
	}
	_, err = file.Write(data)
	err = errors.Join(err, file.Sync(), file.Close())
	if err == nil {
		err = os.Rename(file.Name(), path)
	}
	if err != nil {
		os.Remove(file.Name())
		return err
	}
	if folder, err := os.Open(filepath.Dir(path)); err == nil {
		folder.Sync()
		folder.Close()
	}
	return nil
}
