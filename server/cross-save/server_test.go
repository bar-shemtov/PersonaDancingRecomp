// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"bytes"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"
)

const (
	one   = "00112233445566778899aabbccddeeff.0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
	other = "ffeeddccbbaa99887766554433221100.fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"
	game  = "/v1/saves/CUSA12636"
)

type fixture struct {
	t    *testing.T
	web  *httptest.Server
	root string
}

func start(t *testing.T, codes, keep int) fixture {
	t.Helper()
	root := t.TempDir()
	saves, err := newStore(root, codes, keep)
	if err != nil {
		t.Fatal(err)
	}
	s := newServer(saves, 1000)
	s.now = func() time.Time { return time.Unix(1767225600, 0) }
	web := httptest.NewServer(s.handler())
	t.Cleanup(web.Close)
	return fixture{t, web, root}
}

func (f fixture) ask(method, path, token, body string, after int) (*http.Response, string) {
	f.t.Helper()
	request, err := http.NewRequest(method, f.web.URL+path, strings.NewReader(body))
	if err != nil {
		f.t.Fatal(err)
	}
	if token != "" {
		request.Header.Set("Authorization", "Bearer "+token)
	}
	if after >= 0 {
		request.Header.Set("X-After-Version", strconv.Itoa(after))
	}
	reply, err := http.DefaultClient.Do(request)
	if err != nil {
		f.t.Fatal(err)
	}
	defer reply.Body.Close()
	data, err := io.ReadAll(reply.Body)
	if err != nil {
		f.t.Fatal(err)
	}
	return reply, string(data)
}

func (f fixture) want(status int, method, path, token, body string, after int) (*http.Response, string) {
	f.t.Helper()
	reply, text := f.ask(method, path, token, body, after)
	if reply.StatusCode != status {
		f.t.Fatalf("%s %s: %d %s, want %d", method, path, reply.StatusCode, text, status)
	}
	return reply, text
}

func TestSaveAndLoad(t *testing.T) {
	f := start(t, 5, 10)
	if _, text := f.want(200, "GET", "/v1/health", "", "", -1); !strings.Contains(text, serviceName) {
		t.Fatal(text)
	}
	f.want(401, "GET", "/v1/link", one, "", -1)
	f.want(401, "PUT", game, one, "stranger", 0)
	f.want(201, "PUT", "/v1/link", one, "", -1)
	f.want(204, "PUT", "/v1/link", one, "", -1)
	f.want(204, "GET", "/v1/link", one, "", -1)
	f.want(404, "GET", game, one, "", -1)
	f.want(201, "PUT", game, one, "first", 0)
	reply, text := f.want(200, "GET", game, one, "", -1)
	if text != "first" || reply.Header.Get("X-Version") != "1" || reply.Header.Get("X-Time") != "1767225600" || reply.Header.Get("Cache-Control") != "no-store" {
		t.Fatal(text, reply.Header)
	}
	// Each game has its own.
	f.want(404, "GET", "/v1/saves/CUSA12380", one, "", -1)
}

func TestNothingIsReplacedUnseen(t *testing.T) {
	f := start(t, 5, 10)
	f.want(201, "PUT", "/v1/link", one, "", -1)
	f.want(400, "PUT", game, one, "which?", -1)
	f.want(201, "PUT", game, one, "phone", 0)
	reply, _ := f.want(409, "PUT", game, one, "computer", 0)
	if reply.Header.Get("X-Version") != "1" {
		t.Fatal(reply.Header)
	}
	f.want(409, "PUT", game, one, "computer", 2)
	f.want(201, "PUT", game, one, "computer", 1)
	// Of many at the same time one wins.
	var group sync.WaitGroup
	var lock sync.Mutex
	won := 0
	for range 20 {
		group.Go(func() {
			reply, _ := f.ask("PUT", game, one, "race", 2)
			lock.Lock()
			defer lock.Unlock()
			if reply.StatusCode == 201 {
				won++
			}
		})
	}
	group.Wait()
	if won != 1 {
		t.Fatal(won)
	}
}

func TestOldVersions(t *testing.T) {
	f := start(t, 5, 3)
	f.want(201, "PUT", "/v1/link", one, "", -1)
	for i := range 5 {
		f.want(201, "PUT", game, one, "save "+strconv.Itoa(i+1), i)
	}
	_, text := f.want(200, "GET", game+"/versions", one, "", -1)
	if strings.Count(text, `"version"`) != 3 || !strings.HasPrefix(text, `[{"version":5,`) {
		t.Fatal(text)
	}
	if _, text := f.want(200, "GET", game+"?version=3", one, "", -1); text != "save 3" {
		t.Fatal(text)
	}
	f.want(404, "GET", game+"?version=2", one, "", -1)
	f.want(404, "GET", game+"?version=x", one, "", -1)
}

func TestStrangers(t *testing.T) {
	f := start(t, 1, 10)
	f.want(201, "PUT", "/v1/link", one, "", -1)
	f.want(201, "PUT", game, one, "mine", 0)
	f.want(403, "PUT", "/v1/link", other, "", -1) // full
	wrong := one[:33] + other[33:]
	for _, token := range []string{"", other, wrong, "../../etc.x", one + "0"} {
		f.want(401, "GET", game, token, "", -1)
		f.want(401, "PUT", game, token, "x", 1)
		f.want(401, "GET", game+"/versions", token, "", -1)
		f.want(401, "DELETE", "/v1/link", token, "", -1)
	}
	f.want(401, "PUT", "/v1/link", wrong, "", -1)
	f.want(404, "GET", "/v1/saves/secret", one, "", -1)
	f.want(400, "PUT", "/v1/saves/..%2F..%2Fx", one, "x", 0)
	f.want(413, "PUT", game, one, strings.Repeat("x", 1001), 1)
	f.want(400, "PUT", game, one, "", 1)
	if _, text := f.want(200, "GET", game, one, "", -1); text != "mine" {
		t.Fatal(text)
	}
}

func TestFiles(t *testing.T) {
	f := start(t, 5, 10)
	f.want(201, "PUT", "/v1/link", one, "", -1)
	f.want(201, "PUT", game, one, "mine", 0)
	id, secret, _ := strings.Cut(one, ".")
	kept, err := os.ReadFile(filepath.Join(f.root, id, "secret"))
	if err != nil || bytes.Contains(kept, []byte(secret)) {
		t.Fatal(string(kept), err)
	}
	if _, err := os.Stat(filepath.Join(f.root, id, "CUSA12636", "00000001-1767225600.save")); err != nil {
		t.Fatal(err)
	}
	// Something else in the folder is no save.
	if err := os.WriteFile(filepath.Join(f.root, id, "CUSA12636", ".new-1"), []byte("half"), 0o600); err != nil {
		t.Fatal(err)
	}
	if _, text := f.want(200, "GET", game, one, "", -1); text != "mine" {
		t.Fatal(text)
	}
	f.want(204, "DELETE", "/v1/link", one, "", -1)
	f.want(401, "GET", game, one, "", -1)
	left, err := os.ReadDir(f.root)
	if err != nil || len(left) != 0 {
		t.Fatal(left, err)
	}
}
