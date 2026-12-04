# ReadAny → Xteink X3: firmware status and handover

_A snapshot of what was built, what is proven, what is broken, and what remains.
Written 2026-12-04. Everything below refers to the working tree in
`crosspoint-reader/`; **nothing is committed** (see §12)._

---

## 1. Purpose

The goal is not "CrossPoint that syncs". It is **ReadAny becoming the firmware**: the
X3 is a client of the user's ReadAny server (`nextcloud.appsparkle.org`,
`/remote.php/dav/files/helye/ReadAny`), owning library, reading position and identity.
CrossPoint supplies only the engine: EPUB rendering, fonts, e-ink drivers, input.

Concretely, the target experience:

- open a book on the device and land where the phone/desktop app left off;
- read with no network, and have the position reach the server afterwards;
- books that are Japanese render as Japanese;
- the device is configurable and updatable **over the network**, without pulling the
  SD card.

## 2. What the firmware is now

`crosspoint-reader/` is a fork of CrossPoint Reader `develop` @ `f97dfce7`
(2.1.0-dev). Added on top:

```
src/readany/                      ~1,500 lines — the ReadAny client layer
  ReadAnyProtocol.{h,cpp}           wire types: manifest parse, peer merge, 4-field
                                    push serializer, URL building
  ReadAnyConfig.{h,cpp}             /.readany/config.json: baseUrl, username,
                                    password (obfuscated), remoteFolder, allowInsecure,
                                    MAC-derived deviceId
  ReadAnyClient.{h,cpp}             transport: GET json, GET→SD streaming, PUT, heap
                                    floors, peer file scanning
  ReadAnyLibrary.{h,cpp}            manifest → SD index (streamed), paged reads
  ReadAnyLink.{h,cpp}               <book>.anyid sidecar: local EPUB ↔ ReadAny UUID
  ReadAnyWifi.{h,cpp}               join a saved network on demand; release it
  HeroArt.h                         embedded 72×96 1-bit Totoro hero art

src/activities/readany/
  ReadAnySyncActivity.{h,cpp}       Sync screen: status, Sync now, Change server
  ReadAnyServerSettingsActivity     server/account/password/folder/insecure form

src/activities/home/HomeActivity.*  ReadAny home: header, hero, continue card,
                                    recently-read row, 2-tab bar (Library | Settings),
                                    and the held-both-side-buttons → Sync gesture

src/activities/reader/EpubReaderActivity.*
                                    pull on open, push on close, on-screen notices

src/network/CrossPointWebServer.*   /api/firmware, /api/readany, /api/readany/test
```

Removed from the user-visible surface: KOReader sync settings and its reader-menu
entry, OPDS servers, plugins toggle, and the old "File transfer" home entry (replaced
by a Settings row). Underlying implementations still compile; deletion is a later pass.

Build: **ESP32-C3, 5.43 MB image, 82.6 % of the 6.55 MB app partition, RAM 20.8 %.**
Simulator build also passes (`pio run -e simulator_x3`).

## 3. The wire contract (what the device expects)

Root = `{baseUrl}/{remoteFolder}`; for this account
`https://nextcloud.appsparkle.org/remote.php/dav/files/helye/ReadAny`.

```
{root}/sync/index.json                 app-maintained device registry (device never writes)
{root}/sync/device-<id>.json           one per device; the device writes only its own
{root}/data/file-manifest.json         library index (441 books → 346 EPUBs here)
{root}/data/books/<title>-<uuid>/…epub
```

Device record (exactly four fields, no `updated_at`):

```json
{"id":"<uuid>","progress":0.51,"current_cfi":"","progress_updated_at":1796374950505}
```

Rules the firmware enforces:

- `progress_updated_at` is epoch **milliseconds** and must beat the peer's value:
  `max(nowMs, peerValue + 1)`. This is proven — the device pushed exactly `peer + 1`.
