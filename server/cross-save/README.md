# Cross-save server

A small server for the games' own **SYSTEM → CROSS-SAVE** menu. You run it yourself; there is no public one. It keeps the
saves of your devices, without accounts:

- Your first device makes a **link code**. Whoever enters the code has the same saves.
- The games encrypt the saves with a key made from the code, which never leaves your devices. The server cannot read them, and
  **nobody can recover a lost code**.
- The newest 10 versions of each save are kept.

How to use it in the game: [the user guide](../../docs/user/settings-and-controls.md#cross-save).

## On Unraid

1. In Unraid's terminal make the folder and give it to the user the server runs as:

   ```sh
   mkdir -p /mnt/user/appdata/persona-dancing-cross-save
   chown 99:100 /mnt/user/appdata/persona-dancing-cross-save
   ```

2. With the **Compose Manager** plugin add a stack, paste [`compose.yaml`](compose.yaml) and start it with **Compose Up**. It builds the image
   from this repository; no image is published.

   Without the plugin, in the terminal:

   ```sh
   docker build -t persona-dancing-cross-save "https://github.com/bar-shemtov/PersonaDancingRecomp.git#main:server/cross-save"
   docker run -d --name persona-dancing-cross-save --restart unless-stopped -p 8787:8787 \
     --read-only --cap-drop ALL --security-opt no-new-privileges:true \
     -v /mnt/user/appdata/persona-dancing-cross-save:/data persona-dancing-cross-save
   ```

3. Open `http://<address of Unraid>:8787/v1/health`. It answers `{"api":1,"service":"persona-dancing-cross-save"}`.

At home that is enough: enter `<address of Unraid>:8787` as the server in the game.

## From anywhere, with a Cloudflare Tunnel

A tunnel gives the server an `https` address without an open port in your router. You need a domain at Cloudflare.

1. In Cloudflare's dashboard create a tunnel and run its connector (`cloudflared`) on Unraid as Cloudflare shows it.
2. Add a public hostname to it, for example `saves.example.com`, with the service `http://<address of Unraid>:8787`.
3. Open `https://saves.example.com/v1/health`, then enter `saves.example.com` as the server in the game.

- **No login in front.** A Cloudflare Access policy asks for a sign-in the game cannot show.
- The game is not a browser. If it reports another server at the address, look at **Security → Events** for a challenge, and add a rule that skips
  *Browser Integrity Check* and *Bot Fight Mode* for this hostname. A rate limit is fine.
- **Close it once your devices are linked:** set `CROSS_SAVE_MAX_CODES: 0` and start the container again. Your code still works,
  and strangers cannot make one of their own.

## Settings

Environment variables:

| Name | Usual | Meaning |
| --- | --- | --- |
| `CROSS_SAVE_MAX_CODES` | 5 | How many link codes there may be; 0 takes no new ones |
| `CROSS_SAVE_VERSIONS` | 10 | Versions kept of each save |
| `CROSS_SAVE_MAX_MB` | 8 | The largest save (one is about 1.8 MB) |
| `CROSS_SAVE_PORT` | 8787 | The port inside the container |
| `CROSS_SAVE_DATA` | `/data` | The folder of the saves |

- **Backup:** copy the folder. It is of use only with a device that is still linked, or the code.
- **Update:** build again (`docker compose build --pull --no-cache`, then `up -d`). The saves stay.
- **Remove a code:** delete its folder. The log names each code by the first 8 characters of its folder.

## Protocol

Every request but the first carries `Authorization: Bearer <id>.<secret>`, 32 and 64 hexadecimal digits that the game makes from the code. The
server keeps a hash of the secret.

| Request | Effect |
| --- | --- |
| `GET /v1/health` | Who is there |
| `PUT`, `GET`, `DELETE /v1/link` | Adds the code, asks whether it is known, deletes it with its saves |
| `GET /v1/saves/<title id>` | The newest version, or `?version=<n>`; `X-Version` and `X-Time` tell which |
| `GET /v1/saves/<title id>/versions` | The list |
| `PUT /v1/saves/<title id>` | A new version. `X-After-Version` is the one the device saw last (0: none); if there is a newer one the answer is 409 and nothing changes |

The client is `ps4_cross_save.c` in the [overlay](../../docs/dev/translator-overlay.md); [how the games use it](../../docs/dev/cross-save.md).

## Development

```sh
go vet ./... && go test -race ./...
CROSS_SAVE_DATA=/tmp/cross-save go run .
python3 ../../tests/runtime/cross_save_test.py   # the game's client against this server
```
