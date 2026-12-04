# ReadAny X3 firmware — architecture

Device: **Xteink X3** (ESP32-C3, 380 KB RAM, 792×528, buttons, SD, Wi-Fi).
Goal: the device **is a ReadAny device**. ReadAny owns library, progress, identity.
CrossPoint (MIT) donates the reading engine only.
Audience: your own reader — one X3.

> **Source of truth.** This plan is written against the **uncommitted** work in
> `~/Dev/readany-canonical-rebuild` (branch `integrate/holiday-2026-10`, head `de3ebfbb`).
> The handover commit `0fad12c1` on `wip/linuxai-handover-2026-11-15-canonical-rebuild`
> does **not** contain it: no `progress_updated_at` column
> (`packages/core/src/db/db-core.ts`) and no
> `packages/core/src/sync/reading-position-merge.ts`. Commit that work before building
> against it, or the firmware will target a protocol the repo does not have.

---

## 1. The key finding

ReadAny's sync is **incremental and per-device, JSON over WebDAV**
(`packages/core/src/sync/simple-sync.ts`):

```
/readany/sync/device-{deviceId}.json    ← each device writes ONLY its own file
/readany/sync/index.json                ← optional device registry
/readany/data/file-manifest.json        ← canonical library index
/readany/data/books/{title}-{uuid}/{title}.{ext}
```

Remote changes are applied last-write-wins per record on `updated_at`
(`shouldApplyRemoteRecord`), and upserts are **partial**: unknown columns are
filtered out (`filterRecordToExistingColumns`) and only the columns present in
the record are written (`ON CONFLICT DO UPDATE SET`).

Consequence: **the X3 is just another sync peer.** No server work, no SQLite on
the device, no new API. The firmware writes one small JSON file and reads the
app's.

---

## 2. What the firmware has to do

### 2.1 Read the library

`GET /readany/data/file-manifest.json` gives every book:

```json
{"version":1,"generatedAt":1735900000000,
 "books":{"3f2a1c9e-…":{"folderName":"Foundryside-3f2a1c9e-…",
          "filePath":"/readany/data/books/Foundryside-3f2a1c9e-…/Foundryside.epub",
          "coverPath":"…/Foundryside.jpg","fileSize":1234567,"updatedAt":1735900000000}}}
```

The book id is the trailing 36 chars of the folder name (UUID v4, see
`sync-naming.ts:parseBookFolderName`). Download with the existing
`HttpDownloader::downloadToFile`, store `<uuid>.<ext>` on the card, and keep the
mapping in `/.readany/library.json`.

**No PROPFIND needed for the library** — the manifest is the index.

### 2.2 Read progress

```
GET /readany/sync/index.json          → {"devices":{"<id>":{"path","timestamp"}}}
GET /readany/sync/device-<id>.json    → for every id except our own
```

Take `tables.books.records[]` matching our `uuid` and keep the one with the
largest **`progress_updated_at`** (falling back to `updated_at`), then apply:

- `progress` — float 0..1 → seek to that fraction
- `current_cfi` — foliate EPUB CFI
- `last_opened_at` — for the "continue reading" shelf

`progress_updated_at` exists because ReadAny now tracks reading movement and
metadata edits on **independent clocks** (`reading-position-merge.ts`). A device
that only moves the reading position should only move that clock.

### 2.3 Write progress

`PUT /readany/sync/device-x3-<mac>.json`:

```json
{"deviceId":"x3-a0b1c2d3e4f5","timestamp":1735900123456,"since":0,
 "tables":{"books":{"records":[
   {"id":"3f2a1c9e-…","progress":0.4867,
    "current_cfi":"epubcfi(/6/18!/4/6[p4]/1:96)",
    "progress_updated_at":1735900123456}],
   "deletedIds":[],"deletedTimestamps":{}}}}
```

Four fields. Deliberately **no `updated_at` and no metadata**: leaving
`updated_at` out keeps `shouldApplyRemoteRecord` false, so the app takes the
position-only path — `UPDATE books SET progress, current_cfi, progress_updated_at`
(`simple-sync.ts:352-358`) — instead of touching the row wholesale. That path
exists precisely so a partial record cannot violate `books`' NOT NULL columns.

### 2.4 Do NOT touch `index.json`

`saveDeviceSnapshot` does read-modify-write on it. The device writing it would
race the app and lose other devices' entries. The app discovers peers by listing
`/readany/sync` (`listRemoteDeviceFiles` has a `listDir` fallback), so a device
file alone is enough. One less failure mode.

---

## 3. Transport: smaller than expected

What the firmware actually needs on the wire:

| Need | Existing code | Gap |
|---|---|---|
| `GET`/`PUT` small JSON with auth | `freeink::SecureHttpClient` — **already implements GET/POST/PUT**, custom headers, keep-alive across a burst, TLS via wolfSSL (`freeink-sdk/libs/network/SecureNet/include/SecureHttpClient.h`) | — |
| `PUT` a file/body by offset | same class: `BodyReader` callback restarts at offset zero | — |
| `GET` a book to SD with progress UI | `HttpDownloader::downloadToFile` (Basic/Bearer, redirects, `.part` staging) | — |
| JSON parse/serialize | ArduinoJson (used everywhere) | — |
| Wall clock | `lib/TrustedTime` (`syncNow`, `note`) | — |
| Credentials store | pattern from `OpdsServerStore` | ~50 lines |

ReadAny's WebDAV client uses **HTTP Basic** (`packages/core/src/sync/webdav-client.ts:309-313`),
which `SecureHttpClient` and `HttpDownloader` already send. So: no WebDAV library,
no PROPFIND, no multistatus XML, no new transport. `ReadAnyClient` is a state
machine over existing calls — closer to 300–500 lines than to a thousand.

