#!/usr/bin/env python3
"""Two devices and a stranger with the client of the CROSS-SAVE menu, against the real server (server/cross-save)."""
from pathlib import Path
import http.server
import os
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time

root = Path(__file__).resolve().parents[2]
core = root / "local/ps4recomp-full/pkg/runtime/core"
GAME = "CUSA12636"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    fixture, server = temp / "fixture", temp / "server"
    flags = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", f"-I{core}"]
    sources = [Path(__file__).with_name("cross_save_fixture.c"), core / "ps4_cross_save.c", core / "monocypher.c"]
    if sys.platform == "darwin":
        subprocess.run(["cc", "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-c", core / "ps4_web_apple.m", "-o", temp / "http.o"], check=True)
        sources += [temp / "http.o", "-framework", "Foundation"]
    else:
        sources += [root / "runtime/linux/web.c", "-ldl", "-lpthread"]
    build = subprocess.Popen(["cc", *flags, *sources, "-o", fixture])
    subprocess.run(["go", "build", "-o", server, "."], cwd=root / "server/cross-save", check=True, env={**os.environ, "GOTOOLCHAIN": "local", "GOWORK": "off"})
    assert build.wait() == 0
    port = free_port()
    address, data = f"127.0.0.1:{port}", temp / "data"

    def start_server(codes=2):
        process = subprocess.Popen([server], stderr=subprocess.DEVNULL, env={"CROSS_SAVE_PORT": str(port), "CROSS_SAVE_DATA": str(data), "CROSS_SAVE_MAX_CODES": str(codes)})
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), 0.1).close()
                return process
            except OSError:
                time.sleep(0.05)
        raise SystemExit("the server does not start")

    def device(name, *command, wait=True):
        folder = temp / name
        folder.mkdir(exist_ok=True)
        process = subprocess.Popen([fixture, *command], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env={**os.environ, "PS4_CONFIG_PATH": str(folder / "config.toml")})
        if not wait:
            return process
        out = process.communicate()[0].splitlines()
        assert process.returncode == 0, (name, command, process.returncode)
        return out

    def expect(text, out):
        assert text in out[-1], (text, out)
        return out

    device("phone", "reading")
    expect("The server does not answer", device("phone", "server", address))
    running = start_server()
    try:
        expect("Enter the address", device("phone", "create"))
        expect("no usable address", device("phone", "server", "http://example.com"))
        expect("The server is there.", device("phone", "server", address))
        kept = temp / "phone/cross-save.txt"
        assert kept.stat().st_mode & 0o777 == 0o600
        code = expect("Linked.", device("phone", "create"))[-1].split("|")[1]
        assert len(code) == 19 and code in kept.read_text()
        assert device("phone", "view")[-1] == f"http://{address}|{code}||0"
        expect("has a code already", device("phone", "create"))
        expect("Unlink this device first", device("phone", "server", "saves.example.com"))

        device("mac", "server", address)
        expect("16 letters", device("mac", "enter", "ABCD"))
        expect("does not know this code", device("mac", "enter", "ABCD-EFGH-JKMN-PQRS"))
        expect("Linked.", device("mac", "enter", code.lower().replace("-", " ")))

        expect("no save on the server yet", device("mac", "load", GAME))
        device("mac", "blind")
        expect("Saved on the server.", device("phone", "save", GAME, "from the phone"))
        assert expect("was read", device("mac", "load", GAME))[0] == "from the phone"
        expect("no save on the server yet", device("mac", "load", "CUSA12380"))

        # Both see the same version and save: the second one is refused and loses nothing.
        slow = device("mac", "save", GAME, "from the mac", "2", wait=False)
        time.sleep(0.7)
        expect("Saved on the server.", device("phone", "save", GAME, "phone again"))
        out = slow.communicate()[0].splitlines()
        expect("Another device has saved meanwhile", out)
        assert device("mac", "load", GAME)[0] == "phone again"
        expect("Saved on the server.", device("mac", "save", GAME, "from the mac"))
        assert device("phone", "load", GAME)[0] == "from the mac"

        # The server cannot read them, and a changed or exchanged one is not taken.
        saves = sorted(data.glob(f"*/{GAME}/*.save"))
        assert len(saves) == 3
        assert not any(word in save.read_bytes() for save in saves for word in (b"phone", b"mac", code.replace("-", "").encode()))
        newest = saves[-1].read_bytes()
        saves[-1].write_bytes(newest[:-1] + bytes([newest[-1] ^ 1]))
        expect("cannot be read", device("phone", "load", GAME))
        saves[-1].write_bytes(newest)
        other = saves[-1].parent.parent / "CUSA12380"
        other.mkdir()
        (other / saves[-1].name).write_bytes(newest)
        expect("cannot be read", device("phone", "load", "CUSA12380"))
        saves[-1].write_bytes(b"short")
        expect("cannot be read", device("phone", "load", GAME))

        expect("no longer linked", device("mac", "unlink"))
        assert device("mac", "load", GAME) == ["cannot start"]
        device("stranger", "server", address)
        expect("Linked.", device("stranger", "create"))
        expect("no save on the server yet", device("stranger", "load", GAME))
        expect("takes no new codes", device("mac", "create"))
        expect("Cross-save is off.", device("mac", "server", ""))
    finally:
        running.terminate()
        assert running.wait(10) == 0
    expect("does not answer", device("phone", "load", GAME))
    # Something else at the address.
    class Page(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200)
            self.end_headers()
            self.wfile.write(b"<html>something else</html>")

        def log_message(self, *_):
            pass

    with socketserver.TCPServer(("127.0.0.1", free_port()), Page) as web:
        threading.Thread(target=web.serve_forever, daemon=True).start()
        expect("no cross-save server at this address", device("mac", "server", f"127.0.0.1:{web.server_address[1]}"))
        web.shutdown()
print("cross-save client and server: link codes, saves, conflicts, damage and errors passed")
