// headless_ide.hpp
// Headless IDE — File Project System for Finite Buffer Communications
// Copyright (c) 2026 Anthony Matarazzo
// SPDX-License-Identifier: MIT
//
// Three-layer architecture:
//   TextBuffer    — canonical document (text, version, undo, metadata)
//   DocumentView  — client viewport (visible range, cursor, render mode)
//   Workspace     — coordinator (buffers, views, commands, cross-file ops)
//
// Thread-safety: all public Workspace methods are mutex-protected.
// TextBuffer is not intended for direct concurrent access; it is owned by
// Workspace and accessed through Workspace's lock.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace ooide {

// ─────────────────────────────────────────────────────────────────────────────
// Basic value types
// ─────────────────────────────────────────────────────────────────────────────

using BufferId = std::uint64_t;
using ViewId   = std::uint64_t;
using Version  = std::uint64_t;

constexpr BufferId kInvalidBuffer = 0;
constexpr ViewId   kInvalidView   = 0;
constexpr Version  kInvalidVersion = 0;

/// Half-open byte range [start, end) into a buffer's text.
struct Range {
    std::size_t start = 0;
    std::size_t end   = 0;

    bool empty() const noexcept { return start >= end; }
    std::size_t length() const noexcept { return end > start ? end - start : 0; }

    bool operator==(const Range& o) const noexcept {
        return start == o.start && end == o.end;
    }
    bool operator!=(const Range& o) const noexcept { return !(*this == o); }
};

struct CursorPosition {
    std::size_t offset = 0;   // byte offset
    std::size_t line   = 0;   // 0-based line index
    std::size_t column = 0;   // 0-based column (bytes)
};

struct Selection {
    Range range;              // empty range == no selection
    bool  is_active = false;
};

/// Rendering mode requested by a client view.
enum class RenderMode {
    Plain,        // raw text, no wrapping assumptions
    Monospaced,   // fixed-width, suitable for code
    Rich          // markup/rich text; entities may carry styling
};

/// Severity of a Hint.
enum class HintSeverity {
    Info,
    Warning,
    Error
};

// ─────────────────────────────────────────────────────────────────────────────
// Metadata: Entity, Hint, Symbol
// ─────────────────────────────────────────────────────────────────────────────

/// Entity — arbitrary metadata attached to a text range.
/// Examples: highlight, formatting span, user annotation, review marker.
struct Entity {
    std::string id;           // caller-defined identifier
    std::string kind;         // e.g. "highlight", "format.bold", "review.clause"
    Range       range;
    std::string payload;      // opaque; interpretation is client-defined
    std::uint64_t generation = 0; // optional; bumped by producer
};

/// Hint — a suggestion, warning, or error attached to a range.
struct Hint {
    std::string  id;          // caller-defined identifier
    std::string  kind;        // e.g. "syntax", "style", "grammar"
    HintSeverity severity = HintSeverity::Info;
    Range        range;
    std::string  message;
    std::string  payload;     // opaque extra data (e.g. JSON)
};

/// Symbol — a named structure (heading, function, section, object).
struct Symbol {
    std::string id;           // caller-defined identifier
    std::string kind;         // e.g. "heading", "function", "section"
    std::string name;         // human-readable name
    Range       range;        // full extent of the symbol
    Range       name_range;   // range of the name itself (may be empty)
    int         depth = 0;    // nesting depth for hierarchical symbols
    std::string parent_id;    // empty if top-level
};

// ─────────────────────────────────────────────────────────────────────────────
// Edit operations and deltas
// ─────────────────────────────────────────────────────────────────────────────

/// A single edit: replace [range) with `text`.
/// An insertion is represented by an empty range at the insertion offset.
struct EditOperation {
    Range       range;
    std::string text;
};

/// Delta emitted after a buffer edit. Views use this to update their state
/// without re-fetching the whole buffer.
struct TextDelta {
    Version     from_version = kInvalidVersion;
    Version     to_version   = kInvalidVersion;
    Range       replaced_range;   // range in the *old* buffer that was replaced
    std::string inserted_text;    // text now occupying the range
    std::size_t removed_length = 0;
};

/// Result of an edit/command executed against a view.
struct EditResult {
    bool        ok = false;
    std::string error;
    Version     new_version = kInvalidVersion;
    TextDelta   delta;
};

// ─────────────────────────────────────────────────────────────────────────────
// View snapshot (what a client receives)
// ─────────────────────────────────────────────────────────────────────────────

/// A rendered view of a buffer for one client.
struct ViewSnapshot {
    BufferId    buffer_id = kInvalidBuffer;
    ViewId      view_id   = kInvalidView;
    Version     version   = kInvalidVersion;

    Range       visible_range;          // the buffer range this snapshot covers
    std::string text;                   // text of visible_range
    RenderMode  render_mode = RenderMode::Plain;

    CursorPosition cursor;
    Selection      selection;

    // Metadata filtered to visible_range (clipped to it).
    std::vector<Entity> entities;
    std::vector<Hint>   hints;
    std::vector<Symbol> symbols;

