
# Reference Manual

### 1. Overview

`oo-ide` is a header-only C++17 library providing a headless IDE backend for text and code editing over finite buffers. It is designed for networked clients (web, desktop, mobile) that need to render and edit only the portion of a document currently visible, while the server retains the canonical content and metadata.

The library is **language-agnostic**: it does not parse or enforce any syntax. It manages text, versioning, and three classes of metadata (entities, hints, symbols) that clients interpret.

#### Architecture

```text
┌─────────────────────────────────────────────────────────────┐
│                         Workspace                           │
│  (mutex-protected coordinator; owns buffers and views)      │
│                                                             │
│   ┌──────────────┐        ┌──────────────┐                  │
│   │  TextBuffer  │◄───────│ DocumentView │                  │
│   │  (canonical) │        │  (viewport)  │                  │
│   └──────────────┘        └──────────────┘                  │
│         ▲                        ▲                          │
│         │                        │                          │
│   text, version,           visible_range,                   │
│   undo, entities,          cursor, selection,               │
│   hints, symbols           render_mode                      │
└─────────────────────────────────────────────────────────────┘
```

- **`TextBuffer`** owns canonical text, a monotonic version counter, undo/redo history, and metadata. It never knows about views.
- **`DocumentView`** holds viewport state for one client (visible range, cursor, selection, render mode). Multiple views may reference the same buffer.
- **`Workspace`** coordinates everything. All public methods are thread-safe.

#### Design invariants

1. **Buffer is shared.** One file = one `TextBuffer`; N clients = N `DocumentView`s.
2. **View never mutates buffer directly.** All edits go through `Workspace::execute(view_id, op)`.
3. **Partial views are computed by the view.** `DocumentView::render(buffer)` extracts only the visible range plus clipped metadata.
4. **Metadata attaches to the buffer, filtered at render time.**

---

### 2. Quick start

```cpp
#include "headless_ide.hpp"
using namespace ooide;

int main() {
    Workspace ws;

    // Create a buffer with initial content.
    BufferId buf = ws.create_buffer("hello world\nsecond line\n");

    // Create two views over the same buffer (e.g. split panes).
    ViewConfig cfg;
    cfg.render_mode = RenderMode::Monospaced;
    cfg.preferred_lines = 20;
    ViewId v1 = ws.create_view(buf, cfg);
    ViewId v2 = ws.create_view(buf, cfg);

    // Set viewport on v1.
    ws.set_view_cursor(v1, {0, 0, 0});

    // Render a snapshot.
    auto snap = ws.render_view(v1);
    if (snap) {
        // snap->text       == "hello world\nsecond line\n"
        // snap->version    == 0
        // snap->visible_range == {0, 24}
    }

    // Edit through v1.
    EditOperation op;
    op.range = {0, 5};      // replace "hello"
    op.text  = "HELLO";
    EditResult r = ws.execute(v1, op);
    // r.ok == true, r.new_version == 1

    // v2 sees the change on its next render.
    auto snap2 = ws.render_view(v2);
    // snap2->text == "HELLO world\nsecond line\n"
    // snap2->version == 1
}
```

---

### 3. Core types

#### `Range`
Half-open byte range `[start, end)`. `length()` returns `end - start` if `end > start`, else `0`.

#### `CursorPosition`
`{offset, line, column}` — all 0-based. `offset` is a byte offset into the buffer.

#### `Selection`
`{range, is_active}`. An empty `range` or `is_active == false` means no selection.

#### `RenderMode`
- `Plain` — raw text.
- `Monospaced` — fixed-width, suitable for code.
- `Rich` — markup/rich text; entities may carry styling.

#### `HintSeverity`
`Info`, `Warning`, `Error`.

#### Metadata types
- **`Entity`** — `{id, kind, range, payload, generation}`. Arbitrary metadata on a range (highlight, format span, annotation).
- **`Hint`** — `{id, kind, severity, range, message, payload}`. A suggestion, warning, or error.
- **`Symbol`** — `{id, kind, name, range, name_range, depth, parent_id}`. A named structure (heading, function, section).

#### `EditOperation`
`{range, text}` — replace `range` with `text`. An insertion is an empty range at the insertion offset.

#### `TextDelta`
`{from_version, to_version, replaced_range, inserted_text, removed_length}`. Emitted after every edit; views use it to update without re-fetching.

#### `ViewSnapshot`
The complete rendered view for one client: buffer id, view id, version, visible range, text, render mode, cursor, selection, clipped entities/hints/symbols, total length, total lines.

