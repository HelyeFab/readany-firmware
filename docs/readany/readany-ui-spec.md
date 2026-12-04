# ReadAny X3 UI spec (frozen for the parallel build)

Device: Xteink X3 — 792×528 landscape, 1-bit e-ink, buttons only (no touch).
Language: **English**.
Reference: ReadAny desktop app (`packages/app`), mapped to monochrome.

## 1. Design tokens

ReadAny's palette is already near-monochrome (`--background` 0.99 L, `--foreground`
0.14 L, chroma ≈0.004). Mapped to 1-bit e-ink:

| Role | ReadAny | On device |
|---|---|---|
| Background | `--background` | white (paper) |
| Body text | `--foreground` | black |
| Panel / card fill | `--card` | white, hairline border |
| Muted label | `--muted-foreground` | small font, not grey dithering |
| Border / rule | `--border` | 1 px black rule |
| Radius | 10 px | existing `ThemeMetrics` radius |

Rules:
- **No dithering for text.** Secondary information is expressed by font size and
  position, never by a dithered grey that ruins legibility on e-ink.
- No filled black panels except a single selected rail row and the primary button.
- Reuse the active `UITheme` metrics; do not hardcode radii or insets.

## 2. Screen geometry — 528×792 PORTRAIT

The X3 panel is physically 792×528, but the firmware runs **Portrait: 528 wide ×
792 tall**. Everything below is in that frame. A layout built against 792×528
looks correct in a sketch and wrong on the device: the tab bar lands mid-screen
and 300 px of dead space sits beneath it. Measure with
`renderer.getScreenWidth()/getScreenHeight()`, never with a constant.

```
margin: 16 px on every side
header:  y  8..36    title left, count right
hero:    y 40..136   headline left, 72x96 art right
card:    y 140..234  rounded 10px
recent:  y 242..360  label, then 4 covers 72x96
tabs:    y getScreenHeight() - 80   (above the 40 px hint band)
hints:   drawn by GUI.drawButtonHints in Portrait, bottom 40 px
```

## 3. Home screen — mobile layout (supersedes the rail)

The rail was the **desktop** app. The target is the **mobile** app: header,
hero headline, one continue-reading card, a recent row, bottom tabs.

```
Library                              441 books
What will you read next?
┌────────────────────────────────────────────────┐
│ [cover]  CONTINUE READING                      │
│          Part 8 Introduction to relational…    │
│          ▓▓▓░░░░░░░░░░░░░░░░░░░░░░  9%         │
└────────────────────────────────────────────────┘
RECENTLY READ
┌─────┐ ┌─────┐ ┌─────┐ ┌─────┐
│cover│ │cover│ │cover│ │cover│
└─────┘ └─────┘ └─────┘ └─────┘
Library      Notes       Sync       Settings
```

Geometry (528×792 portrait):

```
header    y  8..36    "Library" bold left; "N books" small right
hero      y 40..136   "What will you read next?" bold, vertically centred;
                      72x96 1-bit art at the right margin
card      y 140..234  rounded 10px, 1px border; cover 60x80; label caps
recent    y 242..360  "RECENTLY READ" label, then 4 covers 72x96, 8px gap
tabs      y screenHeight-80   three tabs, active inverted
hints     bottom 40 px, GUI.drawButtonHints
```

Rules:
- The hero art is an embedded 72x96 1-bit silhouette (`src/readany/HeroArt.h`),
  **thresholded, never dithered** — dithering dissolves it at this size.
  `GfxRenderer::drawImage` cannot rotate its bits, so draw it per-pixel.
- `CONTINUE READING` is the primary target: it opens the last book at its saved
  position. It is always present; with no history it reads `Start reading` and
  opens `Library`.
- `RECENTLY READ` shows up to 4 books with a two-line title; it scrolls with
  Left/Right, and Enter opens the focused cover.
- Bottom tabs are `Library`, `Notes`, `Sync`, `Settings`. `Web` and `AI` from the
  app have no device-side equivalent; `Me` becomes `Settings`. Active tab is drawn
  inverted (white on black), which is the only place in the UI that inverts.
- Up/Down moves between sections (hero → card → recent → tabs); Left/Right moves
  within the recent row or the tab bar.
- Progress renders as a whole percent; `new` when the book was never opened.

## 4. Sync screen (replaces File Transfer)

Mirrors ReadAny's `WebDAV Sync` page, reduced to what a button device can act on.

Header `Sync`; right-aligned action `Sync now`.

**Status card** (top, because "did it sync" is the whole question):
```
Last sync     2 minutes ago · direction: upload
              4 books · 1 position uploaded
```
- `never synced` before the first exchange; `syncing…` while running.
- Failure strings: `connection failed`, `auth failed`, `clock not ready`,
  `server unreachable`, `server has no ReadAny folder`.
- Direction is `upload`, `download`, or `none` for the last exchange.

**Connection rows** (read-only labels, mirroring your page's Connection Settings):
```
Server          xsparkle.org/remote.php/dav/files/he1ye
Account         he1ye
Remote folder   ReadAny
Insecure HTTP   off
```
- `Remote folder` is **required** and defaults to `ReadAny`; nested paths allowed.
  The resolved root must be shown, because a wrong root returns 404 and is
  otherwise indistinguishable from an unconfigured server.
- Actions: `Sync now`, `Test connection`, `Change server`.

**Config form** (`Change server`): `Server URL`, `Username`, `Password` (masked,
via `KeyboardEntryActivity`), `Remote folder`, `Allow insecure HTTP` toggle, then
`Save`. Back discards the draft. Saves through `ReadAnyConfig::save()`, which
creates `/.readany` first.

**Deliberately absent** (present in your app, not portable or too dangerous here):
`S3`/`LAN` sync methods, `Full Upload` / `Full Download`, `Reset Sync Data`,
`Export`/`Import Sync configuration`, `Auto Sync` interval. Auto-sync on the
device is replaced by "sync on sleep" and "sync when a book opens".

## 4a. Settings page (your `Me` tab)

Device `Settings` maps only the portable rows: `General`, `Fonts`, `Sync`,
`Clear cache`. `AI Configuration`, `Text-to-Speech` and `Translation` have no
device-side equivalent (no mic, no speaker, no model) and are omitted, not stubbed.
Stats (`Total Time`, `Read`, `Streak`, heatmap) are read-only on the server today;
treat them as a later, server-fed screen.

## 5. Strings (exact, English)

`ReadAny`, `Library`, `All books`, `Uncategorized`, `Tags`, `Browse files`,
`Sync`, `Settings`, `Sync now`, `Change server`, `Server`, `Account`, `Device`,
`Status`, `never synced`, `syncing…`, `not synced`, `offline`,
`Set up your ReadAny server`, `connection failed`, `auth failed`,
`clock not ready`, `server unreachable`.

Add them through the existing i18n mechanism; do not hardcode user-facing
English inside drawing code.

## 6. Boundaries

- Do not modify `src/readany/` (the client module) — read it, call it.
- Do not modify another track's files; the orchestrator wires the rail entries.
- No new dependencies, no `std::vector` growth in draw paths, no allocation
  inside `draw()`.
- Anything drawn must survive `GfxRenderer`'s partial refresh: no full-screen
  clears inside a card draw.