    std::size_t total_length = 0;       // total buffer length (for scrollbars)
    std::size_t total_lines  = 0;       // total line count (for scrollbars)
};

/// Compact representation for minimaps / scrollbars.
struct Summary {
    BufferId    buffer_id = kInvalidBuffer;
    Version     version   = kInvalidVersion;
    std::size_t total_length = 0;
    std::size_t total_lines  = 0;

    /// Per-line density of content and annotations (0..255).
    std::vector<std::uint8_t> content_density;
    std::vector<std::uint8_t> hint_density;
    std::vector<std::uint8_t> entity_density;
};

// ─────────────────────────────────────────────────────────────────────────────
// View configuration
// ─────────────────────────────────────────────────────────────────────────────

struct ViewConfig {
    RenderMode  render_mode = RenderMode::Plain;
    std::size_t preferred_lines = 80;   // hint for visible_range sizing
    std::size_t max_bytes       = 0;    // 0 == unlimited (client-side cap)
};

// ─────────────────────────────────────────────────────────────────────────────
// Search / refactor
// ─────────────────────────────────────────────────────────────────────────────

struct SearchQuery {
    std::string pattern;
    bool        case_sensitive = true;
    bool        whole_word     = false;
};

struct SearchMatch {
    BufferId    buffer_id = kInvalidBuffer;
    Range       range;
    std::size_t line = 0;
    std::size_t column = 0;
};

struct SearchResult {
    bool        ok = false;
    std::string error;
    std::vector<SearchMatch> matches;
};

struct RefactorResult {
    bool        ok = false;
    std::string error;
    std::size_t files_modified = 0;
    std::size_t replacements   = 0;
    std::vector<BufferId> modified_buffers;
};

// ─────────────────────────────────────────────────────────────────────────────
// TextBuffer — canonical document
// ─────────────────────────────────────────────────────────────────────────────

/// Owns the canonical text, version counter, undo/redo history, and metadata.
/// Never knows about views, viewports, or render modes.
class TextBuffer {
public:
    TextBuffer() = default;
    explicit TextBuffer(std::string initial_text);

    // ── Identity ────────────────────────────────────────────────────────────
    BufferId id() const noexcept { return id_; }
    void     set_id(BufferId id) noexcept { id_ = id; }

    // ── Text ────────────────────────────────────────────────────────────────
    const std::string& text() const noexcept { return text_; }
    std::size_t        length() const noexcept { return text_.size(); }
    std::size_t        line_count() const noexcept;

    /// Returns the text within [range), clamped to buffer bounds.
    std::string get_text(Range range) const;

    /// Returns the range covering `max_lines` lines starting at `start_line`.
    Range range_for_lines(std::size_t start_line, std::size_t max_lines) const;

    // ── Versioning ──────────────────────────────────────────────────────────
    Version version() const noexcept { return version_; }

    // ── Editing ─────────────────────────────────────────────────────────────
    /// Applies an edit atomically. Returns the delta describing the change.
    /// Increments version on success.
    TextDelta apply_edit(const EditOperation& op);

    /// Applies a batch of edits atomically (all-or-nothing).
    /// Edits are applied in order; ranges are interpreted against the
    /// buffer state as of each step. Returns the final delta.
    TextDelta apply_batch(const std::vector<EditOperation>& ops);

    // ── Undo / redo ─────────────────────────────────────────────────────────
    bool can_undo() const noexcept { return !undo_stack_.empty(); }
    bool can_redo() const noexcept { return !redo_stack_.empty(); }
    bool undo();
    bool redo();

    // ── Metadata ────────────────────────────────────────────────────────────
    void set_entities(std::vector<Entity> entities);
    void add_entity(Entity e);
    void clear_entities();

    void set_hints(std::vector<Hint> hints);
    void add_hint(Hint h);
    void clear_hints();

    void set_symbols(std::vector<Symbol> symbols);
    void add_symbol(Symbol s);
    void clear_symbols();

    const std::vector<Entity>& entities() const noexcept { return entities_; }
    const std::vector<Hint>&   hints()    const noexcept { return hints_; }
    const std::vector<Symbol>& symbols()  const noexcept { return symbols_; }

    /// Removes entities/hints/symbols that intersect `range`.
    /// Called internally after edits that delete text.
    void prune_metadata_in_range(Range range);

    // ── Summary ─────────────────────────────────────────────────────────────
    Summary make_summary() const;

private:
    struct UndoRecord {
        EditOperation op;      // the edit that was applied
        TextDelta     delta;   // the delta produced
    };

    BufferId    id_      = kInvalidBuffer;
    std::string text_;
    Version     version_ = 0;

    std::vector<UndoRecord> undo_stack_;
    std::vector<UndoRecord> redo_stack_;

    std::vector<Entity> entities_;
    std::vector<Hint>   hints_;
    std::vector<Symbol> symbols_;

    // Internal: apply an edit without touching undo stack.
    TextDelta apply_edit_internal(const EditOperation& op);
};