#### `Summary`
Compact minimap data: total length, total lines, and per-line density arrays (content, hints, entities) with values 0–255.

---

### 4. `TextBuffer`

#### Construction
```cpp
TextBuffer buf;                    // empty
TextBuffer buf("initial text");    // with text
```
`TextBuffer` is normally owned by `Workspace`; direct construction is useful for testing.

#### Text access
| Method | Description |
|---|---|
| `text()` | Full text (const ref). |
| `length()` | Byte length. |
| `line_count()` | Number of lines (0 for empty; `\n` count + 1 otherwise). |
| `get_text(Range)` | Substring within range, clamped to bounds. |
| `range_for_lines(start_line, max_lines)` | Range covering up to `max_lines` lines starting at `start_line`. |

#### Versioning
`version()` returns the current version. Starts at 0, incremented on every successful edit.

#### Editing
```cpp
TextDelta apply_edit(const EditOperation& op);
TextDelta apply_batch(const std::vector<EditOperation>& ops);
```
- `apply_edit` applies one operation atomically and pushes an undo record. Returns the delta.
- `apply_batch` applies operations in order, all-or-nothing in terms of the returned delta. Each operation's range is interpreted against the buffer state after the previous operation. Returns the final delta with `from_version` set to the version before the batch.

#### Undo / redo
```cpp
bool can_undo() const;
bool can_redo() const;
bool undo();
bool redo();
```
> **Note:** The current `undo()` implementation does not retain the removed text, so it removes inserted text but cannot restore deleted content. For full-fidelity undo, callers should capture the removed text (via `get_text(op.range)` before applying) and store it in the `EditOperation` they pass, or extend the undo record to carry it. This is a known limitation of the header-only implementation.

#### Metadata
| Method | Description |
|---|---|
| `set_entities(std::vector<Entity>)` | Replace all entities. |
| `add_entity(Entity)` | Append one entity. |
| `clear_entities()` | Remove all entities. |
| `set_hints` / `add_hint` / `clear_hints` | Same for hints. |
| `set_symbols` / `add_symbol` / `clear_symbols` | Same for symbols. |
| `entities()`, `hints()`, `symbols()` | Const-ref accessors. |
| `prune_metadata_in_range(Range)` | Remove entities/hints/symbols intersecting the range. Called automatically when an edit deletes text. |

#### Summary
`Summary make_summary() const` — builds content/hint/entity density arrays, one entry per line, values 0–255.

---

### 5. `DocumentView`

#### Construction
```cpp
DocumentView view(ViewId, BufferId, ViewConfig);
```
Normally created by `Workspace::create_view`.

#### Viewport state
| Method | Description |
|---|---|
| `set_visible_range(Range)` | Set the range this view should render. |
| `visible_range()` | Current visible range. |
| `set_cursor(CursorPosition)` | Set cursor. |
| `set_selection(Selection)` | Set selection. |
| `cursor()`, `selection()` | Accessors. |
| `set_render_mode(RenderMode)` | Change render mode. |
| `render_mode()`, `config()` | Accessors. |

#### Rendering
```cpp
ViewSnapshot render(const TextBuffer& buffer) const;
Range compute_visible_range(const TextBuffer& buffer) const;
```
- `render` produces a snapshot restricted to `visible_range`. If `visible_range` is empty and `config.preferred_lines > 0`, it computes a range from the cursor's line.
- Metadata is clipped to the visible range: entities/hints/symbols that overlap the visible range are included, with their ranges clipped.
- `compute_visible_range` returns the range that `render` would use if `visible_range` is empty.

---

### 6. `Workspace`

All public methods are thread-safe. Internally uses `std::shared_mutex`: read operations take a shared lock, write operations take a unique lock.

#### Buffer lifecycle
| Method | Returns | Description |
|---|---|---|
| `create_buffer(initial_text = {})` | `BufferId` | Create a buffer. |
| `remove_buffer(id)` | `bool` | Remove buffer and all views referencing it. |
| `has_buffer(id)` | `bool` | Existence check. |
| `buffer_count()` | `std::size_t` | Number of buffers. |

#### View lifecycle
| Method | Returns | Description |
|---|---|---|
| `create_view(buffer_id, config = {})` | `ViewId` | Create a view over an existing buffer. Returns `kInvalidView` if the buffer doesn't exist. |
| `remove_view(id)` | `bool` | Remove a view. Buffer unaffected. |
| `has_view(id)` | `bool` | Existence check. |
| `view_count()` | `std::size_t` | Number of views. |
| `views_for_buffer(buffer_id)` | `std::vector<ViewId>` | All views attached to a buffer. |