(The original `SyncRequest` in `src/sync` is worth reading as a template: it is
the same pattern for a different protocol, including the C3 buffer/heap guard.)

---

## 4. The one hard part: positions

ReadAny stores foliate CFIs (`current_cfi`) plus a `progress` float. CrossPoint's
engine has no CFI concept — it has spine index + page + paragraph.

**Percentage-only is not free.** `mergeReadingPosition` applies a position only
when `typeof remote.current_cfi === "string" && typeof remote.progress === "number"`,
so a record with `progress` alone is silently ignored. Sending `current_cfi: ""`
passes the check but overwrites the app's precise position with an empty string.
So pick one:

- **(a) Emit a chapter-level CFI from the firmware.** Spine index → `epubcfi(/6/{2*(spine+1)})`,
  refine later to a text offset. No app change, and it keeps the app's exact-position
  model intact. Must be verified against foliate's resolver — CFI step grammar is
  strict and a rejected CFI means no resume at all.
- **(b) Allow percentage-only, preserving the app's CFI.** ~5 lines in
  `reading-position-merge.ts` (`hasPosition` accepts a missing `current_cfi`) and
  `current_cfi = COALESCE(?, current_cfi)` in the position-only UPDATE. Cheapest,
  ships first, and the app refines the CFI the next time it reads.

Recommended: **(b) now, (a) next** — then the device resumes within a paragraph and
the app keeps its precision in the meantime.

---

## 5. Traps (these will cost a day each if missed)

1. **Milliseconds vs seconds.** ReadAny uses `Date.now()` (ms). Firmware
   `trustedtime` returns epoch **seconds**. A device pushing seconds looks
   like 1970 and never wins a last-write-wins comparison.
2. **The X3 has no battery RTC.** RTC support is per-board (`RtcType` in
   `BoardConfig.h`); the C3 X3 profile has none, so a cold boot starts near
   epoch 0 and only `trustedtime`'s persisted NVS floor plus SNTP lift it. Call
   `trustedtime::syncNow()` *before* any push; refuse to push when
   `trustedNow()` returns 0.
3. **Clock skew.** Use `progress_updated_at = max(nowMs, remoteProgressUpdatedAt + 1)`.
   The app itself writes `MAX(progress_updated_at + 1, now)` on a real page turn
   (`book-queries.ts:320-326`), so a device that merely sends `now` can lose by one
   millisecond forever. The app's value is visible in its own device file — read it first.
4. **Missing `current_cfi` = no position update** (see §4). Not an error, just silently ignored.
5. **Insert vs update.** The position-only path only runs when the book already
   exists in the app's database. For an unknown `id`, `localState` is undefined →
   `metadataWins` is true → a partial INSERT hits `books.file_path NOT NULL` and
   fails the whole sync. Only push ids that came from the manifest.
6. **C3 heap.** TLS needs ≥40 KB free heap / ≥20 KB largest block (the
   `SyncRequest::ready()` floor). The sync borrows the framebuffer on C3 — never
   start one while a chapter is building.
7. **Size.** 32 KB of JSON buffer is already the ceiling in `SyncRequest`. Push
   one record per book, debounced, not a whole-library blob.

---

## 6. What happens to CrossPoint

| Piece | Decision |
|---|---|
| `lib/Epub` (42.7k lines), `lib/EpdFont`, `lib/GfxRenderer` | **Keep** — rendering is the moat |
| FreeInk SDK / HAL (X3 panel, SD, buttons, Wi-Fi, power) | **Keep** |
| `src/activities/reader` | Keep, restyle |
| `src/activities/home`, `library` | **Replace** with ReadAny shelves / continue-reading |
| `src/sync` (KOSync, bookmarks, sessions) | **Delete** (919 lines) — replaced by `ReadAnyClient` |
| OPDS browser, Calibre, plugin catalog | Delete (not needed) |
| WebDAV *server*, web UI | Delete for v1 (add later only if you want app→device push) |
| 34 locales, 8 other board profiles | Trim to `default` (X3/X4) and your languages |

Flash is not the constraint (two 6.4 MB OTA slots, build ~5 MB). RAM is.

---

## 7. Work breakdown

| Step | Work | Estimate |
|---|---|---|
| W0 | Fork, delete the above, get `pio run` green, simulator on X3 profile | 2–3 days |
| W1 | `ReadAnyClient`: Basic auth, GET/PUT over `SecureHttpClient`, time sync, credentials in settings | 2–3 days |
| W2 | Remote library: manifest → SD cache → list screen, download on open | 1–2 weeks |
| W3 | Progress: pull on open, push on page turn/close/sleep. App-side merge already exists, so this is firmware + the 5-line percentage-only tweak from §4(b) | 4–5 days |
| W4 | ReadAny home (continue reading), branding, trimming | 1–2 weeks |
| W5 | Chapter-level CFI (§4a), reading sessions, highlights | open |

Verification without hardware: `crosspoint-simulator` (`-DSIMULATOR_DEVICE_X3`)
renders the X3 panel in SDL2, and a local WebDAV root (nginx/Apache `dav`, or a
tiny Node server) can impersonate ReadAny with two JSON files and one EPUB. That
lets W1–W4 be tested end to end before a single flash.

---

## 8. Open decisions

1. **Library UX**: mirror the app's shelves (`book_groups`) or a flat
   continue-reading-first list?
2. **Offline**: books cached on SD are readable without Wi-Fi — confirm that is
   the intent (it should be, for an e-reader).
3. **Highlights**: pull-only in v1, or push device highlights into ReadAny's
   `highlights` table (needs anchoring, the same CFI problem as §4)?