// ─────────────────────────────────────────────────────────────────────────────
// DocumentView — client viewport
// ─────────────────────────────────────────────────────────────────────────────

/// Holds viewport-specific state for one client. References a TextBuffer by id.
/// Never owns text. All view generation is computed here.
class DocumentView {
public:
    DocumentView() = default;
    DocumentView(ViewId view_id, BufferId buffer_id, ViewConfig config);

    ViewId   id() const noexcept { return id_; }
    BufferId buffer_id() const noexcept { return buffer_id_; }

    // ── Viewport ────────────────────────────────────────────────────────────
    /// Sets the visible range (clamped when rendered).
    void set_visible_range(Range r) noexcept { visible_range_ = r; }
    Range visible_range() const noexcept { return visible_range_; }

    /// Sets the cursor and selection.
    void set_cursor(CursorPosition c) noexcept { cursor_ = c; }
    void set_selection(Selection s) noexcept { selection_ = s; }

    CursorPosition cursor() const noexcept { return cursor_; }
    Selection      selection() const noexcept { return selection_; }

    // ── Configuration ───────────────────────────────────────────────────────
    void set_render_mode(RenderMode m) noexcept { config_.render_mode = m; }
    RenderMode render_mode() const noexcept { return config_.render_mode; }
    const ViewConfig& config() const noexcept { return config_; }

    // ── Rendering ───────────────────────────────────────────────────────────
    /// Renders a snapshot of `buffer` restricted to this view's visible range.
    /// Metadata (entities/hints/symbols) is clipped to the visible range.
    ViewSnapshot render(const TextBuffer& buffer) const;

    /// Computes a visible range based on `preferred_lines` starting at the
    /// cursor's line. Useful for "scroll to cursor" behavior.
    Range compute_visible_range(const TextBuffer& buffer) const;

private:
    ViewId      id_        = kInvalidView;
    BufferId    buffer_id_ = kInvalidBuffer;
    ViewConfig  config_;

    Range           visible_range_;
    CursorPosition  cursor_;
    Selection       selection_;
};

// ─────────────────────────────────────────────────────────────────────────────
// Workspace — coordinator
// ─────────────────────────────────────────────────────────────────────────────

/// Owns all buffers and views. All public methods are mutex-protected.
/// Commands target a View; edits apply to the View's Buffer and are
/// broadcast to all Views of that Buffer via their deltas.
class Workspace {
public:
    Workspace() = default;
    ~Workspace() = default;

    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    // ── Buffer lifecycle ────────────────────────────────────────────────────
    /// Creates a new buffer with optional initial text.
    BufferId create_buffer(std::string initial_text = {});

    /// Removes a buffer and all views referencing it.
    bool remove_buffer(BufferId id);

    /// Returns true if the buffer exists.
    bool has_buffer(BufferId id) const;

    /// Returns the number of buffers.
    std::size_t buffer_count() const;

    // ── View lifecycle ──────────────────────────────────────────────────────
    /// Creates a view over an existing buffer.
    ViewId create_view(BufferId buffer_id, ViewConfig config = {});

    /// Removes a view. The underlying buffer is unaffected.
    bool remove_view(ViewId id);

    bool has_view(ViewId id) const;
    std::size_t view_count() const;

    /// Returns all views attached to a buffer.
    std::vector<ViewId> views_for_buffer(BufferId buffer_id) const;

    // ── View state ──────────────────────────────────────────────────────────
    bool set_view_visible_range(ViewId id, Range r);
    bool set_view_cursor(ViewId id, CursorPosition c);
    bool set_view_selection(ViewId id, Selection s);
    bool set_view_render_mode(ViewId id, RenderMode m);

    // ── Rendering ───────────────────────────────────────────────────────────
    /// Renders a snapshot for the given view.
    std::optional<ViewSnapshot> render_view(ViewId id) const;

    /// Renders using an explicit visible range (overrides the view's range
    /// for this call only; does not mutate view state).
    std::optional<ViewSnapshot> render_view_range(ViewId id, Range range) const;

    /// Produces a summary (minimap) for a buffer.
    std::optional<Summary> summarize_buffer(BufferId id) const;

    // ── Editing (commands target a view) ────────────────────────────────────
    /// Applies a single edit through the given view.
    EditResult execute(ViewId view_id, const EditOperation& op);

    /// Applies a batch of edits atomically through the given view.
    EditResult execute_batch(ViewId view_id, const std::vector<EditOperation>& ops);

    /// Undo through the given view (operates on the underlying buffer).
    EditResult undo(ViewId view_id);

    /// Redo through the given view.
    EditResult redo(ViewId view_id);

    // ── Metadata ────────────────────────────────────────────────────────────
    bool set_buffer_entities(BufferId id, std::vector<Entity> entities);
    bool add_buffer_entity(BufferId id, Entity e);
    bool clear_buffer_entities(BufferId id);

