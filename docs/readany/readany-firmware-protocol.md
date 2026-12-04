# ReadAny ↔ X3 wire contract (frozen for the parallel build)

This is the interface the three workstreams implement against. It is deliberately
small. Nothing here may change without stopping both tracks.

Source of truth for ReadAny behaviour: `~/Dev/readany-canonical-rebuild`,
`packages/core/src/sync/{simple-sync,reading-position-merge}.ts`.

---

## 1. Transport

- HTTP **Basic** auth, same credentials the app uses for its WebDAV server.
- Base URL: user-configured, e.g. `https://dav.example.com/readany` (no trailing slash).
- Device does `GET` and `PUT` only. **No PROPFIND, no MKCOL, no locking.**
- All JSON bodies are UTF-8, `Content-Type: application/json`.
- Device id: `x3-` + lowercase hex MAC, filename-safe: `x3-a0b1c2d3e4f5`.

## 2. Remote layout (existing, do not extend)

**The root is configurable.** ReadAny's Sync screen has a `Remote Folder`
(default `ReadAny`, nested paths allowed, created on first sync). It sits under the
server URL, which is the WebDAV endpoint itself — e.g. for Nextcloud
`https://xsparkle.org/remote.php/dav/files/he1ye` + `ReadAny`. So:

```
{root} = {baseUrl} / {remoteFolder}      ← config, never hardcoded
{sync} = {root}/sync
{data} = {root}/data
```

```
{sync}/device-{deviceId}.json     ← one file per device, written only by that device
{sync}/index.json                 ← app-maintained registry. DEVICE NEVER WRITES IT.
{data}/file-manifest.json         ← library index, app-maintained
{data}/books/{title}-{uuid}/{title}.epub
```

The device must NOT assume `readany` in the path. A wrong root is a 404 that is
indistinguishable from an unconfigured server, so the sync screen must report the
resolved root back to the user.

`filePath` values in the manifest are relative to the **WebDAV root**, not to
`baseUrl` — map them from their `/data/books/` segment onto `{root}` (see §5 of the
client task). Never concatenate `baseUrl + filePath` directly.

## 3. Device reads (pull)

### 3.1 Library

`GET {data}/file-manifest.json`

```json
{"version":1,"generatedAt":1735900000000,
 "books":{"<uuid>":{"folderName":"Title-<uuid>","filePath":"/readany/data/books/…",
                    "coverPath":"…","fileSize":1234567,"updatedAt":1735900000000}}}
```

Rules:
- `book.id` = trailing 36 chars of `folderName` (UUID v4, preceded by `-`).
- Download via `filePath`; skip when the local copy's size matches `fileSize`.
- Ignore entries without a `.epub` `filePath` (this firmware reads EPUB only).
- **A real library is large.** The reference account has 441 books ≈ 110 KB of
  manifest. The manifest is therefore streamed to SD and read back in pages; it is
  never held in RAM and never fetched through a fixed 32 KB buffer.

### 3.2 Progress

1. `GET {sync}/index.json` → `{"devices":{"<id>":{"path":"…","timestamp":…}}}`
2. For every device id except our own: `GET {sync}/device-<id>.json`
3. Within `tables.books.records[]`, keep the record whose `id` matches a book we
   have, and take the one with the greatest `progress_updated_at`
   (fall back to `updated_at` when absent).

```json
{"deviceId":"device-a","timestamp":1735900000000,"since":0,
 "tables":{"books":{"records":[
   {"id":"<uuid>","progress":0.4867,"current_cfi":"epubcfi(/6/18!/4/6)",
    "progress_updated_at":1735900000000,"updated_at":1735900000000}],
  "deletedIds":[],"deletedTimestamps":{}}}}
```

Apply: `progress` (0..1) → open at that fraction. `current_cfi` may be absent or
empty; the device MUST NOT require it.

## 4. Device writes (push)

`PUT {sync}/device-{deviceId}.json`, whole file, overwrite:

```json
{"deviceId":"x3-a0b1c2d3e4f5",
 "timestamp":1735900123456,
 "since":0,
 "tables":{"books":{"records":[
   {"id":"<uuid>","progress":0.4867,
    "current_cfi":"epubcfi(/6/18!/4/6)",
    "progress_updated_at":1735900123456}],
  "deletedIds":[],"deletedTimestamps":{}}}}
```

Hard rules:

1. **Exactly four fields per record.** No `updated_at`, no metadata, no `file_path`.
   Omitting `updated_at` is what makes the app take its position-only UPDATE path.
2. **`progress_updated_at` must be strictly greater than the app's current value.**
   The app writes `MAX(progress_updated_at + 1, now)` on a real page turn, so compute
   `max(nowMs, peerProgressUpdatedAt + 1)`, using the value read from the peer file.
3. **Milliseconds.** `trustedtime::trustedNow()` returns seconds — multiply by 1000.
   Refuse to push when the clock is untrusted (0).
4. Only push ids obtained from the manifest, and only for books that exist in the app.
5. `current_cfi` may be `""` when the device has no CFI. The app will keep its own
   precise CFI (see §5.1). Never invent a malformed CFI.
6. One record per book per push, debounced. Never a whole-library blob.

## 5. App-side changes this contract depends on (workstream A)

### 5.1 Percentage-only position

In `reading-position-merge.ts`:
- `hasPosition` must accept a record whose `current_cfi` is **absent** (not merely a
  string), provided `progress` is a number.
- When the winning record has no `current_cfi`, the merge must not emit one, and the
  caller must preserve the stored value.

In `simple-sync.ts` position-only UPDATE:
- `current_cfi = COALESCE(?, current_cfi)` instead of `current_cfi = ?`.

Acceptance: a peer record `{id, progress, progress_updated_at}` with no
`current_cfi` moves `progress` and leaves `current_cfi` untouched.

### 5.2 Unchanged behaviour that must not regress

- Metadata merge (`updated_at`) still wins when strictly greater.
- Tombstones still break timestamp ties.
- A record with neither `updated_at` nor `progress_updated_at` never applies.

## 6. Ownership

| Workstream | Repo / path | May write |
|---|---|---|
| A — Codex | `~/Dev/readany-canonical-rebuild`, `packages/core/src/sync/**`, `packages/core/src/db/**` tests | those paths only |
| B — Claude | `crosspoint-wt-client`, new `src/readany/**` + `test/readany_protocol/**` | new files only |
| C — Lead | `crosspoint-reader`, build config, integration | everything else |

No agent commits. No agent runs package installs. One agent marks files it touched,
and the lead reviews the diff and runs the tests.