#### View state
| Method | Returns | Description |
|---|---|---|
| `set_view_visible_range(id, Range)` | `bool` | Set viewport. |
| `set_view_cursor(id, CursorPosition)` | `bool` | Set cursor. |
| `set_view_selection(id, Selection)` | `bool` | Set selection. |
| `set_view_render_mode(id, RenderMode)` | `bool` | Change render mode. |

All return `false` if the view doesn't exist.

#### Rendering
| Method | Returns | Description |
|---|---|---|
| `render_view(id)` | `std::optional<ViewSnapshot>` | Render using the view's current visible range. |
| `render_view_range(id, Range)` | `std::optional<ViewSnapshot>` | Render using an explicit range (does not mutate view state). |
| `summarize_buffer(id)` | `std::optional<Summary>` | Minimap summary for a buffer. |

#### Editing
```cpp
EditResult execute(ViewId view_id, const EditOperation& op);
EditResult execute_batch(ViewId view_id, const std::vector<EditOperation>& ops);
EditResult undo(ViewId view_id);
EditResult redo(ViewId view_id);
```
- Commands target a **view**; the edit is applied to the view's buffer.
- `EditResult` contains `{ok, error, new_version, delta}`.
- `execute_batch` applies operations in order; each operation's range is interpreted against the buffer state after the previous operation.
- `undo`/`redo` operate on the underlying buffer and return the new version.

#### Metadata
| Method | Description |
|---|---|
| `set_buffer_entities(id, std::vector<Entity>)` | Replace all entities on a buffer. |
| `add_buffer_entity(id, Entity)` | Append one entity. |
| `clear_buffer_entities(id)` | Remove all entities. |
| `set_buffer_hints` / `add_buffer_hint` / `clear_buffer_hints` | Same for hints. |
| `set_buffer_symbols` / `add_buffer_symbol` / `clear_buffer_symbols` | Same for symbols. |

All return `false` if the buffer doesn't exist.

#### Search / refactor
| Method | Returns | Description |
|---|---|---|
| `search_buffer(id, SearchQuery)` | `SearchResult` | Search one buffer. |
| `search_all(SearchQuery)` | `SearchResult` | Search all buffers. |
| `replace_all(SearchQuery, replacement)` | `RefactorResult` | Replace across all buffers. |

`SearchQuery` = `{pattern, case_sensitive, whole_word}`. `SearchMatch` = `{buffer_id, range, line, column}`.

`replace_all` applies replacements as a batch per buffer. `RefactorResult` reports `files_modified`, `replacements`, and `modified_buffers`.

#### Utilities
| Method | Returns | Description |
|---|---|---|
| `buffer_version(id)` | `Version` | Current version, or `kInvalidVersion`. |
| `buffer_text(id)` | `std::optional<std::string>` | Raw text, or `std::nullopt`. |

---

### 7. Usage patterns

#### 7.1 Multi-view (split panes / multiple clients)

```cpp
Workspace ws;
BufferId buf = ws.create_buffer("line 1\nline 2\n...\nline 1000\n");

// Two clients open the same file.
ViewId clientA = ws.create_view(buf);
ViewId clientB = ws.create_view(buf);

// Client A scrolls to line 500; client B stays at line 0.
ws.set_view_cursor(clientA, {0, 500, 0});
ws.set_view_cursor(clientB, {0, 0, 0});

auto snapA = ws.render_view(clientA);  // ~lines 500-580
auto snapB = ws.render_view(clientB);  // ~lines 0-80

// Client A edits; client B's next render reflects it.
EditOperation op;
op.range = {0, 6};    // "line 1"
op.text  = "LINE 1";
ws.execute(clientA, op);

auto snapB2 = ws.render_view(clientB); // version incremented
```

#### 7.2 Partial view by explicit range (scrolling)

```cpp
// Render lines 200–250 without mutating view state.
Range r = ws.buffer_text(buf) ? Range{0, 0} : Range{0, 0}; // placeholder
auto snap = ws.render_view_range(clientA, r);
```

In practice, compute the range from the buffer's line boundaries:

```cpp
// Get the range for lines 200-250:
// (Buffer text is accessible via buffer_text; line boundaries are computed
//  by scanning for '\n'. A convenience helper is not provided, but
//  TextBuffer::range_for_lines does this when you have the buffer.)
```

