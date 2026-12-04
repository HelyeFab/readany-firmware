# ReadAny Reader

Firmware for the **Xteink X3** that turns the device into a client of a
[ReadAny](https://github.com/HelyeFab/ReadAny) server.

This is a personal fork of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)
(MIT). CrossPoint supplies the engine — EPUB rendering, fonts, e-ink drivers, input.
ReadAny supplies the library, the reading position and the identity. CrossPoint's own
network integrations (KOReader sync, OPDS, plugins) are not part of this build's UI.

> **Status: work in progress, one device.** It builds for the ESP32-C3 and runs on the
> author's X3. What is proven on hardware, what is broken, and what remains is in
> [docs/readany/HANDOVER.md](docs/readany/HANDOVER.md). Read that before relying on
> anything here.

## What it does

**Reading.** The CrossPoint engine: EPUB 2/3 layout, hyphenation, custom SD fonts,
dictionaries, bookmarks, clippings, night mode. Unchanged from upstream.

**ReadAny sync.** On book open the device joins a saved network, pulls the newest
record for that book from `ReadAny/sync/`, and opens at that position. On close it
pushes the position it reached. Page turns never touch the network.

```json
{"id":"<uuid>","progress":0.51,"current_cfi":"","progress_updated_at":1796374950505}
```

The clock is epoch milliseconds and is always `max(now, peer + 1)`, so the app accepts
the device's write as newer. `current_cfi` is sent empty — the app keeps its own
precise location.

**Book identity.** A book syncs only if `<book>.epub.anyid` sits next to it containing
its 36-character ReadAny UUID. A book without one is read normally and simply does not
sync.

**Japanese.** The built-in fonts carry no CJK; a Japanese EPUB renders as tofu until an
SD-card font is selected. `.ttf`/`.otf`/`.ttc` do **not** load on the X3 (no PSRAM) —
it needs a `.cpfont`. See [Fonts](#fonts) below.

**Web control.** While *Connectivity → File transfer* is open the device serves a file
manager, WebDAV, and:

| Route | Purpose |
|---|---|
| `GET /api/status` | firmware name/version, IP, heap, uptime |
| `GET/POST /api/readany` | read or set server, account, password, remote folder |
| `POST /api/readany/test` | verify the connection, returns the resolved root |
| `POST /api/firmware` `{"path":"/firmware.bin"}` | flash a `.bin` already on the card |

**Home.** Portrait layout with a continue-reading card and a recently-read row. Two
tabs, `Library` and `Settings`. **Hold both side buttons on Home** to open Sync.

## Build

PlatformIO (pioarduino core). ESP32-C3 only, at present.

```bash
git clone --recursive https://github.com/HelyeFab/readany-firmware
cd readany-firmware
pio run -e default          # image: .pio/build/default/firmware.bin
pio run -e simulator_x3     # optional: native SDL build, no device needed
```

`firmware.factory.bin` (same directory) is the full image for a stock device.

## Flash

Pick the one that matches your situation.

1. **Over Wi-Fi**, if the device already runs this firmware and the web server is open:
   ```bash
   curl -T firmware.bin http://<device-ip>/firmware.bin
   curl -X POST http://<device-ip>/api/firmware -d '{"path":"/firmware.bin"}'
   ```
2. **SD card**: copy `firmware.bin` to the card root → Settings → **SD Firmware Update**
   → select it. Unmount the card cleanly first; a card pulled mid-write can leave the
   file invisible to the device.
3. **Recovery**: hold **Up**, then press **Power**. Boots straight into the SD picker.
4. **USB**: `pio run -e default -t upload`, or
   `esptool --chip esp32c3 --port /dev/ttyACM0 --baud 921600 write_flash 0x10000 firmware.bin`.

Hold **Power + Down** for a screenshot.

## Configure

On the device: **Sync → Change server**, or from the web API.

```
Server         https://your-host/remote.php/dav/files/<user>   (the WebDAV endpoint)
Account        <user>
Password       app password, recommended over the account password
Remote folder  ReadAny            (configurable; nested paths allowed)
```

Settings live in `/.readany/config.json`. The device id is derived from the Wi-Fi MAC
(`x3-<12 hex>`), so a card moved to another reader cannot make two devices share one
sync file.

Running the server side is out of scope for this repository. The contract the firmware
expects is documented in [docs/readany/readany-firmware-protocol.md](docs/readany/readany-firmware-protocol.md).

## Fonts

`.cpfont` only, on this hardware. To build one for Japanese:

```bash
python3 lib/EpdFont/scripts/fontconvert_sdcard.py NotoSansCJK-Regular.otf \
  --intervals cjk,ascii,punctuation --sizes 14,16,18 --name NotoJP \
  --output-dir /path/to/card/fonts/NotoJP
```

Requires `freetype-py`, `fonttools`, `pyyaml`, `zopfli`
(`lib/EpdFont/scripts/requirements.txt`). A `.ttc` must be split into a single face
first. Then choose the family under **Settings → Reader → Font family**.

## Licence and attribution

This fork's changes are MIT, same as the upstream project. See [LICENSE](LICENSE), which
retains the original copyright notice — required by the MIT terms:

> CrossPoint Reader, Copyright (c) 2025 CrossPoint Reader organization

The FreeInk SDK (`freeink-sdk/`) and the third-party libraries under `lib/` and
`licenses/` carry their own terms. Note that the TLS stack is **wolfSSL**, which is
GPLv2 or commercial: distributing a binary linked against it has licence consequences
that MIT alone does not settle.

Not affiliated with Xteink, FreeInk, or the CrossPoint maintainers.