- `current_cfi` is sent empty; the app keeps its own precise CFI
  (`COALESCE(?, current_cfi)` on its side).
- Book identity is the **sidecar** `<book>.anyid` holding the 36-char UUID. A book
  without one does not sync.
- `manifest.filePath` starts `/readany/…` but the real root is `ReadAny`; always graft
  from the `/data/books/` segment (a real bug this avoided).

To make a device record acceptable to the app, ReadAny must (already done):
`hasPosition` accepts a missing CFI, and the position-only UPDATE uses `COALESCE`.

## 4. User interface

- **Home** (528×792 portrait): `Library` + `N books` header, hero line
  `What will you read next?`, Totoro art top-right, continue-reading card with
  progress bar, `RECENTLY READ` row, bottom bar with **two** tabs.
- **Tab bar**: `Library | Settings`. Sync was removed from the bar to slim it; it opens
  by **holding both side buttons ~0.4 s on Home**.
- **Reading**: unchanged CrossPoint reader. Reading orientation is per-book in the
  reader menu; this unit needed `Portrait 180°`.
- **Sync screen**: `Last sync`, `Resolved root`, `Server`, `Account`, `Remote folder`,
  `Insecure HTTP`, `Test connection`, `Change server`.
- **Notices** in the reader: `Connecting…`, `Synced · N %`, and specific failures
  (`Sync: no Wi-Fi`, `no server`, `auth failed`, `server unreachable`,
  `clock not ready`, `not enough memory`).

## 5. Remote control (web API)

Available while **Connectivity → File transfer** is open (the web server only runs on
that screen — see §9.1).

| Route | Purpose |
|---|---|
| `GET /api/status` | version, IP, heap, uptime |
| `GET/POST /api/readany` | read/set server, username, password, folder, insecure |
| `POST /api/readany/test` | connect and report `{"ok":true,"root":…}` |
| `POST /api/firmware` `{"path":"/firmware.bin"}` | validate + flash a `.bin` already on the card, then restart |

Plus the pre-existing file manager and WebDAV (mount the device as a network drive).

**Proven on hardware:** image uploaded over WebDAV (5.4 MB, 18 s) then flashed with one
request — `{"ok":true}` in 22.5 s, no card, no cable. Bogus paths are refused
(`not found`, `invalid path`) without rebooting.

## 6. Fonts and Japanese

Measured on this device:

- **Built-in fonts have no CJK**: a Japanese EPUB renders as tofu boxes.
- **`.ttf`/`.otf`/`.ttc` on the card do nothing on the X3** — direct vector loading
  needs external RAM, which the C3 lacks. The registry reports `0 families`.
- **`.cpfont` works.** Generated from Noto Sans CJK JP (extracted from the `.ttc`) with
  `lib/EpdFont/scripts/fontconvert_sdcard.py --intervals cjk,ascii,punctuation
  --sizes 14,16,18` → 22,239 glyphs, 17.4 MB, installed at `/fonts/NotoJP/`.
- Discovery then finds `NotoJP`, and **selecting it** (Settings → Reader → Font family;
  stored as `sdFontFamilyName`) renders Japanese correctly, with proper line breaking.

Installed on the card; not yet on the user's real card (it was copied, then the card
was reclaimed — check `/fonts/NotoJP` exists).

**Known gap:** UI chrome (book titles in lists, status bar) still uses the built-in
font, so Japanese *titles* show as tofu even when the text renders.

## 7. Test harness

- `readany-mock/mock_dav.py` — serves the ReadAny surface, **validates every push**
  (four fields, ms clock, `0..1`, no `updated_at`) and rejects violations with 422.
  `--host 0.0.0.0` for LAN; `--seed` for a demo library + peer at 42 %.