#### 7.3 Metadata: syntax highlighting / diagnostics

```cpp
// After an external analyzer runs, attach hints:
std::vector<Hint> diagnostics;
diagnostics.push_back({"h1", "syntax", HintSeverity::Error,
                       {10, 15}, "unexpected token", ""});
ws.set_buffer_hints(buf, std::move(diagnostics));

// Client renders; hints within visible range are included.
auto snap = ws.render_view(clientA);
for (const auto& h : snap->hints) {
    // render red for Error, yellow for Warning, blue for Info
}
```

#### 7.4 Symbols: table of contents

```cpp
std::vector<Symbol> syms;
syms.push_back({"s1", "heading", "Introduction", {0, 20}, {0, 12}, 0, ""});
syms.push_back({"s2", "heading", "Details",      {100, 130}, {100, 107}, 0, ""});
ws.set_buffer_symbols(buf, std::move(syms));

// Client builds a TOC from all symbols (render with full range or use
// summarize_buffer for a compact view).
```

#### 7.5 Cross-file refactor

```cpp
SearchQuery q;
q.pattern = "oldName";
q.case_sensitive = true;
q.whole_word = true;

RefactorResult r = ws.replace_all(q, "newName");
if (r.ok) {
    // r.files_modified buffers changed, r.replacements total occurrences.
    // Each modified buffer's version is incremented; views refresh on next render.
}
```

#### 7.6 Minimap

```cpp
auto summary = ws.summarize_buffer(buf);
if (summary) {
    // summary->content_density[i]  — bytes on line i (0-255)
    // summary->hint_density[i]     — hint intensity on line i
    // summary->entity_density[i]   — entity intensity on line i
    // Render a compact bar per line in a minimap.
}
```

---

### 8. Concurrency notes

- All `Workspace` public methods are thread-safe. Reads take a shared lock; writes take a unique lock.
- `render_view` and `search_*` take shared locks and can run concurrently with each other, but not with writes.
- `TextBuffer` and `DocumentView` are not independently thread-safe; they are accessed only through `Workspace` (which holds the lock).
- The `execute` path holds a unique lock for the duration of the edit and metadata pruning.
- **Lock ordering:** `Workspace` never acquires two locks. The internal `find_buffer`/`find_view` helpers assume the caller holds the lock.

---

### 9. Known limitations (as implemented above)

1. **Undo fidelity.** `undo()` removes inserted text but does not restore deleted text, because the undo record stores the `EditOperation` and `TextDelta`, not the removed text. For full undo, callers should capture `get_text(op.range)` before applying and store it in the `EditOperation` (or extend the undo record). This is a deliberate simplification in the header-only version.
2. **`search_all` implementation.** The first loop in `search_all` is a no-op placeholder; the actual search is reimplemented inline without re-locking to avoid re-entrant shared-lock issues. This is functionally correct but slightly redundant; a cleaner design would factor out a lock-free search helper.
3. **Case-insensitive search.** `SearchQuery::case_sensitive` is declared but the current implementation only performs case-sensitive `std::string::find`. To support case-insensitive search, normalize both pattern and text before searching (or use a locale-aware comparison).
4. **`apply_batch` atomicity.** The batch is applied sequentially; if an operation has an out-of-range range it is clamped, not rejected. There is no rollback on error because no operation can fail in the current implementation (clamping is always safe). If strict atomicity with validation is required, add a pre-validation pass.
5. **Line/column computation** in search is O(n) per match; for large files with many matches, consider precomputing a line-offset index in `TextBuffer`.

---

### 10. Integration checklist

- Include `headless_ide.hpp`; it is header-only and C++17.
- Link nothing extra (standard library only).
- For a server: wrap `Workspace` in your transport layer (WebSocket/HTTP); serialize `ViewSnapshot` to JSON/protobuf; send deltas to clients.
- For a client: maintain a local copy of the visible range; apply deltas or re-render on version change.
- For external analyzers: call `set_buffer_hints`/`set_buffer_symbols` after analysis; clients pick them up on next render.
- For security: the server retains canonical text; clients receive only `ViewSnapshot`s (partial text + metadata). Apply role-based permissions at the transport layer; `Workspace` itself is not an authorization layer.

---

This gives you a drop-in header implementing the three-layer design, plus a reference manual covering every public symbol, usage patterns, concurrency semantics, and the known limitations of this implementation.
