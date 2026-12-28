// SPDX-License-Identifier: GPL-2.0-only

// Command cross-save keeps the saves of the game's CROSS-SAVE menu. It never sees what is in them: the game encrypts them with
// a key made from the link code, which stays on the devices. README.md has the setup and the protocol.
package main

import (
	"context"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"os/signal"
	"strconv"
	"syscall"
	"time"
)

func setting(name string, usual int) (int, error) {
	text := os.Getenv(name)
	if text == "" {
		return usual, nil
	}
	value, err := strconv.Atoi(text)
	if err != nil || value < 0 {
		return 0, fmt.Errorf("%s: %q is not a number", name, text)
	}
	return value, nil
}

func text(name, usual string) string {
	if value := os.Getenv(name); value != "" {
		return value
	}
	return usual
}

// health asks the running server, for Docker: the image has no other program.
func health(port int) error {
	client := http.Client{Timeout: 3 * time.Second}
	reply, err := client.Get(fmt.Sprintf("http://127.0.0.1:%d/v1/health", port))
	if err != nil {
		return err
	}
	defer reply.Body.Close()
	if reply.StatusCode != http.StatusOK {
		return errors.New(reply.Status)
	}
	return nil
}

func run() error {
	port, err1 := setting("CROSS_SAVE_PORT", 8787)
	codes, err2 := setting("CROSS_SAVE_MAX_CODES", 5)
	keep, err3 := setting("CROSS_SAVE_VERSIONS", 10)
	size, err4 := setting("CROSS_SAVE_MAX_MB", 8)
	if err := errors.Join(err1, err2, err3, err4); err != nil {
		return err
	}
	if len(os.Args) == 2 && os.Args[1] == "health" {
		return health(port)
	}
	if len(os.Args) != 1 {
		return errors.New("usage: cross-save [health]; settings are environment variables, see README.md")
	}
	folder := text("CROSS_SAVE_DATA", "/data")
	saves, err := newStore(folder, codes, keep)
	if err != nil {
		return fmt.Errorf("cannot write to the folder of the saves, which has to belong to the user this runs as (%d:%d): %w", os.Getuid(), os.Getgid(), err)
	}
	web := http.Server{
		Addr:              fmt.Sprintf(":%d", port),
		Handler:           newServer(saves, int64(size)<<20).handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       2 * time.Minute,
		WriteTimeout:      2 * time.Minute,
		IdleTimeout:       2 * time.Minute,
		MaxHeaderBytes:    16 << 10,
	}
	stop, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()
	stopped := make(chan error, 1)
	go func() {
		<-stop.Done()
		end, cancel := context.WithTimeout(context.Background(), 8*time.Second)
		defer cancel()
		stopped <- web.Shutdown(end)
	}()
	log.Printf("cross-save on port %d, folder %s, up to %d codes, %d versions of each save", port, folder, codes, keep)
	if err := web.ListenAndServe(); !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	return <-stopped
}

func main() {
	log.SetFlags(log.LstdFlags)
	if err := run(); err != nil {
		log.Fatal(err)
	}
}