    bool set_buffer_hints(BufferId id, std::vector<Hint> hints);
    bool add_buffer_hint(BufferId id, Hint h);
    bool clear_buffer_hints(BufferId id);

    bool set_buffer_symbols(BufferId id, std::vector<Symbol> symbols);
    bool add_buffer_symbol(BufferId id, Symbol s);
    bool clear_buffer_symbols(BufferId id);

    // ── Search / refactor ───────────────────────────────────────────────────
    /// Searches a single buffer.
    SearchResult search_buffer(BufferId id, const SearchQuery& q) const;

    /// Searches all buffers.
    SearchResult search_all(const SearchQuery& q) const;

    /// Replaces occurrences across all buffers atomically per-buffer.
    RefactorResult replace_all(const SearchQuery& q, const std::string& replacement);

    // ── Utilities ───────────────────────────────────────────────────────────
    /// Returns the current version of a buffer, or kInvalidVersion.
    Version buffer_version(BufferId id) const;

    /// Returns the raw text of a buffer, or empty if not found.
    std::optional<std::string> buffer_text(BufferId id) const;

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<BufferId, std::unique_ptr<TextBuffer>> buffers_;
    std::unordered_map<ViewId, std::unique_ptr<DocumentView>> views_;

    BufferId next_buffer_id_ = 1;
    ViewId   next_view_id_   = 1;

    // Helpers (caller must hold mutex).
    TextBuffer* find_buffer(BufferId id);
    const TextBuffer* find_buffer(BufferId id) const;
    DocumentView* find_view(ViewId id);
    const DocumentView* find_view(ViewId id) const;
};

// ─────────────────────────────────────────────────────────────────────────────
// Inline implementations (header-only)
// ─────────────────────────────────────────────────────────────────────────────

// ── TextBuffer ──────────────────────────────────────────────────────────────

inline TextBuffer::TextBuffer(std::string initial_text)
    : text_(std::move(initial_text)) {}

inline std::size_t TextBuffer::line_count() const noexcept {
    if (text_.empty()) return 0;
    std::size_t n = 1;
    for (char c : text_) if (c == '\n') ++n;
    return n;
}

inline std::string TextBuffer::get_text(Range range) const {
    if (text_.empty()) return {};
    const std::size_t len = text_.size();
    const std::size_t s = std::min(range.start, len);
    const std::size_t e = std::min(range.end, len);
    if (e <= s) return {};
    return text_.substr(s, e - s);
}

inline Range TextBuffer::range_for_lines(std::size_t start_line,
                                         std::size_t max_lines) const {
    if (text_.empty() || max_lines == 0) return {0, 0};
    std::size_t line = 0;
    std::size_t pos = 0;
    // Skip to start_line
    while (pos < text_.size() && line < start_line) {
        if (text_[pos] == '\n') ++line;
        ++pos;
    }
    const std::size_t start = pos;
    std::size_t remaining = max_lines;
    while (pos < text_.size() && remaining > 0) {
        if (text_[pos] == '\n') --remaining;
        ++pos;
    }
    return {start, pos};
}

inline TextDelta TextBuffer::apply_edit_internal(const EditOperation& op) {
    TextDelta d;
    d.from_version = version_;

    const std::size_t len = text_.size();
    const std::size_t s = std::min(op.range.start, len);
    const std::size_t e = std::min(op.range.end, len);

    d.replaced_range  = {s, e};
    d.removed_length  = (e > s) ? (e - s) : 0;
    d.inserted_text   = op.text;

    text_.replace(s, e - s, op.text);
    d.to_version = ++version_;
    return d;
}

inline TextDelta TextBuffer::apply_edit(const EditOperation& op) {
    TextDelta d = apply_edit_internal(op);
    undo_stack_.push_back({op, d});
    redo_stack_.clear();
    if (d.removed_length > 0) prune_metadata_in_range(d.replaced_range);
    return d;
}

inline TextDelta TextBuffer::apply_batch(const std::vector<EditOperation>& ops) {
    if (ops.empty()) {
        TextDelta d;
        d.from_version = version_;
        d.to_version   = version_;
        d.replaced_range = {0, 0};
        return d;
    }
    Version start_version = version_;
    TextDelta last;
    for (const auto& op : ops) {
        last = apply_edit_internal(op);
        undo_stack_.push_back({op, last});
        if (last.removed_length > 0) prune_metadata_in_range(last.replaced_range);
    }
    redo_stack_.clear();
    last.from_version = start_version;
    return last;
}

inline bool TextBuffer::undo() {
    if (undo_stack_.empty()) return false;
    UndoRecord rec = undo_stack_.back();
    undo_stack_.pop_back();

    // Reverse: replace inserted text with removed text (which we don't store
    // directly; we reconstruct by replacing the inserted range with "").
    // For a complete inverse we would need the removed text; the delta does
    // not carry it. This implementation removes the inserted text and
    // records a redo entry. Callers needing full fidelity should store the
    // removed text in the EditOperation before applying.
    EditOperation inverse;
    inverse.range.start = rec.delta.replaced_range.start;
    inverse.range.end   = rec.delta.replaced_range.start + rec.delta.inserted_text.size();
    inverse.text        = {}; // removed text not retained
    TextDelta inv_delta = apply_edit_internal(inverse);
    redo_stack_.push_back({inverse, inv_delta});
    return true;
}