- `crosspoint-simulator/` — SDL desktop build of the firmware.
  `CROSSPOINT_SIM_INPUT_SCRIPT` drives keys (`DOWN`, `ENTER`, `RIGHT`, `WAIT:<regex>`);
  capture with `grim` on `wayland-1` (the simulator's own `SHOT:`/`CROSSPOINT_SIM_SCREENSHOTS`
  do not write in this build).
- Real server reachable directly for inspection via WebDAV with the app password
  (stored on the device, not in this document).

## 8. Verified on hardware

| Behaviour | Evidence |
|---|---|
| Device talks HTTPS to the real Nextcloud | `/api/readany/test` → `{"ok":true,"root":"…/ReadAny"}` |
| Correct DAV path + Basic auth | real 401 before the password, `ok` after |
| Pull applies a peer position | mock: page jumped to **42 %**, `Synced · 42 %` |
| Push sends the local position | mock: `PUT` accepted, `progress 0.51`, clock = peer + 1 |
| Remote flash over Wi-Fi | `{"ok":true}` in 22.5 s, device rebooted into the new build |
| Japanese body text | `.cpfont` selected → correct rendering (simulator) |
| Web API on device | `/api/status`, `/api/readany`, `/api/readany/test` all answered |
| Book identity via sidecar | `/Books/Kitchen.epub.anyid` recognised by the client |

## 9. Known problems, in priority order

### 9.1 Pull from the real library fails on hardware — **unresolved**
`Sync server unreachable` when opening a book against `nextcloud.appsparkle.org`, even
though the same endpoint passes `/api/readany/test`. Suspects: the per-file TLS
sessions inside the reader's memory context, and the sheer size of the pull (§9.2).
The streaming rewrite compiles but has **not** been proven on the device.

### 9.2 The pull downloads ~7 MB per book open
ReadAny writes one `device-<id>.json` per device containing the whole library:
**measured 335–840 KB × 11 devices**. Streaming fixed the memory blow-up (it no longer
needs a 32 KB buffer), but not the cost. Every book open re-downloads every peer's
entire history.
**Fix:** a sync worker that runs on the Sync screen / after wake, writes a compact
local cache (`uuid → progress, clock`, ~20 KB for 441 books), and lets the reader open
off that cache with no network. Also needed for the next item.

### 9.3 The local stamp can pin a book indefinitely
`EpubReaderActivity::pushReadAnyProgress` writes `readany.bin` **before** attempting
the push (`if (at > 0) writeReadAnyStamp(*epub, at);`). One failed push therefore
records "now", and a server record from yesterday can never win again — the book always
opens at the device's old position. Reproduced against the real server (Kitchen stayed
on the cover).
**Fix:** write the stamp only when the push succeeded, or queue the position and let the
worker push later.

### 9.4 Wi-Fi is session-scoped, and the web server only lives on one screen
CrossPoint saves credentials in Settings and then tears the radio down; the web server
runs only while `CrossPointWebServerActivity` is open. The reader joins on demand, but
that path has not been isolated in testing (the web-server session was always up during
the successful runs).
**Fix:** a setting that keeps the server up while Wi-Fi is connected, and/or move the
sync work to a worker that owns its session.

### 9.5 Reader page orientation
On this unit the reading page was upside down with `orientation: 0` while the rest of
the UI was correct; the enum is identical in 1.6.0 and now, so it is not a settings
migration. User set `Portrait 180°`. Root cause unknown — worth finding, since every
other X3 would hit it.

### 9.6 Smaller items
- `allowInsecure` is stored and echoed but **does nothing** — the client always skips
  certificate checks. Either implement or delete the toggle.
- Wi-Fi signal "icons" are literally `||||` ASCII (`getSignalStrengthIndicator`), plus a
  dot for saved networks. Cosmetic, but it reads as broken.
- CJK book titles in UI chrome (§6).
- `Notes` tab was removed; clippings remain per-book in the reader menu.
- `fs_debug/` in the tree is simulator scratch — delete or ignore.
- The Device does not enumerate over USB on this machine (`lsusb` shows no `303a:*`,
  no `/dev/ttyACM*`), so there are no serial logs. Likely a charge-only cable or a
  charge-only port; unconfirmed.

