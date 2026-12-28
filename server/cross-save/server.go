// SPDX-License-Identifier: GPL-2.0-only

package main

import (
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// What GET /v1/health answers, so that the game can tell a wrong address from a server without a save.
const serviceName = "persona-dancing-cross-save"

var (
	idForm   = regexp.MustCompile(`^[0-9a-f]{32}$`)
	keyForm  = regexp.MustCompile(`^[0-9a-f]{64}$`)
	gameForm = regexp.MustCompile(`^CUSA[0-9]{5}$`)
)

type server struct {
	store   *store
	maxSize int64
	busy    chan struct{} // saves in memory at the same time
	now     func() time.Time
}

func newServer(s *store, maxSize int64) *server {
	return &server{store: s, maxSize: maxSize, busy: make(chan struct{}, 8), now: time.Now}
}

func (s *server) handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /v1/health", func(w http.ResponseWriter, r *http.Request) {
		answer(w, http.StatusOK, map[string]any{"service": serviceName, "api": 1})
	})
	mux.HandleFunc("GET /v1/link", s.with(func(w http.ResponseWriter, r *http.Request, id, secret string) error {
		s.store.mu.RLock()
		defer s.store.mu.RUnlock()
		if err := s.store.allowed(id, secret); err != nil {
			return err
		}
		w.WriteHeader(http.StatusNoContent)
		return nil
	}))
	mux.HandleFunc("PUT /v1/link", s.with(func(w http.ResponseWriter, r *http.Request, id, secret string) error {
		created, err := s.store.link(id, secret)
		if err != nil {
			return err
		}
		if created {
			log.Printf("new code %.8s", id)
			w.WriteHeader(http.StatusCreated)
		} else {
			w.WriteHeader(http.StatusNoContent)
		}
		return nil
	}))
	mux.HandleFunc("DELETE /v1/link", s.with(func(w http.ResponseWriter, r *http.Request, id, secret string) error {
		if err := s.store.remove(id, secret); err != nil {
			return err
		}
		log.Printf("code %.8s and its saves deleted", id)
		w.WriteHeader(http.StatusNoContent)
		return nil
	}))
	mux.HandleFunc("GET /v1/saves/{game}/versions", s.with(func(w http.ResponseWriter, r *http.Request, id, secret string) error {
		game := r.PathValue("game")
		if !gameForm.MatchString(game) {
			return errNoSave
		}
		all, err := s.store.list(id, secret, game)
		if err != nil {
			return err
		}
		if all == nil {
			all = []version{}
		}
		answer(w, http.StatusOK, all)
		return nil
	}))
	mux.HandleFunc("GET /v1/saves/{game}", s.with(s.download))
	mux.HandleFunc("PUT /v1/saves/{game}", s.with(s.upload))
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store") // nothing between the server and the game keeps a save
		w.Header().Set("X-Content-Type-Options", "nosniff")
		mux.ServeHTTP(w, r)
	})
}

func (s *server) download(w http.ResponseWriter, r *http.Request, id, secret string) error {
	game := r.PathValue("game")
	var number int64
	if asked := r.URL.Query().Get("version"); asked != "" {
		n, err := strconv.ParseInt(asked, 10, 64)
		if err != nil || n < 1 {
			return errNoSave
		}
		number = n
	}
	if !gameForm.MatchString(game) {
		return errNoSave
	}
	s.busy <- struct{}{}
	defer func() { <-s.busy }()
	v, data, err := s.store.get(id, secret, game, number)
	if err != nil {
		return err
	}
	describe(w, v)
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Content-Length", strconv.Itoa(len(data)))
	_, err = w.Write(data)
	if err != nil {
		log.Printf("code %.8s: %s version %d not sent to its end", id, game, v.Number)
	}
	return nil
}

func (s *server) upload(w http.ResponseWriter, r *http.Request, id, secret string) error {
	game := r.PathValue("game")
	after, err := strconv.ParseInt(r.Header.Get("X-After-Version"), 10, 64)
	if err != nil || after < 0 || !gameForm.MatchString(game) {
		answer(w, http.StatusBadRequest, map[string]string{"error": "no X-After-Version or no such game"})
		return nil
	}
	if _, err := s.store.list(id, secret, game); err != nil { // before a stranger's data is read
		return err
	}
	s.busy <- struct{}{}
	defer func() { <-s.busy }()
	data, err := io.ReadAll(http.MaxBytesReader(w, r.Body, s.maxSize))
	var tooLarge *http.MaxBytesError
	if errors.As(err, &tooLarge) {
		answer(w, http.StatusRequestEntityTooLarge, map[string]string{"error": "the save is too large"})
		return nil
	}
	if err != nil || len(data) == 0 {
		answer(w, http.StatusBadRequest, map[string]string{"error": "the save did not arrive"})
		return nil
	}
	v, err := s.store.put(id, secret, game, after, data, s.now())
	if err != nil {
		if errors.Is(err, errConflict) {
			describe(w, v)
		}
		return err
	}
	log.Printf("code %.8s: %s version %d, %d bytes", id, game, v.Number, v.Size)
	describe(w, v)
	answer(w, http.StatusCreated, v)
	return nil
}

// with reads "Authorization: Bearer <id>.<secret>" and turns errors into answers.
func (s *server) with(do func(http.ResponseWriter, *http.Request, string, string) error) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		token, _ := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		id, secret, _ := strings.Cut(token, ".")
		err := errUnknown
		if idForm.MatchString(id) && keyForm.MatchString(secret) {
			err = do(w, r, id, secret)
		}
		switch {
		case err == nil:
		case errors.Is(err, errUnknown):
			answer(w, http.StatusUnauthorized, map[string]string{"error": err.Error()})
		case errors.Is(err, errFull):
			answer(w, http.StatusForbidden, map[string]string{"error": err.Error()})
		case errors.Is(err, errNoSave):
			answer(w, http.StatusNotFound, map[string]string{"error": err.Error()})
		case errors.Is(err, errConflict):
			answer(w, http.StatusConflict, map[string]string{"error": err.Error()})
		default:
			log.Printf("%s %s: %v", r.Method, r.URL.Path, err)
			answer(w, http.StatusInternalServerError, map[string]string{"error": "the server cannot use its folder"})
		}
	}
}

func describe(w http.ResponseWriter, v version) {
	w.Header().Set("X-Version", strconv.FormatInt(v.Number, 10))
	w.Header().Set("X-Time", strconv.FormatInt(v.Time, 10))
}

func answer(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(value)
}