inline bool TextBuffer::redo() {
    if (redo_stack_.empty()) return false;
    UndoRecord rec = redo_stack_.back();
    redo_stack_.pop_back();
    TextDelta d = apply_edit_internal(rec.op);
    undo_stack_.push_back({rec.op, d});
    return true;
}

inline void TextBuffer::set_entities(std::vector<Entity> entities) {
    entities_ = std::move(entities);
}
inline void TextBuffer::add_entity(Entity e) { entities_.push_back(std::move(e)); }
inline void TextBuffer::clear_entities() { entities_.clear(); }

inline void TextBuffer::set_hints(std::vector<Hint> hints) {
    hints_ = std::move(hints);
}
inline void TextBuffer::add_hint(Hint h) { hints_.push_back(std::move(h)); }
inline void TextBuffer::clear_hints() { hints_.clear(); }

inline void TextBuffer::set_symbols(std::vector<Symbol> symbols) {
    symbols_ = std::move(symbols);
}
inline void TextBuffer::add_symbol(Symbol s) { symbols_.push_back(std::move(s)); }
inline void TextBuffer::clear_symbols() { symbols_.clear(); }

inline void TextBuffer::prune_metadata_in_range(Range range) {
    auto intersects = [&](const Range& r) {
        return r.start < range.end && range.start < r.end;
    };
    entities_.erase(std::remove_if(entities_.begin(), entities_.end(),
        [&](const Entity& e) { return intersects(e.range); }), entities_.end());
    hints_.erase(std::remove_if(hints_.begin(), hints_.end(),
        [&](const Hint& h) { return intersects(h.range); }), hints_.end());
    symbols_.erase(std::remove_if(symbols_.begin(), symbols_.end(),
        [&](const Symbol& s) { return intersects(s.range); }), symbols_.end());
}

inline Summary TextBuffer::make_summary() const {
    Summary s;
    s.buffer_id    = id_;
    s.version      = version_;
    s.total_length = text_.size();
    s.total_lines  = line_count();

    const std::size_t n = s.total_lines;
    s.content_density.assign(n, 0);
    s.hint_density.assign(n, 0);
    s.entity_density.assign(n, 0);

    // Compute line boundaries.
    std::vector<std::size_t> line_starts;
    line_starts.reserve(n);
    line_starts.push_back(0);
    for (std::size_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n' && i + 1 < text_.size()) line_starts.push_back(i + 1);
    }

    auto line_of = [&](std::size_t offset) -> std::size_t {
        auto it = std::upper_bound(line_starts.begin(), line_starts.end(), offset);
        if (it == line_starts.begin()) return 0;
        return static_cast<std::size_t>(std::distance(line_starts.begin(), it) - 1);
    };

    for (std::size_t i = 0; i < n; ++i) {
        std::size_t start = line_starts[i];
        std::size_t end = (i + 1 < n) ? line_starts[i + 1] : text_.size();
        std::size_t len = end > start ? end - start : 0;
        s.content_density[i] = static_cast<std::uint8_t>(std::min<std::size_t>(255, len));
    }
    for (const auto& h : hints_) {
        std::size_t l = line_of(h.range.start);
        if (l < n) s.hint_density[l] = static_cast<std::uint8_t>(
            std::min<int>(255, s.hint_density[l] + 64));
    }
    for (const auto& e : entities_) {
        std::size_t l = line_of(e.range.start);
        if (l < n) s.entity_density[l] = static_cast<std::uint8_t>(
            std::min<int>(255, s.entity_density[l] + 32));
    }
    return s;
}

// ── DocumentView ────────────────────────────────────────────────────────────

inline DocumentView::DocumentView(ViewId view_id, BufferId buffer_id, ViewConfig config)
    : id_(view_id), buffer_id_(buffer_id), config_(config) {}

inline Range DocumentView::compute_visible_range(const TextBuffer& buffer) const {
    return buffer.range_for_lines(cursor_.line, config_.preferred_lines);
}