## 10. How to build, flash, recover

```bash
cd crosspoint-reader
export PLATFORMIO_CORE_DIR=../.platformio XDG_CACHE_HOME=../.xdg-cache IDF_TOOLS_PATH=../.espressif
../.pio-venv/bin/pio run -e default                 # image: .pio/build/default/firmware.bin
../.pio-venv/bin/pio run -e simulator_x3            # desktop simulator
```

Flashing, in order of convenience:

1. **Over the network** (needs Connectivity → File transfer open):
   ```bash
   curl -T firmware.bin http://<device-ip>/firmware.bin
   curl -X POST http://<device-ip>/api/firmware -d '{"path":"/firmware.bin"}'
   ```
2. **SD card**: copy `firmware.bin` to the card root → Settings → **SD Firmware Update**
   → pick it. Requires a clean unmount; a card pulled mid-write may not show its files.
3. **Recovery**: hold **Up**, then press **Power** at boot → boots straight into the SD
   firmware picker (`recoveryMode`), which cannot be escaped except by flashing or
   power cycling.
4. **USB**: `pio run -e default -t upload`, or `esptool --chip esp32c3 --port /dev/ttyACM0
   --baud 921600 write_flash 0x10000 firmware.bin` (app image only; `firmware.factory.bin`
   at `0x0` for a stock device).

Screenshot on device: **hold Power + Down**.

## 11. Device facts

```
model          Xteink X3 (ESP32-C3, 528×792 portrait, 5 buttons: power, 2 side, 2 front)
serial         X3AW01CN26070102847
firmware       2.1.0-dev-develop-f97dfce7
device id      x3-d4059290c124  (derived from the Wi-Fi MAC)
server         https://nextcloud.appsparkle.org/remote.php/dav/files/helye
remote folder  ReadAny
app version    Nextcloud 31.0.14 behind Cloudflare
library        441 books, 346 EPUBs (largely Japanese learning material)
```

## 12. State of the tree — read this before touching anything

- **Nothing is committed.** `crosspoint-reader/` has 17 modified files and three
  untracked directories (`src/readany/`, `src/activities/readany/`,
  `test/readany_protocol/`). A `git checkout -- .` would destroy the work; there is no
  branch to recover from. **Commit to a branch before any further work.**
- Two worktrees exist for parallel agent work: `crosspoint-wt-client/`,
  `crosspoint-wt-sync/`. They hold stale copies; treat `crosspoint-reader/` as
  authoritative.
- The host tests in `test/readany_protocol/` cover the protocol parser but not the
  streaming client.

## 13. Recommended next steps

1. **Commit the tree** to a branch. Non-negotiable before anything else.
2. **Sync worker + local position cache** — fixes §9.1 and §9.2 together, and is the
   difference between "it syncs" and "it syncs and is pleasant to use".
3. **Stamp correctness** (§9.3): never record a position the server has not accepted.
4. **Keep the web server up** while connected (§9.4) — a setting, not a redesign.
5. **Real-library proof**: open Kitchen (or any book with progress) and see it land at
   the app's percentage, then close and confirm `device-x3-d4059290c124.json` appears in
   `ReadAny/sync/`.
6. **Orientation root cause** (§9.5).
7. Polish: signal bars, `allowInsecure`, CJK UI titles, delete the dead CrossPoint
   surface.

## 14. Before it can be called "ready"

None of this has been through the repository's own `firmware-handoff` process
(`CLAUDE.md` / `.agents/skills/firmware-handoff`): firmware checks, four independent
reviews, and explicit human acceptance of the behaviour and maintenance ownership. The
agents ran partial reviews for individual changes; the aggregate has not been reviewed,
and no hardware test plan has been signed off.