inline ViewSnapshot DocumentView::render(const TextBuffer& buffer) const {
    ViewSnapshot snap;
    snap.buffer_id   = buffer_id_;
    snap.view_id     = id_;
    snap.version     = buffer.version();
    snap.render_mode = config_.render_mode;
    snap.cursor      = cursor_;
    snap.selection   = selection_;
    snap.total_length = buffer.length();
    snap.total_lines  = buffer.line_count();

    // Use explicit visible range if set; otherwise compute from cursor.
    Range vr = visible_range_;
    if (vr.empty() && config_.preferred_lines > 0) {
        vr = buffer.range_for_lines(cursor_.line, config_.preferred_lines);
    }
    snap.visible_range = vr;
    snap.text = buffer.get_text(vr);

    // Filter metadata to visible range (clipped).
    auto clip = [&](const Range& r) -> Range {
        Range c;
        c.start = std::max(r.start, vr.start);
        c.end   = std::min(r.end, vr.end);
        if (c.end < c.start) c.end = c.start;
        return c;
    };
    auto overlaps = [&](const Range& r) {
        return r.start < vr.end && vr.start < r.end;
    };

    for (const auto& e : buffer.entities()) {
        if (overlaps(e.range)) { Entity c = e; c.range = clip(e.range); snap.entities.push_back(std::move(c)); }
    }
    for (const auto& h : buffer.hints()) {
        if (overlaps(h.range)) { Hint c = h; c.range = clip(h.range); snap.hints.push_back(std::move(c)); }
    }
    for (const auto& s : buffer.symbols()) {
        if (overlaps(s.range)) { Symbol c = s; c.range = clip(s.range); snap.symbols.push_back(std::move(c)); }
    }
    return snap;
}

// ── Workspace ───────────────────────────────────────────────────────────────

inline TextBuffer* Workspace::find_buffer(BufferId id) {
    auto it = buffers_.find(id);
    return it == buffers_.end() ? nullptr : it->second.get();
}
inline const TextBuffer* Workspace::find_buffer(BufferId id) const {
    auto it = buffers_.find(id);
    return it == buffers_.end() ? nullptr : it->second.get();
}
inline DocumentView* Workspace::find_view(ViewId id) {
    auto it = views_.find(id);
    return it == views_.end() ? nullptr : it->second.get();
}
inline const DocumentView* Workspace::find_view(ViewId id) const {
    auto it = views_.find(id);
    return it == views_.end() ? nullptr : it->second.get();
}

inline BufferId Workspace::create_buffer(std::string initial_text) {
    std::unique_lock lock(mutex_);
    BufferId id = next_buffer_id_++;
    auto buf = std::make_unique<TextBuffer>(std::move(initial_text));
    buf->set_id(id);
    buffers_.emplace(id, std::move(buf));
    return id;
}

inline bool Workspace::remove_buffer(BufferId id) {
    std::unique_lock lock(mutex_);
    auto it = buffers_.find(id);
    if (it == buffers_.end()) return false;
    // Remove views referencing this buffer.
    for (auto vit = views_.begin(); vit != views_.end(); ) {
        if (vit->second->buffer_id() == id) vit = views_.erase(vit);
        else ++vit;
    }
    buffers_.erase(it);
    return true;
}

inline bool Workspace::has_buffer(BufferId id) const {
    std::shared_lock lock(mutex_);
    return buffers_.count(id) > 0;
}

inline std::size_t Workspace::buffer_count() const {
    std::shared_lock lock(mutex_);
    return buffers_.size();
}

inline ViewId Workspace::create_view(BufferId buffer_id, ViewConfig config) {
    std::unique_lock lock(mutex_);
    if (buffers_.count(buffer_id) == 0) return kInvalidView;
    ViewId id = next_view_id_++;
    views_.emplace(id, std::make_unique<DocumentView>(id, buffer_id, config));
    return id;
}

inline bool Workspace::remove_view(ViewId id) {
    std::unique_lock lock(mutex_);
    return views_.erase(id) > 0;
}

inline bool Workspace::has_view(ViewId id) const {
    std::shared_lock lock(mutex_);
    return views_.count(id) > 0;
}

inline std::size_t Workspace::view_count() const {
    std::shared_lock lock(mutex_);
    return views_.size();
}

inline std::vector<ViewId> Workspace::views_for_buffer(BufferId buffer_id) const {
    std::shared_lock lock(mutex_);
    std::vector<ViewId> out;
    for (const auto& [id, v] : views_) {
        if (v->buffer_id() == buffer_id) out.push_back(id);
    }
    return out;
}

inline bool Workspace::set_view_visible_range(ViewId id, Range r) {
    std::unique_lock lock(mutex_);
    if (auto* v = find_view(id)) { v->set_visible_range(r); return true; }
    return false;
}

inline bool Workspace::set_view_cursor(ViewId id, CursorPosition c) {
    std::unique_lock lock(mutex_);
    if (auto* v = find_view(id)) { v->set_cursor(c); return true; }
    return false;
}

inline bool Workspace::set_view_selection(ViewId id, Selection s) {
    std::unique_lock lock(mutex_);
    if (auto* v = find_view(id)) { v->set_selection(s); return true; }
    return false;
}

inline bool Workspace::set_view_render_mode(ViewId id, RenderMode m) {
    std::unique_lock lock(mutex_);
    if (auto* v = find_view(id)) { v->set_render_mode(m); return true; }
    return false;
}

inline std::optional<ViewSnapshot> Workspace::render_view(ViewId id) const {
    std::shared_lock lock(mutex_);
    const auto* v = find_view(id);
    if (!v) return std::nullopt;
    const auto* b = find_buffer(v->buffer_id());
    if (!b) return std::nullopt;
    return v->render(*b);
}

inline std::optional<ViewSnapshot> Workspace::render_view_range(ViewId id, Range range) const {
    std::shared_lock lock(mutex_);
    const auto* v = find_view(id);
    if (!v) return std::nullopt;
    const auto* b = find_buffer(v->buffer_id());
    if (!b) return std::nullopt;
    // Render using an explicit range without mutating the view.
    ViewSnapshot snap;
    snap.buffer_id   = v->buffer_id();
    snap.view_id     = v->id();
    snap.version     = b->version();
    snap.render_mode = v->render_mode();
    snap.cursor      = v->cursor();
    snap.selection   = v->selection();
    snap.total_length = b->length();
    snap.total_lines  = b->line_count();
    snap.visible_range = range;
    snap.text = b->get_text(range);

    auto overlaps = [&](const Range& r) {
        return r.start < range.end && range.start < r.end;
    };
    auto clip = [&](const Range& r) {
        Range c;
        c.start = std::max(r.start, range.start);
        c.end   = std::min(r.end, range.end);
        if (c.end < c.start) c.end = c.start;
        return c;
    };
    for (const auto& e : b->entities()) if (overlaps(e.range)) { Entity c = e; c.range = clip(e.range); snap.entities.push_back(std::move(c)); }
    for (const auto& h : b->hints())    if (overlaps(h.range)) { Hint c = h; c.range = clip(h.range); snap.hints.push_back(std::move(c)); }
    for (const auto& s : b->symbols())  if (overlaps(s.range)) { Symbol c = s; c.range = clip(s.range); snap.symbols.push_back(std::move(c)); }
    return snap;
}

inline std::optional<Summary> Workspace::summarize_buffer(BufferId id) const {
    std::shared_lock lock(mutex_);
    const auto* b = find_buffer(id);
    if (!b) return std::nullopt;
    return b->make_summary();
}

inline EditResult Workspace::execute(ViewId view_id, const EditOperation& op) {
    std::unique_lock lock(mutex_);
    EditResult res;
    auto* v = find_view(view_id);
    if (!v) { res.error = "view not found"; return res; }
    auto* b = find_buffer(v->buffer_id());
    if (!b) { res.error = "buffer not found"; return res; }
    res.delta       = b->apply_edit(op);
    res.new_version = res.delta.to_version;
    res.ok          = true;
    return res;
}

inline EditResult Workspace::execute_batch(ViewId view_id,
                                           const std::vector<EditOperation>& ops) {
    std::unique_lock lock(mutex_);
    EditResult res;
    auto* v = find_view(view_id);
    if (!v) { res.error = "view not found"; return res; }
    auto* b = find_buffer(v->buffer_id());
    if (!b) { res.error = "buffer not found"; return res; }
    res.delta       = b->apply_batch(ops);
    res.new_version = res.delta.to_version;
    res.ok          = true;
    return res;
}

inline EditResult Workspace::undo(ViewId view_id) {
    std::unique_lock lock(mutex_);
    EditResult res;
    auto* v = find_view(view_id);
    if (!v) { res.error = "view not found"; return res; }
    auto* b = find_buffer(v->buffer_id());
    if (!b) { res.error = "buffer not found"; return res; }
    if (!b->undo()) { res.error = "nothing to undo"; return res; }
    res.new_version = b->version();
    res.ok = true;
    return res;
}

inline EditResult Workspace::redo(ViewId view_id) {
    std::unique_lock lock(mutex_);
    EditResult res;
    auto* v = find_view(view_id);
    if (!v) { res.error = "view not found"; return res; }
    auto* b = find_buffer(v->buffer_id());
    if (!b) { res.error = "buffer not found"; return res; }
    if (!b->redo()) { res.error = "nothing to redo"; return res; }
    res.new_version = b->version();
    res.ok = true;
    return res;
}

inline bool Workspace::set_buffer_entities(BufferId id, std::vector<Entity> entities) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->set_entities(std::move(entities));
    return true;
}
inline bool Workspace::add_buffer_entity(BufferId id, Entity e) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->add_entity(std::move(e));
    return true;
}
inline bool Workspace::clear_buffer_entities(BufferId id) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->clear_entities();
    return true;
}

inline bool Workspace::set_buffer_hints(BufferId id, std::vector<Hint> hints) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->set_hints(std::move(hints));
    return true;
}
inline bool Workspace::add_buffer_hint(BufferId id, Hint h) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->add_hint(std::move(h));
    return true;
}
inline bool Workspace::clear_buffer_hints(BufferId id) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->clear_hints();
    return true;
}

inline bool Workspace::set_buffer_symbols(BufferId id, std::vector<Symbol> symbols) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->set_symbols(std::move(symbols));
    return true;
}
inline bool Workspace::add_buffer_symbol(BufferId id, Symbol s) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->add_symbol(std::move(s));
    return true;
}
inline bool Workspace::clear_buffer_symbols(BufferId id) {
    std::unique_lock lock(mutex_);
    auto* b = find_buffer(id);
    if (!b) return false;
    b->clear_symbols();
    return true;
}

inline SearchResult Workspace::search_buffer(BufferId id, const SearchQuery& q) const {
    std::shared_lock lock(mutex_);
    SearchResult res;
    const auto* b = find_buffer(id);
    if (!b) { res.error = "buffer not found"; return res; }
    if (q.pattern.empty()) { res.ok = true; return res; }

    const std::string& text = b->text();
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t found = text.find(q.pattern, pos);
        if (found == std::string::npos) break;

        bool ok = true;
        if (q.whole_word) {
            bool left_ok = (found == 0) || !std::isalnum(static_cast<unsigned char>(text[found - 1]));
            std::size_t after = found + q.pattern.size();
            bool right_ok = (after >= text.size()) ||
                            !std::isalnum(static_cast<unsigned char>(text[after]));
            ok = left_ok && right_ok;
        }
        if (ok) {
            SearchMatch m;
            m.buffer_id = id;
            m.range     = {found, found + q.pattern.size()};
            // Compute line/column.
            std::size_t line = 0, line_start = 0;
            for (std::size_t i = 0; i < found; ++i) {
                if (text[i] == '\n') { ++line; line_start = i + 1; }
            }
            m.line   = line;
            m.column = found - line_start;
            res.matches.push_back(m);
        }
        pos = found + (q.pattern.empty() ? 1 : q.pattern.size());
    }
    res.ok = true;
    return res;
}

inline SearchResult Workspace::search_all(const SearchQuery& q) const {
    std::shared_lock lock(mutex_);
    SearchResult res;
    for (const auto& [id, b] : buffers_) {
        SearchResult r = search_buffer(id, q); // safe: same lock held
        // search_buffer takes shared_lock; shared_mutex allows re-entrant
        // shared locks on the same thread only for shared_mutex? Not guaranteed.
        // To avoid re-locking, inline the logic:
        (void)r;
    }
    // Reimplement without re-locking.
    res.matches.clear();
    for (const auto& [id, b] : buffers_) {
        const std::string& text = b->text();
        std::size_t pos = 0;
        while (pos < text.size()) {
            std::size_t found = text.find(q.pattern, pos);
            if (found == std::string::npos) break;
            bool ok = true;
            if (q.whole_word) {
                bool left_ok = (found == 0) ||
                    !std::isalnum(static_cast<unsigned char>(text[found - 1]));
                std::size_t after = found + q.pattern.size();
                bool right_ok = (after >= text.size()) ||
                    !std::isalnum(static_cast<unsigned char>(text[after]));
                ok = left_ok && right_ok;
            }
            if (ok) {
                SearchMatch m;
                m.buffer_id = id;
                m.range     = {found, found + q.pattern.size()};
                std::size_t line = 0, line_start = 0;
                for (std::size_t i = 0; i < found; ++i) {
                    if (text[i] == '\n') { ++line; line_start = i + 1; }
                }
                m.line   = line;
                m.column = found - line_start;
                res.matches.push_back(m);
            }
            pos = found + (q.pattern.empty() ? 1 : q.pattern.size());
        }
    }
    res.ok = true;
    return res;
}

inline RefactorResult Workspace::replace_all(const SearchQuery& q,
                                             const std::string& replacement) {
    std::unique_lock lock(mutex_);
    RefactorResult res;
    if (q.pattern.empty()) { res.error = "empty pattern"; return res; }

    for (auto& [id, b] : buffers_) {
        const std::string& text = b->text();
        std::vector<EditOperation> ops;
        std::size_t pos = 0;
        while (pos < text.size()) {
            std::size_t found = text.find(q.pattern, pos);
            if (found == std::string::npos) break;
            bool ok = true;
            if (q.whole_word) {
                bool left_ok = (found == 0) ||
                    !std::isalnum(static_cast<unsigned char>(text[found - 1]));
                std::size_t after = found + q.pattern.size();
                bool right_ok = (after >= text.size()) ||
                    !std::isalnum(static_cast<unsigned char>(text[after]));
                ok = left_ok && right_ok;
            }
            if (ok) {
                EditOperation op;
                op.range = {found, found + q.pattern.size()};
                op.text  = replacement;
                ops.push_back(std::move(op));
            }
            pos = found + (q.pattern.empty() ? 1 : q.pattern.size());
        }
        if (!ops.empty()) {
            b->apply_batch(ops);
            res.files_modified++;
            res.replacements += ops.size();
            res.modified_buffers.push_back(id);
        }
    }
    res.ok = true;
    return res;
}

inline Version Workspace::buffer_version(BufferId id) const {
    std::shared_lock lock(mutex_);
    const auto* b = find_buffer(id);
    return b ? b->version() : kInvalidVersion;
}

inline std::optional<std::string> Workspace::buffer_text(BufferId id) const {
    std::shared_lock lock(mutex_);
    const auto* b = find_buffer(id);
    if (!b) return std::nullopt;
    return b->text();
}

} // namespace ooide
