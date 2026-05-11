```cpp
#ifndef HEADLESS_IDE_DOCUMENT_STORE_HPP
#define HEADLESS_IDE_DOCUMENT_STORE_HPP

#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <optional>
#include <chrono>
#include <functional>
#include <concepts>
#include <expected>

namespace headless {

// ============================================================================
// Type Definitions and Enumerations
// ============================================================================

enum class DocumentMode : uint8_t {
    PlainText = 0,
    Monospaced = 1,
    RichText = 2,
    Markdown = 3,
    Code = 4
};

enum class EntityType : uint8_t {
    Highlight = 0,
    Bold = 1,
    Italic = 2,
    Underline = 3,
    Strikethrough = 4,
    Comment = 5,
    Link = 6
};

enum class HintType : uint8_t {
    Info = 0,
    Warning = 1,
    Error = 2,
    Custom = 3,
    Suggestion = 4,
    Deprecated = 5
};

enum class EditOperationType : uint8_t {
    Insert = 0,
    Delete = 1,
    Replace = 2
};

// ============================================================================
// Data Structures
// ============================================================================

struct Position {
    size_t line;
    size_t column;
    
    Position() : line(0), column(0) {}
    Position(size_t l, size_t c) : line(l), column(c) {}
    
    bool operator==(const Position& other) const {
        return line == other.line && column == other.column;
    }
};

struct Range {
    Position start;
    Position end;
    
    Range() = default;
    Range(const Position& s, const Position& e) : start(s), end(e) {}
    
    size_t length() const;
    bool contains(const Position& pos) const;
};

struct Entity {
    std::string id;
    EntityType type;
    Range range;
    std::string value;
    std::unordered_map<std::string, std::string> metadata;
    std::chrono::system_clock::time_point createdAt;
    std::optional<std::string> userId;
    
    Entity() : type(EntityType::Highlight), 
               createdAt(std::chrono::system_clock::now()) {}
};

struct Hint {
    std::string id;
    HintType type;
    Range range;
    std::string message;
    std::optional<std::string> source;  // e.g., "linter", "spellcheck"
    std::optional<std::string> fix;      // Suggested fix
    std::chrono::system_clock::time_point createdAt;
    std::optional<std::string> userId;
    
    Hint() : type(HintType::Info), 
             createdAt(std::chrono::system_clock::now()) {}
};

struct Symbol {
    std::string id;
    std::string name;
    std::string kind;      // e.g., "function", "class", "section", "variable"
    Range range;
    Range selectionRange;   // For highlighting
    std::vector<Symbol> children;
    std::unordered_map<std::string, std::string> details;
    
    Symbol() = default;
};

struct EditOperation {
    EditOperationType type;
    Range range;
    std::string text;
    std::vector<Entity> entities;
    std::optional<std::string> userId;
    std::chrono::system_clock::time_point timestamp;
    
    EditOperation() : type(EditOperationType::Insert),
                      timestamp(std::chrono::system_clock::now()) {}
};

struct DocumentView {
    std::string text;
    std::vector<Entity> entities;
    std::vector<Hint> hints;
    std::vector<Symbol> symbols;
    uint64_t version;
    size_t totalSize;
    Range visibleRange;
    bool isPartial;
    
    DocumentView() : version(0), totalSize(0), isPartial(false) {}
};

struct EditResult {
    uint64_t newVersion;
    std::vector<Range> invalidatedRanges;
    bool success;
    std::string errorMessage;
    
    EditResult() : newVersion(0), success(true) {}
};

// ============================================================================
// Error Handling
// ============================================================================

enum class DocumentError {
    FileNotFound,
    InvalidRange,
    PermissionDenied,
    VersionConflict,
    InvalidOperation,
    StorageError,
    ConcurrentModification
};

template<typename T>
using DocumentResult = std::expected<T, DocumentError>;

// ============================================================================
// Document Interface
// ============================================================================

class TextDocument {
public:
    using SnapshotCallback = std::function<void(uint64_t version)>;
    
    explicit TextDocument(const std::string& path, DocumentMode mode = DocumentMode::PlainText);
    ~TextDocument() = default;
    
    // Copy and move disabled for thread safety
    TextDocument(const TextDocument&) = delete;
    TextDocument& operator=(const TextDocument&) = delete;
    TextDocument(TextDocument&&) = delete;
    TextDocument& operator=(TextDocument&&) = delete;
    
    // ========== Core Operations ==========
    
    DocumentResult<EditResult> applyEdit(const EditOperation& operation);
    DocumentResult<DocumentView> getView(size_t startOffset, size_t length, 
                                          bool includeMetadata = true);
    DocumentResult<DocumentView> getViewByRange(const Range& range, 
                                                 bool includeMetadata = true);
    
    // ========== Metadata Management ==========
    
    void addEntity(const Entity& entity);
    void removeEntity(const std::string& entityId);
    std::vector<Entity> getEntitiesInRange(const Range& range) const;
    
    void addHint(const Hint& hint);
    void removeHint(const std::string& hintId);
    void clearHints();
    std::vector<Hint> getHintsInRange(const Range& range) const;
    
    void addSymbol(const Symbol& symbol);
    void removeSymbol(const std::string& symbolId);
    void clearSymbols();
    std::vector<Symbol> getSymbolsInRange(const Range& range) const;
    std::vector<Symbol> getSymbolsByKind(const std::string& kind) const;
    
    // ========== Document Information ==========
    
    std::string getPath() const { return m_path; }
    DocumentMode getMode() const { return m_mode; }
    void setMode(DocumentMode mode);
    
    uint64_t getVersion() const { return m_versionCounter.load(); }
    size_t getSize() const;
    std::string getContentHash() const;
    
    // ========== Summary and Minimap ==========
    
    struct Summary {
        std::string visual;
        std::vector<size_t> hintPositions;
        std::vector<size_t> entityPositions;
        size_t totalLines;
    };
    
    Summary generateSummary(size_t resolution = 100) const;
    std::string generateMinimap(size_t height = 50) const;
    
    // ========== Undo/Redo ==========
    
    bool canUndo() const;
    bool canRedo() const;
    DocumentResult<EditResult> undo();
    DocumentResult<EditResult> redo();
    
    // ========== Change Tracking ==========
    
    void registerSnapshotCallback(SnapshotCallback callback);
    std::vector<EditOperation> getHistory(size_t limit = 100) const;
    
    // ========== Search ==========
    
    struct SearchResult {
        Range range;
        std::string context;
        size_t lineNumber;
    };
    
    std::vector<SearchResult> search(const std::string& pattern, 
                                      bool caseSensitive = false) const;
    
    // ========== Persistence ==========
    
    DocumentResult<void> save();
    DocumentResult<void> load();
    bool isDirty() const { return m_isDirty; }
    
private:
    struct VersionedContent {
        std::string content;
        uint64_t version;
        std::chrono::system_clock::time_point timestamp;
    };
    
    struct EditHistoryEntry {
        EditOperation operation;
        uint64_t versionBefore;
        uint64_t versionAfter;
        std::chrono::system_clock::time_point timestamp;
    };
    
    // State
    std::string m_path;
    DocumentMode m_mode;
    std::string m_content;
    std::vector<Entity> m_entities;
    std::vector<Hint> m_hints;
    std::vector<Symbol> m_symbols;
    std::vector<EditHistoryEntry> m_history;
    std::vector<EditHistoryEntry> m_redoStack;
    
    // Concurrency
    mutable std::shared_mutex m_mutex;
    std::atomic<uint64_t> m_versionCounter;
    std::atomic<bool> m_isDirty;
    
    // Callbacks
    std::vector<SnapshotCallback> m_snapshotCallbacks;
    
    // Helper methods
    void incrementVersion();
    void trackHistory(const EditOperation& op, uint64_t oldVersion);
    void cleanupHistory();
    size_t offsetFromPosition(const Position& pos) const;
    Position positionFromOffset(size_t offset) const;
    void validateRange(const Range& range) const;
    void updateSymbolRanges(const EditOperation& op);
    void updateEntityRanges(const EditOperation& op);
    void updateHintRanges(const EditOperation& op);
};

// ============================================================================
// Project Manager
// ============================================================================

class ProjectManager {
public:
    ProjectManager();
    ~ProjectManager() = default;
    
    // ========== File Management ==========
    
    DocumentResult<std::shared_ptr<TextDocument>> createFile(const std::string& path, 
                                                               DocumentMode mode = DocumentMode::PlainText);
    DocumentResult<void> deleteFile(const std::string& path);
    DocumentResult<std::shared_ptr<TextDocument>> openFile(const std::string& path);
    DocumentResult<void> closeFile(const std::string& path);
    
    std::vector<std::string> listFiles() const;
    bool fileExists(const std::string& path) const;
    
    // ========== Batch Operations ==========
    
    struct RefactorResult {
        std::string filePath;
        uint64_t version;
        size_t occurrencesReplaced;
    };
    
    std::vector<RefactorResult> renameAcrossProject(const std::string& target,
                                                      const std::string& replacement,
                                                      const std::vector<std::string>& filePatterns = {});
    
    std::vector<RefactorResult> searchAndReplace(const std::string& searchPattern,
                                                   const std::string& replacement,
                                                   bool useRegex = false,
                                                   const std::vector<std::string>& filePatterns = {});
    
    // ========== Project Metadata ==========
    
    void setProjectRoot(const std::string& root) { m_projectRoot = root; }
    std::string getProjectRoot() const { return m_projectRoot; }
    
    void addIgnoredPattern(const std::string& pattern);
    void removeIgnoredPattern(const std::string& pattern);
    bool isIgnored(const std::string& path) const;
    
    // ========== File Watching ==========
    
    using FileChangeCallback = std::function<void(const std::string& path, const std::string& event)>;
    void watchFile(const std::string& path, FileChangeCallback callback);
    void unwatchFile(const std::string& path);
    
    // ========== Statistics ==========
    
    struct ProjectStats {
        size_t totalFiles;
        size_t totalSize;
        size_t totalLines;
        size_t totalSymbols;
        size_t totalHints;
        std::chrono::milliseconds uptime;
    };
    
    ProjectStats getStats() const;
    
private:
    std::string m_projectRoot;
    std::unordered_map<std::string, std::shared_ptr<TextDocument>> m_openFiles;
    std::vector<std::string> m_ignoredPatterns;
    std::unordered_map<std::string, std::vector<FileChangeCallback>> m_fileWatchers;
    
    mutable std::shared_mutex m_projectMutex;
    std::chrono::steady_clock::time_point m_startTime;
    
    // Helper methods
    std::string normalizePath(const std::string& path) const;
    bool matchesPattern(const std::string& path, const std::string& pattern) const;
    void notifyWatchers(const std::string& path, const std::string& event);
};

} // namespace headless

#endif // HEADLESS_IDE_DOCUMENT_STORE_HPP
```

### `server/src/document_store.cpp`

```cpp
#include "document_store.hpp"
#include <algorithm>
#include <regex>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <xxhash.h>  // For fast hashing

namespace fs = std::filesystem;

namespace headless {

// ============================================================================
// Position and Range Helpers
// ============================================================================

size_t Range::length() const {
    if (start.line == end.line) {
        return end.column - start.column;
    }
    // Approximate for multi-line
    return (end.line - start.line) * 80 + (end.column - start.column);
}

bool Range::contains(const Position& pos) const {
    if (pos.line < start.line || pos.line > end.line) return false;
    if (pos.line == start.line && pos.column < start.column) return false;
    if (pos.line == end.line && pos.column >= end.column) return false;
    return true;
}

// ============================================================================
// TextDocument Implementation
// ============================================================================

TextDocument::TextDocument(const std::string& path, DocumentMode mode)
    : m_path(path)
    , m_mode(mode)
    , m_versionCounter(0)
    , m_isDirty(false) {
    load();
}

DocumentResult<EditResult> TextDocument::applyEdit(const EditOperation& operation) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    
    EditResult result;
    uint64_t oldVersion = m_versionCounter.load();
    
    try {
        validateRange(operation.range);
        
        size_t startOffset = offsetFromPosition(operation.range.start);
        size_t endOffset = offsetFromPosition(operation.range.end);
        
        switch (operation.type) {
            case EditOperationType::Insert:
                m_content.insert(startOffset, operation.text);
                break;
            case EditOperationType::Delete:
                m_content.erase(startOffset, endOffset - startOffset);
                break;
            case EditOperationType::Replace:
                m_content.replace(startOffset, endOffset - startOffset, operation.text);
                break;
        }
        
        // Update metadata ranges
        updateSymbolRanges(operation);
        updateEntityRanges(operation);
        updateHintRanges(operation);
        
        // Add new entities
        for (const auto& entity : operation.entities) {
            m_entities.push_back(entity);
        }
        
        // Track history
        trackHistory(operation, oldVersion);
        
        incrementVersion();
        result.newVersion = m_versionCounter.load();
        result.success = true;
        
        // Calculate invalidated ranges
        result.invalidatedRanges.push_back(operation.range);
        
        m_isDirty = true;
        
        // Notify snapshot callbacks
        for (const auto& callback : m_snapshotCallbacks) {
            callback(result.newVersion);
        }
        
    } catch (const std::exception& e) {
        result.success = false;
        result.errorMessage = e.what();
        return DocumentResult<EditResult>(std::unexpect, DocumentError::InvalidOperation);
    }
    
    return result;
}

DocumentResult<DocumentView> TextDocument::getView(size_t startOffset, size_t length, bool includeMetadata) {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    
    if (startOffset >= m_content.size()) {
        return DocumentResult<DocumentView>(std::unexpect, DocumentError::InvalidRange);
    }
    
    DocumentView view;
    view.totalSize = m_content.size();
    view.version = m_versionCounter.load();
    view.isPartial = (startOffset > 0 || startOffset + length < m_content.size());
    
    size_t endOffset = std::min(startOffset + length, m_content.size());
    view.text = m_content.substr(startOffset, endOffset - startOffset);
    
    Position startPos = positionFromOffset(startOffset);
    Position endPos = positionFromOffset(endOffset);
    view.visibleRange = Range(startPos, endPos);
    
    if (includeMetadata) {
        // Filter entities in range
        for (const auto& entity : m_entities) {
            size_t entityStart = offsetFromPosition(entity.range.start);
            size_t entityEnd = offsetFromPosition(entity.range.end);
            if (entityEnd > startOffset && entityStart < endOffset) {
                Entity adjustedEntity = entity;
                // Adjust offsets for view
                adjustedEntity.range.start = positionFromOffset(
                    std::max(entityStart, startOffset) - startOffset);
                adjustedEntity.range.end = positionFromOffset(
                    std::min(entityEnd, endOffset) - startOffset);
                view.entities.push_back(adjustedEntity);
            }
        }
        
        // Filter hints in range
        for (const auto& hint : m_hints) {
            size_t hintStart = offsetFromPosition(hint.range.start);
            size_t hintEnd = offsetFromPosition(hint.range.end);
            if (hintEnd > startOffset && hintStart < endOffset) {
                Hint adjustedHint = hint;
                adjustedHint.range.start = positionFromOffset(
                    std::max(hintStart, startOffset) - startOffset);
                adjustedHint.range.end = positionFromOffset(
                    std::min(hintEnd, endOffset) - startOffset);
                view.hints.push_back(adjustedHint);
            }
        }
        
        // Filter symbols in range
        for (const auto& symbol : m_symbols) {
            size_t symbolStart = offsetFromPosition(symbol.range.start);
            size_t symbolEnd = offsetFromPosition(symbol.range.end);
            if (symbolEnd > startOffset && symbolStart < endOffset) {
                Symbol adjustedSymbol = symbol;
                adjustedSymbol.range.start = positionFromOffset(
                    std::max(symbolStart, startOffset) - startOffset);
                adjustedSymbol.range.end = positionFromOffset(
                    std::min(symbolEnd, endOffset) - startOffset);
                view.symbols.push_back(adjustedSymbol);
            }
        }
    }
    
    return view;
}

DocumentResult<DocumentView> TextDocument::getViewByRange(const Range& range, bool includeMetadata) {
    size_t startOffset = offsetFromPosition(range.start);
    size_t endOffset = offsetFromPosition(range.end);
    return getView(startOffset, endOffset - startOffset, includeMetadata);
}

void TextDocument::addEntity(const Entity& entity) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    Entity newEntity = entity;
    if (newEntity.id.empty()) {
        newEntity.id = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    }
    m_entities.push_back(newEntity);
    m_isDirty = true;
}

void TextDocument::removeEntity(const std::string& entityId) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    auto it = std::find_if(m_entities.begin(), m_entities.end(),
        [&entityId](const Entity& e) { return e.id == entityId; });
    if (it != m_entities.end()) {
        m_entities.erase(it);
        m_isDirty = true;
    }
}

std::vector<Entity> TextDocument::getEntitiesInRange(const Range& range) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<Entity> result;
    size_t startOffset = offsetFromPosition(range.start);
    size_t endOffset = offsetFromPosition(range.end);
    
    for (const auto& entity : m_entities) {
        size_t entityStart = offsetFromPosition(entity.range.start);
        size_t entityEnd = offsetFromPosition(entity.range.end);
        if (entityEnd > startOffset && entityStart < endOffset) {
            result.push_back(entity);
        }
    }
    return result;
}

void TextDocument::addHint(const Hint& hint) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    Hint newHint = hint;
    if (newHint.id.empty()) {
        newHint.id = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    }
    m_hints.push_back(newHint);
    m_isDirty = true;
}

void TextDocument::removeHint(const std::string& hintId) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    auto it = std::find_if(m_hints.begin(), m_hints.end(),
        [&hintId](const Hint& h) { return h.id == hintId; });
    if (it != m_hints.end()) {
        m_hints.erase(it);
        m_isDirty = true;
    }
}

void TextDocument::clearHints() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    m_hints.clear();
    m_isDirty = true;
}

std::vector<Hint> TextDocument::getHintsInRange(const Range& range) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<Hint> result;
    size_t startOffset = offsetFromPosition(range.start);
    size_t endOffset = offsetFromPosition(range.end);
    
    for (const auto& hint : m_hints) {
        size_t hintStart = offsetFromPosition(hint.range.start);
        size_t hintEnd = offsetFromPosition(hint.range.end);
        if (hintEnd > startOffset && hintStart < endOffset) {
            result.push_back(hint);
        }
    }
    return result;
}

void TextDocument::addSymbol(const Symbol& symbol) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    Symbol newSymbol = symbol;
    if (newSymbol.id.empty()) {
        newSymbol.id = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    }
    m_symbols.push_back(newSymbol);
    m_isDirty = true;
}

void TextDocument::removeSymbol(const std::string& symbolId) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    auto it = std::find_if(m_symbols.begin(), m_symbols.end(),
        [&symbolId](const Symbol& s) { return s.id == symbolId; });
    if (it != m_symbols.end()) {
        m_symbols.erase(it);
        m_isDirty = true;
    }
}

void TextDocument::clearSymbols() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    m_symbols.clear();
    m_isDirty = true;
}

std::vector<Symbol> TextDocument::getSymbolsInRange(const Range& range) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<Symbol> result;
    size_t startOffset = offsetFromPosition(range.start);
    size_t endOffset = offsetFromPosition(range.end);
    
    for (const auto& symbol : m_symbols) {
        size_t symbolStart = offsetFromPosition(symbol.range.start);
        size_t symbolEnd = offsetFromPosition(symbol.range.end);
        if (symbolEnd > startOffset && symbolStart < endOffset) {
            result.push_back(symbol);
        }
    }
    return result;
}

std::vector<Symbol> TextDocument::getSymbolsByKind(const std::string& kind) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<Symbol> result;
    for (const auto& symbol : m_symbols) {
        if (symbol.kind == kind) {
            result.push_back(symbol);
        }
    }
    return result;
}

void TextDocument::setMode(DocumentMode mode) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    m_mode = mode;
    m_isDirty = true;
}

size_t TextDocument::getSize() const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    return m_content.size();
}

std::string TextDocument::getContentHash() const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    return std::to_string(XXH64(m_content.c_str(), m_content.size(), 0));
}

TextDocument::Summary TextDocument::generateSummary(size_t resolution) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    Summary summary;
    summary.totalLines = std::count(m_content.begin(), m_content.end(), '\n') + 1;
    
    size_t chunkSize = std::max(m_content.size() / resolution, size_t(1));
    summary.visual.reserve(resolution);
    
    for (size_t i = 0; i < resolution; i++) {
        size_t idx = i * chunkSize;
        char marker = ' ';
        
        // Check for hints at this position
        bool hasHint = std::any_of(m_hints.begin(), m_hints.end(),
            [idx, this](const Hint& h) {
                size_t hintStart = offsetFromPosition(h.range.start);
                size_t hintEnd = offsetFromPosition(h.range.end);
                return idx >= hintStart && idx < hintEnd;
            });
        
        if (hasHint) {
            marker = '!';
            summary.hintPositions.push_back(i);
        }
        
        // Check for entities at this position
        bool hasEntity = std::any_of(m_entities.begin(), m_entities.end(),
            [idx, this](const Entity& e) {
                size_t entityStart = offsetFromPosition(e.range.start);
                size_t entityEnd = offsetFromPosition(e.range.end);
                return idx >= entityStart && idx < entityEnd;
            });
        
        if (hasEntity) {
            marker = (marker == '!') ? '@' : '#';
            summary.entityPositions.push_back(i);
        }
        
        summary.visual += marker;
    }
    
    return summary;
}

std::string TextDocument::generateMinimap(size_t height) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::istringstream stream(m_content);
    std::string line;
    std::vector<std::string> lines;
    
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    
    if (lines.empty()) return "";
    
    size_t step = std::max(lines.size() / height, size_t(1));
    std::string minimap;
    
    for (size_t i = 0; i < lines.size(); i += step) {
        const auto& line_content = lines[i];
        if (line_content.empty()) {
            minimap += "~\n";
        } else {
            // Create a simplified representation
            std::string simplified;
            for (char c : line_content) {
                if (std::isalnum(c)) simplified += c;
                else if (std::isspace(c)) simplified += ' ';
                else simplified += '.';
                if (simplified.length() >= 40) break;
            }
            minimap += simplified + "\n";
        }
    }
    
    return minimap;
}

bool TextDocument::canUndo() const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    return !m_history.empty();
}

bool TextDocument::canRedo() const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    return !m_redoStack.empty();
}

DocumentResult<EditResult> TextDocument::undo() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    
    if (m_history.empty()) {
        EditResult result;
        result.success = false;
        result.errorMessage = "No operations to undo";
        return result;
    }
    
    EditHistoryEntry entry = m_history.back();
    m_history.pop_back();
    
    // Create inverse operation
    EditOperation inverse;
    inverse.type = EditOperationType::Replace;
    inverse.range = entry.operation.range;
    
    size_t startOffset = offsetFromPosition(entry.operation.range.start);
    size_t endOffset = offsetFromPosition(entry.operation.range.end);
    
    if (entry.operation.type == EditOperationType::Insert) {
        inverse.text = "";
        inverse.range.end = positionFromOffset(startOffset + entry.operation.text.size());
    } else if (entry.operation.type == EditOperationType::Delete) {
        inverse.text = entry.operation.text;
    } else {
        inverse.text = m_content.substr(startOffset, endOffset - startOffset);
    }
    
    m_redoStack.push_back(entry);
    
    // Apply inverse operation
    m_content.replace(startOffset, endOffset - startOffset, inverse.text);
    incrementVersion();
    
    EditResult result;
    result.newVersion = m_versionCounter.load();
    result.success = true;
    m_isDirty = true;
    
    return result;
}

DocumentResult<EditResult> TextDocument::redo() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    
    if (m_redoStack.empty()) {
        EditResult result;
        result.success = false;
        result.errorMessage = "No operations to redo";
        return result;
    }
    
    EditHistoryEntry entry = m_redoStack.back();
    m_redoStack.pop_back();
    
    // Re-apply the original operation
    size_t startOffset = offsetFromPosition(entry.operation.range.start);
    size_t endOffset = offsetFromPosition(entry.operation.range.end);
    
    m_content.replace(startOffset, endOffset - startOffset, entry.operation.text);
    m_history.push_back(entry);
    incrementVersion();
    
    EditResult result;
    result.newVersion = m_versionCounter.load();
    result.success = true;
    m_isDirty = true;
    
    return result;
}

void TextDocument::registerSnapshotCallback(SnapshotCallback callback) {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    m_snapshotCallbacks.push_back(callback);
}

std::vector<EditOperation> TextDocument::getHistory(size_t limit) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<EditOperation> history;
    size_t start = m_history.size() > limit ? m_history.size() - limit : 0;
    for (size_t i = start; i < m_history.size(); i++) {
        history.push_back(m_history[i].operation);
    }
    return history;
}

std::vector<TextDocument::SearchResult> TextDocument::search(const std::string& pattern, bool caseSensitive) const {
    std::shared_lock<std::shared_mutex> lock(m_mutex);
    std::vector<SearchResult> results;
    
    std::string searchContent = m_content;
    std::string searchPattern = pattern;
    
    if (!caseSensitive) {
        std::transform(searchContent.begin(), searchContent.end(), searchContent.begin(), ::tolower);
        std::transform(searchPattern.begin(), searchPattern.end(), searchPattern.begin(), ::tolower);
    }
    
    size_t pos = 0;
    while ((pos = searchContent.find(searchPattern, pos)) != std::string::npos) {
        SearchResult result;
        result.range.start = positionFromOffset(pos);
        result.range.end = positionFromOffset(pos + pattern.size());
        
        // Get context (surrounding characters)
        size_t contextStart = pos > 40 ? pos - 40 : 0;
        size_t contextEnd = std::min(pos + pattern.size() + 40, m_content.size());
        result.context = m_content.substr(contextStart, contextEnd - contextStart);
        result.lineNumber = result.range.start.line;
        
        results.push_back(result);
        pos += pattern.size();
    }
    
    return results;
}

DocumentResult<void> TextDocument::save() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    
    try {
        fs::path filePath(m_path);
        fs::create_directories(filePath.parent_path());
        
        std::ofstream file(m_path);
        if (!file.is_open()) {
            return DocumentResult<void>(std::unexpect, DocumentError::StorageError);
        }
        
        // Save content
        file << m_content;
        
        // Save metadata to companion file
        fs::path metaPath = m_path + ".meta";
        std::ofstream metaFile(metaPath);
        if (metaFile.is_open()) {
            // Serialize metadata (simplified - use JSON in production)
            metaFile << "version=" << m_versionCounter.load() << "\n";
            metaFile << "mode=" << static_cast<int>(m_mode) << "\n";
            metaFile << "entities_count=" << m_entities.size() << "\n";
            metaFile << "hints_count=" << m_hints.size() << "\n";
            metaFile << "symbols_count=" << m_symbols.size() << "\n";
        }
        
        m_isDirty = false;
        return DocumentResult<void>({});
        
    } catch (const std::exception& e) {
        return DocumentResult<void>(std::unexpect, DocumentError::StorageError);
    }
}

DocumentResult<void> TextDocument::load() {
    std::unique_lock<std::shared_mutex> lock(m_mutex);
    
    try {
        if (!fs::exists(m_path)) {
            m_content = "";
            return DocumentResult<void>({});
        }
        
        std::ifstream file(m_path);
        if (!file.is_open()) {
            return DocumentResult<void>(std::unexpect, DocumentError::StorageError);
        }
        
        std::stringstream buffer;
        buffer << file.rdbuf();
        m_content = buffer.str();
        
        // Load metadata if exists
        fs::path metaPath = m_path + ".meta";
        if (fs::exists(metaPath)) {
            std::ifstream metaFile(metaPath);
            std::string line;
            while (std::getline(metaFile, line)) {
                // Parse metadata (simplified)
                if (line.find("version=") == 0) {
                    m_versionCounter = std::stoull(line.substr(8));
                }
            }
        }
        
        m_isDirty = false;
        return DocumentResult<void>({});
        
    } catch (const std::exception& e) {
        return DocumentResult<void>(std::unexpect, DocumentError::StorageError);
    }
}

// Private helper methods
void TextDocument::incrementVersion() {
    m_versionCounter++;
}

void TextDocument::trackHistory(const EditOperation& op, uint64_t oldVersion) {
    EditHistoryEntry entry;
    entry.operation = op;
    entry.versionBefore = oldVersion;
    entry.versionAfter = oldVersion + 1;
    entry.timestamp = std::chrono::system_clock::now();
    m_history.push_back(entry);
    m_redoStack.clear();
    cleanupHistory();
}

void TextDocument::cleanupHistory() {
    // Keep last 1000 operations
    const size_t MAX_HISTORY = 1000;
    while (m_history.size() > MAX_HISTORY) {
        m_history.erase(m_history.begin());
    }
}

size_t TextDocument::offsetFromPosition(const Position& pos) const {
    size_t offset = 0;
    size_t line = 0;
    size_t charIndex = 0;
    
    while (line < pos.line && charIndex < m_content.size()) {
        if (m_content[charIndex] == '\n') {
            line++;
        }
        charIndex++;
    }
    
    offset = charIndex + pos.column;
    return std::min(offset, m_content.size());
}

Position TextDocument::positionFromOffset(size_t offset) const {
    Position pos;
    pos.line = 0;
    pos.column = 0;
    
    for (size_t i = 0; i < offset && i < m_content.size(); i++) {
        if (m_content[i] == '\n') {
            pos.line++;
            pos.column = 0;
        } else {
            pos.column++;
        }
    }
    
    return pos;
}

void TextDocument::validateRange(const Range& range) const {
    size_t startOffset = offsetFromPosition(range.start);
    size_t endOffset = offsetFromPosition(range.end);
    
    if (startOffset > m_content.size() || endOffset > m_content.size()) {
        throw std::out_of_range("Range exceeds document bounds");
    }
    
    if (startOffset > endOffset) {
        throw std::invalid_argument("Invalid range: start after end");
    }
}

void TextDocument::updateSymbolRanges(const EditOperation& op) {
    int64_t delta = static_cast<int64_t>(op.text.size()) - 
                    static_cast<int64_t>(offsetFromPosition(op.range.end) - offsetFromPosition(op.range.start));
    
    for (auto& symbol : m_symbols) {
        size_t symbolStart = offsetFromPosition(symbol.range.start);
        size_t symbolEnd = offsetFromPosition(symbol.range.end);
        size_t editStart = offsetFromPosition(op.range.start);
        
        if (symbolStart >= editStart) {
            symbolStart += delta;
            symbol.range.start = positionFromOffset(symbolStart);
        }
        
        if (symbolEnd > editStart) {
            symbolEnd += delta;
            symbol.range.end = positionFromOffset(symbolEnd);
        }
        
        // Update selection range similarly
        symbolStart = offsetFromPosition(symbol.selectionRange.start);
        symbolEnd = offsetFromPosition(symbol.selectionRange.end);
        
        if (symbolStart >= editStart) {
            symbolStart += delta;
            symbol.selectionRange.start = positionFromOffset(symbolStart);
        }
        
        if (symbolEnd > editStart) {
            symbolEnd += delta;
            symbol.selectionRange.end = positionFromOffset(symbolEnd);
        }
    }
}

void TextDocument::updateEntityRanges(const EditOperation& op) {
    int64_t delta = static_cast<int64_t>(op.text.size()) - 
                    static_cast<int64_t>(offsetFromPosition(op.range.end) - offsetFromPosition(op.range.start));
    
    for (auto& entity : m_entities) {
        size_t entityStart = offsetFromPosition(entity.range.start);
        size_t entityEnd = offsetFromPosition(entity.range.end);
        size_t editStart = offsetFromPosition(op.range.start);
        
        if (entityStart >= editStart) {
            entityStart += delta;
            entity.range.start = positionFromOffset(entityStart);
        }
        
        if (entityEnd > editStart) {
            entityEnd += delta;
            entity.range.end = positionFromOffset(entityEnd);
        }
    }
}

void TextDocument::updateHintRanges(const EditOperation& op) {
    int64_t delta = static_cast<int64_t>(op.text.size()) - 
                    static_cast<int64_t>(offsetFromPosition(op.range.end) - offsetFromPosition(op.range.start));
    
    for (auto& hint : m_hints) {
        size_t hintStart = offsetFromPosition(hint.range.start);
        size_t hintEnd = offsetFromPosition(hint.range.end);
        size_t editStart = offsetFromPosition(op.range.start);
        
        if (hintStart >= editStart) {
            hintStart += delta;
            hint.range.start = positionFromOffset(hintStart);
        }
        
        if (hintEnd > editStart) {
            hintEnd += delta;
            hint.range.end = positionFromOffset(hintEnd);
        }
    }
}

// ============================================================================
// ProjectManager Implementation
// ============================================================================

ProjectManager::ProjectManager() : m_startTime(std::chrono::steady_clock::now()) {}

DocumentResult<std::shared_ptr<TextDocument>> ProjectManager::createFile(const std::string& path, DocumentMode mode) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    
    std::string normalizedPath = normalizePath(path);
    
    if (m_openFiles.find(normalizedPath) != m_openFiles.end()) {
        return DocumentResult<std::shared_ptr<TextDocument>>(std::unexpect, DocumentError::FileNotFound);
    }
    
    auto document = std::make_shared<TextDocument>(normalizedPath, mode);
    m_openFiles[normalizedPath] = document;
    notifyWatchers(normalizedPath, "created");
    
    return document;
}

DocumentResult<void> ProjectManager::deleteFile(const std::string& path) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    
    std::string normalizedPath = normalizePath(path);
    
    auto it = m_openFiles.find(normalizedPath);
    if (it != m_openFiles.end()) {
        m_openFiles.erase(it);
    }
    
    try {
        if (fs::exists(normalizedPath)) {
            fs::remove(normalizedPath);
            fs::remove(normalizedPath + ".meta");
        }
        notifyWatchers(normalizedPath, "deleted");
        return DocumentResult<void>({});
    } catch (const std::exception& e) {
        return DocumentResult<void>(std::unexpect, DocumentError::StorageError);
    }
}

DocumentResult<std::shared_ptr<TextDocument>> ProjectManager::openFile(const std::string& path) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    
    std::string normalizedPath = normalizePath(path);
    
    auto it = m_openFiles.find(normalizedPath);
    if (it != m_openFiles.end()) {
        return it->second;
    }
    
    if (!fs::exists(normalizedPath)) {
        return DocumentResult<std::shared_ptr<TextDocument>>(std::unexpect, DocumentError::FileNotFound);
    }
    
    auto document = std::make_shared<TextDocument>(normalizedPath);
    auto loadResult = document->load();
    
    if (!loadResult.has_value()) {
        return DocumentResult<std::shared_ptr<TextDocument>>(std::unexpect, loadResult.error());
    }
    
    m_openFiles[normalizedPath] = document;
    notifyWatchers(normalizedPath, "opened");
    
    return document;
}

DocumentResult<void> ProjectManager::closeFile(const std::string& path) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    
    std::string normalizedPath = normalizePath(path);
    
    auto it = m_openFiles.find(normalizedPath);
    if (it != m_openFiles.end()) {
        if (it->second->isDirty()) {
            auto saveResult = it->second->save();
            if (!saveResult.has_value()) {
                return saveResult;
            }
        }
        m_openFiles.erase(it);
        notifyWatchers(normalizedPath, "closed");
    }
    
    return DocumentResult<void>({});
}

std::vector<std::string> ProjectManager::listFiles() const {
    std::shared_lock<std::shared_mutex> lock(m_projectMutex);
    std::vector<std::string> files;
    files.reserve(m_openFiles.size());
    for (const auto& [path, _] : m_openFiles) {
        files.push_back(path);
    }
    return files;
}

bool ProjectManager::fileExists(const std::string& path) const {
    std::shared_lock<std::shared_mutex> lock(m_projectMutex);
    return m_openFiles.find(normalizePath(path)) != m_openFiles.end();
}

std::vector<ProjectManager::RefactorResult> ProjectManager::renameAcrossProject(
    const std::string& target,
    const std::string& replacement,
    const std::vector<std::string>& filePatterns) {
    
    std::vector<RefactorResult> results;
    
    for (const auto& [path, document] : m_openFiles) {
        // Filter by patterns if specified
        if (!filePatterns.empty()) {
            bool matches = false;
            for (const auto& pattern : filePatterns) {
                if (matchesPattern(path, pattern)) {
                    matches = true;
                    break;
                }
            }
            if (!matches) continue;
        }
        
        RefactorResult result;
        result.filePath = path;
        result.version = document->getVersion();
        
        auto searchResults = document->search(target, true);
        result.occurrencesReplaced = searchResults.size();
        
        // Perform replacements from end to beginning to avoid offset issues
        for (auto it = searchResults.rbegin(); it != searchResults.rend(); ++it) {
            EditOperation op;
            op.type = EditOperationType::Replace;
            op.range = it->range;
            op.text = replacement;
            document->applyEdit(op);
        }
        
        results.push_back(result);
    }
    
    return results;
}

std::vector<ProjectManager::RefactorResult> ProjectManager::searchAndReplace(
    const std::string& searchPattern,
    const std::string& replacement,
    bool useRegex,
    const std::vector<std::string>& filePatterns) {
    
    std::vector<RefactorResult> results;
    
    std::regex regex;
    if (useRegex) {
        try {
            regex = std::regex(searchPattern);
        } catch (const std::regex_error&) {
            return results;
        }
    }
    
    for (const auto& [path, document] : m_openFiles) {
        if (!filePatterns.empty()) {
            bool matches = false;
            for (const auto& pattern : filePatterns) {
                if (matchesPattern(path, pattern)) {
                    matches = true;
                    break;
                }
            }
            if (!matches) continue;
        }
        
        RefactorResult result;
        result.filePath = path;
        result.version = document->getVersion();
        result.occurrencesReplaced = 0;
        
        std::string content;
        {
            auto view = document->getView(0, document->getSize());
            if (view.has_value()) {
                content = view->text;
            } else {
                continue;
            }
        }
        
        if (useRegex) {
            std::smatch match;
            std::string::const_iterator searchStart(content.cbegin());
            while (std::regex_search(searchStart, content.cend(), match, regex)) {
                EditOperation op;
                op.type = EditOperationType::Replace;
                op.range.start = document->positionFromOffset(match.position());
                op.range.end = document->positionFromOffset(match.position() + match.length());
                op.text = std::regex_replace(match.str(), regex, replacement);
                document->applyEdit(op);
                result.occurrencesReplaced++;
                searchStart = match.suffix().first;
            }
        } else {
            size_t pos = 0;
            while ((pos = content.find(searchPattern, pos)) != std::string::npos) {
                EditOperation op;
                op.type = EditOperationType::Replace;
                op.range.start = document->positionFromOffset(pos);
                op.range.end = document->positionFromOffset(pos + searchPattern.size());
                op.text = replacement;
                document->applyEdit(op);
                result.occurrencesReplaced++;
                pos += replacement.size();
            }
        }
        
        results.push_back(result);
    }
    
    return results;
}

void ProjectManager::addIgnoredPattern(const std::string& pattern) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    m_ignoredPatterns.push_back(pattern);
}

void ProjectManager::removeIgnoredPattern(const std::string& pattern) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    auto it = std::find(m_ignoredPatterns.begin(), m_ignoredPatterns.end(), pattern);
    if (it != m_ignoredPatterns.end()) {
        m_ignoredPatterns.erase(it);
    }
}

bool ProjectManager::isIgnored(const std::string& path) const {
    std::shared_lock<std::shared_mutex> lock(m_projectMutex);
    for (const auto& pattern : m_ignoredPatterns) {
        if (matchesPattern(path, pattern)) {
            return true;
        }
    }
    return false;
}

void ProjectManager::watchFile(const std::string& path, FileChangeCallback callback) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    m_fileWatchers[normalizePath(path)].push_back(callback);
}

void ProjectManager::unwatchFile(const std::string& path) {
    std::unique_lock<std::shared_mutex> lock(m_projectMutex);
    m_fileWatchers.erase(normalizePath(path));
}

ProjectManager::ProjectStats ProjectManager::getStats() const {
    std::shared_lock<std::shared_mutex> lock(m_projectMutex);
    ProjectStats stats;
    
    for (const auto& [path, document] : m_openFiles) {
        stats.totalFiles++;
        stats.totalSize += document->getSize();
        
        auto symbols = document->getSymbolsInRange(Range(Position(0,0), Position(999999,0)));
        stats.totalSymbols += symbols.size();
        
        auto hints = document->getHintsInRange(Range(Position(0,0), Position(999999,0)));
        stats.totalHints += hints.size();
    }
    
    auto now = std::chrono::steady_clock::now();
    stats.uptime = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_startTime);
    
    return stats;
}

std::string ProjectManager::normalizePath(const std::string& path) const {
    fs::path normalized(path);
    if (!m_projectRoot.empty() && normalized.is_relative()) {
        normalized = fs::path(m_projectRoot) / normalized;
    }
    return fs::absolute(normalized).string();
}

bool ProjectManager::matchesPattern(const std::string& path, const std::string& pattern) const {
    // Simple wildcard matching
    if (pattern.find('*') == std::string::npos) {
        return path.find(pattern) != std::string::npos;
    }
    
    // Convert wildcard pattern to regex
    std::string regexPattern;
    for (char c : pattern) {
        if (c == '*') regexPattern += ".*";
        else if (c == '?') regexPattern += ".";
        else regexPattern += c;
    }
    
    std::regex re(regexPattern);
    return std::regex_search(path, re);
}

void ProjectManager::notifyWatchers(const std::string& path, const std::string& event) {
    auto it = m_fileWatchers.find(path);
    if (it != m_fileWatchers.end()) {
        for (const auto& callback : it->second) {
            callback(path, event);
        }
    }
}

} // namespace headless
```

### `server/src/server.cpp` - HTTP/WebSocket Server

```cpp
#include "document_store.hpp"
#include <iostream>
#include <memory>
#include <thread>
#include <vector>
#include <optional>

// Assuming use of a web framework like Crow or Pistache
// This is a simplified example using pseudo-code

class HeadlessIDEServer {
private:
    std::unique_ptr<headless::ProjectManager> m_projectManager;
    std::unordered_map<std::string, std::shared_ptr<headless::TextDocument>> m_activeSessions;
    std::shared_mutex m_sessionMutex;
    
    // Authentication
    struct User {
        std::string id;
        std::string role; // "admin", "editor", "viewer"
        std::vector<std::string> permissions;
    };
    
    std::unordered_map<std::string, User> m_users;
    std::unordered_map<std::string, std::string> m_tokens; // token -> userId
    
public:
    HeadlessIDEServer() {
        m_projectManager = std::make_unique<headless::ProjectManager>();
        initializeDefaultUsers();
    }
    
    void start(int port = 8080) {
        std::cout << "Headless IDE Server starting on port " << port << std::endl;
        
        // Setup routes (pseudo-code for clarity)
        setupRoutes();
        
        std::cout << "Server running. Press Ctrl+C to stop." << std::endl;
        // server.run();
    }
    
private:
    void initializeDefaultUsers() {
        User admin;
        admin.id = "admin";
        admin.role = "admin";
        admin.permissions = {"read", "write", "delete", "admin"};
        m_users["admin"] = admin;
    }
    
    std::optional<User> authenticate(const std::string& token) {
        auto it = m_tokens.find(token);
        if (it != m_tokens.end()) {
            auto userIt = m_users.find(it->second);
            if (userIt != m_users.end()) {
                return userIt->second;
            }
        }
        return std::nullopt;
    }
    
    bool hasPermission(const User& user, const std::string& permission) {
        if (user.role == "admin") return true;
        return std::find(user.permissions.begin(), user.permissions.end(), permission) != user.permissions.end();
    }
    
    void setupRoutes() {
        // ========== File Management Routes ==========
        
        // GET /api/files - List all files
        // GET /api/files/:path - Get file view
        // POST /api/files/:path - Create/Update file
        // DELETE /api/files/:path - Delete file
        // POST /api/files/:path/edit - Apply edit operation
        // POST /api/files/:path/save - Save file
        
        // GET /api/files/:path/view - Get partial view with query params: start, length, includeMetadata
        
        // ========== Metadata Routes ==========
        
        // POST /api/files/:path/entities - Add entity
        // DELETE /api/files/:path/entities/:id - Remove entity
        // GET /api/files/:path/entities - Get entities in range
        
        // POST /api/files/:path/hints - Add hint
        // DELETE /api/files/:path/hints/:id - Remove hint
        // DELETE /api/files/:path/hints - Clear all hints
        
        // POST /api/files/:path/symbols - Add symbol
        // DELETE /api/files/:path/symbols/:id - Remove symbol
        // DELETE /api/files/:path/symbols - Clear all symbols
        // GET /api/files/:path/symbols - Get symbols
        
        // ========== Project Operations ==========
        
        // POST /api/project/rename - Rename across project
        // POST /api/project/search-replace - Search and replace
        // GET /api/project/stats - Get project statistics
        
        // ========== Undo/Redo ==========
        
        // POST /api/files/:path/undo - Undo last operation
        // POST /api/files/:path/redo - Redo last operation
        
        // ========== Summary and Minimap ==========
        
        // GET /api/files/:path/summary - Get document summary
        // GET /api/files/:path/minimap - Get minimap
        
        // ========== Search ==========
        
        // GET /api/files/:path/search?q=pattern&caseSensitive=true - Search in document
    }
    
    // Example handler for getting a file view
    void handleGetFileView(const std::string& token, const std::string& path, 
                          size_t start, size_t length, bool includeMetadata) {
        auto user = authenticate(token);
        if (!user || !hasPermission(*user, "read")) {
            // Return 401 Unauthorized
            return;
        }
        
        auto file = m_projectManager->openFile(path);
        if (!file.has_value()) {
            // Return 404 Not Found
            return;
        }
        
        auto view = file.value()->getView(start, length, includeMetadata);
        if (!view.has_value()) {
            // Return 400 Bad Request
            return;
        }
        
        // Return JSON response with view
        // {
        //   "text": "...",
        //   "entities": [...],
        //   "hints": [...],
        //   "symbols": [...],
        //   "version": 123,
        //   "totalSize": 10000,
        //   "isPartial": true
        // }
    }
    
    // Example handler for applying an edit
    void handleApplyEdit(const std::string& token, const std::string& path, 
                        const headless::EditOperation& operation) {
        auto user = authenticate(token);
        if (!user || !hasPermission(*user, "write")) {
            // Return 401 Unauthorized
            return;
        }
        
        auto file = m_projectManager->openFile(path);
        if (!file.has_value()) {
            // Return 404 Not Found
            return;
        }
        
        // Audit log
        logAudit(user->id, "edit", path, operation.type);
        
        auto result = file.value()->applyEdit(operation);
        if (!result.has_value()) {
            // Return 400 Bad Request with error
            return;
        }
        
        // Return 200 OK with new version
        // { "newVersion": 124, "success": true }
    }
    
    void logAudit(const std::string& userId, const std::string& action, 
                  const std::string& path, headless::EditOperationType type) {
        // Log to file or database
        std::cout << "[AUDIT] User: " << userId 
                  << ", Action: " << action
                  << ", Path: " << path
                  << ", Type: " << static_cast<int>(type)
                  << ", Time: " << std::chrono::system_clock::now().time_since_epoch().count()
                  << std::endl;
    }
};
```

## 2. Client Module - TypeScript/JavaScript Client

### `client/src/HeadlessIDEClient.ts`

```typescript
/**
 * Headless IDE Client
 * By Anthony Matarazzo (c) 2026
 * 
 * TypeScript client for interacting with the Headless IDE backend.
 * Provides efficient partial document views, metadata management,
 * and real-time editing capabilities.
 */

// ============================================================================
// Type Definitions
// ============================================================================

export enum DocumentMode {
    PlainText = 0,
    Monospaced = 1,
    RichText = 2,
    Markdown = 3,
    Code = 4
}

export enum EntityType {
    Highlight = 0,
    Bold = 1,
    Italic = 2,
    Underline = 3,
    Strikethrough = 4,
    Comment = 5,
    Link = 6
}

export enum HintType {
    Info = 0,
    Warning = 1,
    Error = 2,
    Custom = 3,
    Suggestion = 4,
    Deprecated = 5
}

export enum EditOperationType {
    Insert = 0,
    Delete = 1,
    Replace = 2
}

// ============================================================================
// Data Interfaces
// ============================================================================

export interface Position {
    line: number;
    column: number;
}

export interface Range {
    start: Position;
    end: Position;
}

export interface Entity {
    id: string;
    type: EntityType;
    range: Range;
    value: string;
    metadata: Record<string, string>;
    createdAt: Date;
    userId?: string;
}

export interface Hint {
    id: string;
    type: HintType;
    range: Range;
    message: string;
    source?: string;
    fix?: string;
    createdAt: Date;
    userId?: string;
}

export interface Symbol {
    id: string;
    name: string;
    kind: string;
    range: Range;
    selectionRange: Range;
    children: Symbol[];
    details: Record<string, string>;
}

export interface EditOperation {
    type: EditOperationType;
    range: Range;
    text: string;
    entities: Entity[];
    userId?: string;
    timestamp: Date;
}

export interface DocumentView {
    text: string;
    entities: Entity[];
    hints: Hint[];
    symbols: Symbol[];
    version: number;
    totalSize: number;
    visibleRange: Range;
    isPartial: boolean;
}

export interface EditResult {
    newVersion: number;
    invalidatedRanges: Range[];
    success: boolean;
    errorMessage?: string;
}

export interface SearchResult {
    range: Range;
    context: string;
    lineNumber: number;
}

export interface DocumentSummary {
    visual: string;
    hintPositions: number[];
    entityPositions: number[];
    totalLines: number;
}

export interface RefactorResult {
    filePath: string;
    version: number;
    occurrencesReplaced: number;
}

export interface ProjectStats {
    totalFiles: number;
    totalSize: number;
    totalLines: number;
    totalSymbols: number;
    totalHints: number;
    uptime: number;
}

// ============================================================================
// Configuration
// ============================================================================

export interface ClientConfig {
    baseUrl: string;
    authToken?: string;
    timeout?: number;
    retryAttempts?: number;
    retryDelay?: number;
}

// ============================================================================
// Error Handling
// ============================================================================

export class HeadlessIDEError extends Error {
    constructor(
        public statusCode: number,
        public code: string,
        message: string
    ) {
        super(message);
        this.name = 'HeadlessIDEError';
    }
}

// ============================================================================
// Cache Manager
// ============================================================================

class ViewCache {
    private cache: Map<string, { view: DocumentView; timestamp: number }> = new Map();
    private maxSize: number;
    private ttl: number;
    
    constructor(maxSize: number = 100, ttl: number = 30000) {
        this.maxSize = maxSize;
        this.ttl = ttl;
    }
    
    getKey(path: string, start: number, length: number): string {
        return `${path}:${start}:${length}`;
    }
    
    get(path: string, start: number, length: number): DocumentView | null {
        const key = this.getKey(path, start, length);
        const entry = this.cache.get(key);
        
        if (!entry) return null;
        
        if (Date.now() - entry.timestamp > this.ttl) {
            this.cache.delete(key);
            return null;
        }
        
        return entry.view;
    }
    
    set(path: string, start: number, length: number, view: DocumentView): void {
        if (this.cache.size >= this.maxSize) {
            // Remove oldest entry
            let oldestKey: string | null = null;
            let oldestTime = Date.now();
            
            for (const [key, entry] of this.cache.entries()) {
                if (entry.timestamp < oldestTime) {
                    oldestTime = entry.timestamp;
                    oldestKey = key;
                }
            }
            
            if (oldestKey) {
                this.cache.delete(oldestKey);
            }
        }
        
        const key = this.getKey(path, start, length);
        this.cache.set(key, { view, timestamp: Date.now() });
    }
    
    invalidate(path: string): void {
        for (const [key] of this.cache.entries()) {
            if (key.startsWith(path)) {
                this.cache.delete(key);
            }
        }
    }
    
    clear(): void {
        this.cache.clear();
    }
}

// ============================================================================
// Main Client Class
// ============================================================================

export class HeadlessIDEClient {
    private config: ClientConfig;
    private cache: ViewCache;
    private eventListeners: Map<string, Set<Function>> = new Map();
    private pendingRequests: Map<string, Promise<any>> = new Map();
    private versionCache: Map<string, number> = new Map();
    
    constructor(config: ClientConfig) {
        this.config = {
            timeout: 30000,
            retryAttempts: 3,
            retryDelay: 1000,
            ...config
        };
        this.cache = new ViewCache();
    }
    
    // ============================================================================
    // Authentication
    // ============================================================================
    
    setAuthToken(token: string): void {
        this.config.authToken = token;
    }
    
    clearAuthToken(): void {
        this.config.authToken = undefined;
    }
    
    // ============================================================================
    // Core HTTP Methods
    // ============================================================================
    
    private async request<T>(
        method: string,
        endpoint: string,
        body?: any,
        retryCount: number = 0
    ): Promise<T> {
        const url = `${this.config.baseUrl}${endpoint}`;
        const requestId = `${method}:${endpoint}:${JSON.stringify(body)}`;
        
        // Deduplicate concurrent requests
        if (this.pendingRequests.has(requestId)) {
            return this.pendingRequests.get(requestId) as Promise<T>;
        }
        
        const promise = (async () => {
            const controller = new AbortController();
            const timeoutId = setTimeout(() => controller.abort(), this.config.timeout);
            
            try {
                const headers: HeadersInit = {
                    'Content-Type': 'application/json',
                };
                
                if (this.config.authToken) {
                    headers['Authorization'] = `Bearer ${this.config.authToken}`;
                }
                
                const response = await fetch(url, {
                    method,
                    headers,
                    body: body ? JSON.stringify(body) : undefined,
                    signal: controller.signal
                });
                
                clearTimeout(timeoutId);
                
                if (!response.ok) {
                    const errorData = await response.json().catch(() => ({}));
                    throw new HeadlessIDEError(
                        response.status,
                        errorData.code || 'UNKNOWN_ERROR',
                        errorData.message || `HTTP ${response.status}`
                    );
                }
                
                if (response.status === 204) {
                    return {} as T;
                }
                
                return await response.json() as T;
                
            } catch (error: any) {
                clearTimeout(timeoutId);
                
                if (error.name === 'AbortError') {
                    throw new HeadlessIDEError(408, 'TIMEOUT', 'Request timeout');
                }
                
                // Retry logic
                if (retryCount < (this.config.retryAttempts || 0)) {
                    await new Promise(resolve => setTimeout(resolve, this.config.retryDelay));
                    return this.request<T>(method, endpoint, body, retryCount + 1);
                }
                
                throw error;
            } finally {
                this.pendingRequests.delete(requestId);
            }
        })();
        
        this.pendingRequests.set(requestId, promise);
        return promise;
    }
    
    private async get<T>(endpoint: string): Promise<T> {
        return this.request<T>('GET', endpoint);
    }
    
    private async post<T>(endpoint: string, body?: any): Promise<T> {
        return this.request<T>('POST', endpoint, body);
    }
    
    private async put<T>(endpoint: string, body?: any): Promise<T> {
        return this.request<T>('PUT', endpoint, body);
    }
    
    private async delete<T>(endpoint: string): Promise<T> {
        return this.request<T>('DELETE', endpoint);
    }
    
    // ============================================================================
    // Event System
    // ============================================================================
    
    on(event: string, callback: Function): void {
        if (!this.eventListeners.has(event)) {
            this.eventListeners.set(event, new Set());
        }
        this.eventListeners.get(event)!.add(callback);
    }
    
    off(event: string, callback: Function): void {
        this.eventListeners.get(event)?.delete(callback);
    }
    
    private emit(event: string, ...args: any[]): void {
        this.eventListeners.get(event)?.forEach(callback => {
            try {
                callback(...args);
            } catch (error) {
                console.error(`Error in event listener for ${event}:`, error);
            }
        });
    }
    
    // ============================================================================
    // File Management
    // ============================================================================
    
    async listFiles(): Promise<string[]> {
        return this.get<string[]>('/api/files');
    }
    
    async createFile(path: string, mode: DocumentMode = DocumentMode.PlainText): Promise<void> {
        await this.post(`/api/files/${encodeURIComponent(path)}`, { mode });
        this.emit('file:created', path);
    }
    
    async deleteFile(path: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}`);
        this.cache.invalidate(path);
        this.versionCache.delete(path);
        this.emit('file:deleted', path);
    }
    
    async saveFile(path: string): Promise<void> {
        await this.post(`/api/files/${encodeURIComponent(path)}/save`);
        this.emit('file:saved', path);
    }
    
    // ============================================================================
    // Document Views (Partial loading for efficiency)
    // ============================================================================
    
    async getView(
        path: string,
        startOffset: number = 0,
        length: number = 10000,
        includeMetadata: boolean = true,
        useCache: boolean = true
    ): Promise<DocumentView> {
        // Check cache
        if (useCache) {
            const cached = this.cache.get(path, startOffset, length);
            if (cached) {
                return cached;
            }
        }
        
        const queryParams = new URLSearchParams({
            start: startOffset.toString(),
            length: length.toString(),
            includeMetadata: includeMetadata.toString()
        });
        
        const view = await this.get<DocumentView>(
            `/api/files/${encodeURIComponent(path)}/view?${queryParams}`
        );
        
        // Update version cache
        this.versionCache.set(path, view.version);
        
        // Cache the view
        if (useCache) {
            this.cache.set(path, startOffset, length, view);
        }
        
        this.emit('view:fetched', path, view);
        
        return view;
    }
    
    async getViewByRange(
        path: string,
        range: Range,
        includeMetadata: boolean = true
    ): Promise<DocumentView> {
        return this.post<DocumentView>(`/api/files/${encodeURIComponent(path)}/view-range`, {
            range,
            includeMetadata
        });
    }
    
    // ============================================================================
    // Edit Operations
    // ============================================================================
    
    async applyEdit(path: string, operation: EditOperation): Promise<EditResult> {
        const result = await this.post<EditResult>(
            `/api/files/${encodeURIComponent(path)}/edit`,
            operation
        );
        
        // Invalidate cache for this file
        this.cache.invalidate(path);
        
        // Update version cache
        this.versionCache.set(path, result.newVersion);
        
        this.emit('edit:applied', path, operation, result);
        
        return result;
    }
    
    async insertText(path: string, position: Position, text: string): Promise<EditResult> {
        const operation: EditOperation = {
            type: EditOperationType.Insert,
            range: { start: position, end: position },
            text,
            entities: [],
            timestamp: new Date()
        };
        return this.applyEdit(path, operation);
    }
    
    async deleteText(path: string, range: Range): Promise<EditResult> {
        const operation: EditOperation = {
            type: EditOperationType.Delete,
            range,
            text: '',
            entities: [],
            timestamp: new Date()
        };
        return this.applyEdit(path, operation);
    }
    
    async replaceText(path: string, range: Range, text: string): Promise<EditResult> {
        const operation: EditOperation = {
            type: EditOperationType.Replace,
            range,
            text,
            entities: [],
            timestamp: new Date()
        };
        return this.applyEdit(path, operation);
    }
    
    // ============================================================================
    // Undo/Redo
    // ============================================================================
    
    async undo(path: string): Promise<EditResult> {
        const result = await this.post<EditResult>(`/api/files/${encodeURIComponent(path)}/undo`);
        this.cache.invalidate(path);
        this.versionCache.set(path, result.newVersion);
        this.emit('edit:undone', path, result);
        return result;
    }
    
    async redo(path: string): Promise<EditResult> {
        const result = await this.post<EditResult>(`/api/files/${encodeURIComponent(path)}/redo`);
        this.cache.invalidate(path);
        this.versionCache.set(path, result.newVersion);
        this.emit('edit:redone', path, result);
        return result;
    }
    
    async canUndo(path: string): Promise<boolean> {
        return this.get<boolean>(`/api/files/${encodeURIComponent(path)}/can-undo`);
    }
    
    async canRedo(path: string): Promise<boolean> {
        return this.get<boolean>(`/api/files/${encodeURIComponent(path)}/can-redo`);
    }
    
    // ============================================================================
    // Entity Management
    // ============================================================================
    
    async addEntity(path: string, entity: Omit<Entity, 'id' | 'createdAt'>): Promise<Entity> {
        const newEntity = await this.post<Entity>(`/api/files/${encodeURIComponent(path)}/entities`, entity);
        this.cache.invalidate(path);
        this.emit('entity:added', path, newEntity);
        return newEntity;
    }
    
    async removeEntity(path: string, entityId: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}/entities/${entityId}`);
        this.cache.invalidate(path);
        this.emit('entity:removed', path, entityId);
    }
    
    async getEntitiesInRange(path: string, range: Range): Promise<Entity[]> {
        return this.post<Entity[]>(`/api/files/${encodeURIComponent(path)}/entities/range`, { range });
    }
    
    // ============================================================================
    // Hint Management
    // ============================================================================
    
    async addHint(path: string, hint: Omit<Hint, 'id' | 'createdAt'>): Promise<Hint> {
        const newHint = await this.post<Hint>(`/api/files/${encodeURIComponent(path)}/hints`, hint);
        this.cache.invalidate(path);
        this.emit('hint:added', path, newHint);
        return newHint;
    }
    
    async removeHint(path: string, hintId: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}/hints/${hintId}`);
        this.cache.invalidate(path);
        this.emit('hint:removed', path, hintId);
    }
    
    async clearHints(path: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}/hints`);
        this.cache.invalidate(path);
        this.emit('hints:cleared', path);
    }
    
    async getHintsInRange(path: string, range: Range): Promise<Hint[]> {
        return this.post<Hint[]>(`/api/files/${encodeURIComponent(path)}/hints/range`, { range });
    }
    
    // ============================================================================
    // Symbol Management
    // ============================================================================
    
    async addSymbol(path: string, symbol: Omit<Symbol, 'id'>): Promise<Symbol> {
        const newSymbol = await this.post<Symbol>(`/api/files/${encodeURIComponent(path)}/symbols`, symbol);
        this.cache.invalidate(path);
        this.emit('symbol:added', path, newSymbol);
        return newSymbol;
    }
    
    async removeSymbol(path: string, symbolId: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}/symbols/${symbolId}`);
        this.cache.invalidate(path);
        this.emit('symbol:removed', path, symbolId);
    }
    
    async clearSymbols(path: string): Promise<void> {
        await this.delete(`/api/files/${encodeURIComponent(path)}/symbols`);
        this.cache.invalidate(path);
        this.emit('symbols:cleared', path);
    }
    
    async getSymbols(path: string): Promise<Symbol[]> {
        return this.get<Symbol[]>(`/api/files/${encodeURIComponent(path)}/symbols`);
    }
    
    async getSymbolsByKind(path: string, kind: string): Promise<Symbol[]> {
        return this.get<Symbol[]>(`/api/files/${encodeURIComponent(path)}/symbols/kind/${kind}`);
    }
    
    // ============================================================================
    // Summary and Minimap
    // ============================================================================
    
    async getSummary(path: string, resolution: number = 100): Promise<DocumentSummary> {
        return this.get<DocumentSummary>(
            `/api/files/${encodeURIComponent(path)}/summary?resolution=${resolution}`
        );
    }
    
    async getMinimap(path: string, height: number = 50): Promise<string> {
        return this.get<string>(
            `/api/files/${encodeURIComponent(path)}/minimap?height=${height}`
        );
    }
    
    // ============================================================================
    // Search
    // ============================================================================
    
    async searchInDocument(
        path: string,
        pattern: string,
        caseSensitive: boolean = false
    ): Promise<SearchResult[]> {
        const queryParams = new URLSearchParams({
            q: pattern,
            caseSensitive: caseSensitive.toString()
        });
        return this.get<SearchResult[]>(
            `/api/files/${encodeURIComponent(path)}/search?${queryParams}`
        );
    }
    
    // ============================================================================
    // Project Operations
    // ============================================================================
    
    async renameAcrossProject(
        target: string,
        replacement: string,
        filePatterns: string[] = []
    ): Promise<RefactorResult[]> {
        return this.post<RefactorResult[]>('/api/project/rename', {
            target,
            replacement,
            filePatterns
        });
    }
    
    async searchAndReplace(
        searchPattern: string,
        replacement: string,
        useRegex: boolean = false,
        filePatterns: string[] = []
    ): Promise<RefactorResult[]> {
        return this.post<RefactorResult[]>('/api/project/search-replace', {
            searchPattern,
            replacement,
            useRegex,
            filePatterns
        });
    }
    
    async getProjectStats(): Promise<ProjectStats> {
        return this.get<ProjectStats>('/api/project/stats');
    }
    
    // ============================================================================
    // Version Tracking
    // ============================================================================
    
    async getVersion(path: string): Promise<number> {
        // Check cache first
        if (this.versionCache.has(path)) {
            return this.versionCache.get(path)!;
        }
        
        const version = await this.get<number>(`/api/files/${encodeURIComponent(path)}/version`);
        this.versionCache.set(path, version);
        return version;
    }
    
    async isUpToDate(path: string, localVersion: number): Promise<boolean> {
        const serverVersion = await this.getVersion(path);
        return localVersion === serverVersion;
    }
    
    // ============================================================================
    // Utility Methods
    // ============================================================================
    
    clearCache(): void {
        this.cache.clear();
    }
    
    invalidateFile(path: string): void {
        this.cache.invalidate(path);
        this.versionCache.delete(path);
    }
    
    // ============================================================================
    // WebSocket Connection (for real-time updates)
    // ============================================================================
    
    private ws: WebSocket | null = null;
    private reconnectAttempts: number = 0;
    
    connectWebSocket(): void {
        const wsUrl = this.config.baseUrl.replace('http', 'ws') + '/ws';
        this.ws = new WebSocket(wsUrl);
        
        this.ws.onopen = () => {
            console.log('WebSocket connected');
            this.reconnectAttempts = 0;
            this.emit('ws:connected');
            
            // Authenticate
            if (this.config.authToken) {
                this.ws?.send(JSON.stringify({
                    type: 'auth',
                    token: this.config.authToken
                }));
            }
        };
        
        this.ws.onmessage = (event) => {
            try {
                const data = JSON.parse(event.data);
                this.handleWebSocketMessage(data);
            } catch (error) {
                console.error('Failed to parse WebSocket message:', error);
            }
        };
        
        this.ws.onerror = (error) => {
            console.error('WebSocket error:', error);
            this.emit('ws:error', error);
        };
        
        this.ws.onclose = () => {
            console.log('WebSocket disconnected');
            this.emit('ws:disconnected');
            
            // Attempt reconnection
            if (this.reconnectAttempts < 10) {
                setTimeout(() => {
                    this.reconnectAttempts++;
                    this.connectWebSocket();
                }, 1000 * Math.min(30, Math.pow(2, this.reconnectAttempts)));
            }
        };
    }
    
    private handleWebSocketMessage(message: any): void {
        switch (message.type) {
            case 'document:updated':
                this.cache.invalidate(message.path);
                this.versionCache.set(message.path, message.version);
                this.emit('document:updated', message.path, message.version);
                break;
                
            case 'hint:added':
                this.emit('hint:added', message.path, message.hint);
                break;
                
            case 'entity:added':
                this.emit('entity:added', message.path, message.entity);
                break;
                
            case 'symbol:added':
                this.emit('symbol:added', message.path, message.symbol);
                break;
                
            default:
                console.log('Unknown WebSocket message:', message);
        }
    }
    
    disconnectWebSocket(): void {
        if (this.ws) {
            this.ws.close();
            this.ws = null;
        }
    }
}
```

### `client/src/EditorAdapter.ts` - Framework Integration

```typescript
/**
 * Editor Adapter for Monaco (VSCode) Editor
 * Provides seamless integration with the Headless IDE backend
 */

import { HeadlessIDEClient, DocumentView, Range, Position, Hint, Entity } from './HeadlessIDEClient';
import * as monaco from 'monaco-editor';

export class MonacoEditorAdapter {
    private client: HeadlessIDEClient;
    private editor: monaco.editor.IStandaloneCodeEditor;
    private currentPath: string = '';
    private currentVersion: number = 0;
    private isUpdating: boolean = false;
    private decorationIds: string[] = [];
    private pendingEdits: Map<string, () => void> = new Map();
    
    constructor(client: HeadlessIDEClient, editor: monaco.editor.IStandaloneCodeEditor) {
        this.client = client;
        this.editor = editor;
        this.setupEditorListeners();
        this.setupClientListeners();
    }
    
    private setupEditorListeners(): void {
        // Handle content changes
        this.editor.onDidChangeModelContent((event) => {
            if (this.isUpdating) return;
            
            // Batch edits for performance
            for (const change of event.changes) {
                const range: Range = {
                    start: {
                        line: change.range.startLineNumber,
                        column: change.range.startColumn
                    },
                    end: {
                        line: change.range.endLineNumber,
                        column: change.range.endColumn
                    }
                };
                
                const operation = {
                    type: change.text ? (change.rangeLength > 0 ? 'replace' : 'insert') as any : 'delete',
                    range,
                    text: change.text,
                    entities: [],
                    timestamp: new Date()
                };
                
                this.client.applyEdit(this.currentPath, operation).catch(error => {
                    console.error('Failed to apply edit:', error);
                    // Revert local change
                    this.revertToServerVersion();
                });
            }
        });
        
        // Handle cursor position for hint display
        this.editor.onDidChangeCursorPosition((event) => {
            this.updateHintsAtPosition(event.position);
        });
        
        // Handle scrolling for partial view loading
        this.editor.onDidScrollChange(() => {
            this.loadVisibleRange();
        });
    }
    
    private setupClientListeners(): void {
        this.client.on('document:updated', (path: string, version: number) => {
            if (path === this.currentPath && version !== this.currentVersion) {
                this.loadDocument();
            }
        });
        
        this.client.on('hint:added', (path: string, hint: Hint) => {
            if (path === this.currentPath) {
                this.updateDecorations();
            }
        });
        
        this.client.on('hint:removed', (path: string) => {
            if (path === this.currentPath) {
                this.updateDecorations();
            }
        });
    }
    
    async openDocument(path: string): Promise<void> {
        this.currentPath = path;
        await this.loadDocument();
    }
    
    private async loadDocument(): Promise<void> {
        // Get visible range for partial loading
        const visibleRange = this.getVisibleRange();
        
        // Load view for visible range plus buffer
        const buffer = 50; // lines above and below
        const startLine = Math.max(1, visibleRange.startLine - buffer);
        const endLine = visibleRange.endLine + buffer;
        
        const view = await this.client.getViewByRange(this.currentPath, {
            start: { line: startLine, column: 1 },
            end: { line: endLine, column: 1 }
        });
        
        this.isUpdating = true;
        
        // Update editor content
        const model = this.editor.getModel();
        if (model) {
            model.setValue(view.text);
        }
        
        this.currentVersion = view.version;
        this.isUpdating = false;
        
        // Update decorations
        this.updateDecorations();
    }
    
    private async loadVisibleRange(): Promise<void> {
        const visibleRange = this.getVisibleRange();
        const buffer = 20;
        
        const view = await this.client.getViewByRange(this.currentPath, {
            start: { line: Math.max(1, visibleRange.startLine - buffer), column: 1 },
            end: { line: visibleRange.endLine + buffer, column: 1 }
        });
        
        // Only update if version matches
        if (view.version === this.currentVersion) {
            // Update only the visible portion if needed
            // Monaco handles this efficiently
        }
    }
    
    private getVisibleRange(): { startLine: number; endLine: number } {
        const visibleRanges = this.editor.getVisibleRanges();
        if (visibleRanges.length === 0) {
            return { startLine: 1, endLine: 1 };
        }
        
        return {
            startLine: visibleRanges[0].startLineNumber,
            endLine: visibleRanges[0].endLineNumber
        };
    }
    
    private updateDecorations(): void {
        // Clear old decorations
        this.decorationIds = this.editor.deltaDecorations(this.decorationIds, []);
        
        const newDecorations: monaco.editor.IModelDeltaDecoration[] = [];
        
        // Add hint decorations
        this.client.getHintsInRange(this.currentPath, {
            start: { line: 1, column: 1 },
            end: { line: 999999, column: 1 }
        }).then(hints => {
            for (const hint of hints) {
                newDecorations.push({
                    range: new monaco.Range(
                        hint.range.start.line,
                        hint.range.start.column,
                        hint.range.end.line,
                        hint.range.end.column
                    ),
                    options: {
                        inlineClassName: `hint-${HintType[hint.type].toLowerCase()}`,
                        hoverMessage: { value: hint.message },
                        glyphMarginClassName: 'hint-glyph'
                    }
                });
            }
            
            this.decorationIds = this.editor.deltaDecorations(this.decorationIds, newDecorations);
        });
    }
    
    private updateHintsAtPosition(position: monaco.Position): void {
        // Show hint tooltip at cursor position
        this.client.getHintsInRange(this.currentPath, {
            start: { line: position.lineNumber, column: position.column },
            end: { line: position.lineNumber, column: position.column + 1 }
        }).then(hints => {
            if (hints.length > 0) {
                // Display hint in status bar or tooltip
                this.showHintMessage(hints[0]);
            }
        });
    }
    
    private showHintMessage(hint: Hint): void {
        // Implementation for showing hint in UI
        console.log(`Hint: ${hint.message}`);
    }
    
    private async revertToServerVersion(): Promise<void> {
        await this.loadDocument();
    }
    
    async save(): Promise<void> {
        await this.client.saveFile(this.currentPath);
    }
    
    async undo(): Promise<void> {
        await this.client.undo(this.currentPath);
        await this.loadDocument();
    }
    
    async redo(): Promise<void> {
        await this.client.redo(this.currentPath);
        await this.loadDocument();
    }
    
    dispose(): void {
        this.client.disconnectWebSocket();
    }
}
```

## 3. Build Configuration

### `CMakeLists.txt` (Server)

```cmake
cmake_minimum_required(VERSION 3.20)
project(HeadlessIDEServer VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Options
option(BUILD_TESTS "Build tests" ON)
option(ENABLE_SSL "Enable SSL support" ON)

# Find packages
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(CURL REQUIRED)

# Include directories
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src)

# Source files
set(SOURCES
    src/document_store.cpp
    src/server.cpp
    src/main.cpp
)

# Header files
set(HEADERS
    include/document_store.hpp
)

# Executable
add_executable(headless-ide-server ${SOURCES} ${HEADERS})

target_link_libraries(headless-ide-server
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
    CURL::libcurl
)

# Compiler options
target_compile_options(headless-ide-server PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -O3
    -DNDEBUG
)

# Install
install(TARGETS headless-ide-server DESTINATION bin)
install(FILES ${HEADERS} DESTINATION include/headless)

# Tests
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
```

### `package.json` (Client)

```json
{
  "name": "@headless-ide/client",
  "version": "1.0.0",
  "description": "Headless IDE TypeScript Client",
  "main": "dist/index.js",
  "types": "dist/index.d.ts",
  "scripts": {
    "build": "tsc",
    "build:watch": "tsc --watch",
    "test": "jest",
    "lint": "eslint src --ext .ts",
    "prepublishOnly": "npm run build"
  },
  "keywords": [
    "ide",
    "headless",
    "editor",
    "typescript",
    "client"
  ],
  "author": "Anthony Matarazzo",
  "license": "MIT",
  "devDependencies": {
    "@types/jest": "^29.5.0",
    "@types/node": "^20.0.0",
    "@typescript-eslint/eslint-plugin": "^6.0.0",
    "@typescript-eslint/parser": "^6.0.0",
    "eslint": "^8.40.0",
    "jest": "^29.5.0",
    "ts-jest": "^29.1.0",
    "typescript": "^5.0.0"
  },
  "dependencies": {
    "monaco-editor": "^0.39.0"
  },
  "files": [
    "dist/**/*",
    "README.md"
  ],
  "repository": {
    "type": "git",
    "url": "https://github.com/headless-ide/client"
  }
}
```

### `tsconfig.json` (Client)

```json
{
  "compilerOptions": {
    "target": "ES2020",
    "module": "commonjs",
    "lib": ["ES2020", "DOM"],
    "declaration": true,
    "outDir": "./dist",
    "rootDir": "./src",
    "strict": true,
    "esModuleInterop": true,
    "skipLibCheck": true,
    "forceConsistentCasingInFileNames": true,
    "moduleResolution": "node",
    "resolveJsonModule": true,
    "sourceMap": true
  },
  "include": ["src/**/*"],
  "exclude": ["node_modules", "dist", "tests"]
}
```

## 4. Docker Configuration

### `Dockerfile`

```dockerfile
# Build stage
FROM ubuntu:22.04 AS builder

RUN apt-get update && apt-get install -y \
    cmake \
    build-essential \
    libssl-dev \
    libcurl4-openssl-dev \
    git \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /build

COPY server/CMakeLists.txt .
COPY server/src ./src
COPY server/include ./include

RUN mkdir build && cd build && \
    cmake .. && \
    make -j$(nproc)

# Runtime stage
FROM ubuntu:22.04

RUN apt-get update && apt-get install -y \
    libssl3 \
    libcurl4 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY --from=builder /build/build/headless-ide-server /app/
COPY --from=builder /build/include /app/include

EXPOSE 8080

USER nobody

ENTRYPOINT ["/app/headless-ide-server"]
```

### `docker-compose.yml`

```yaml
version: '3.8'

services:
  headless-ide-server:
    build: .
    ports:
      - "8080:8080"
    environment:
      - PROJECT_ROOT=/data
      - LOG_LEVEL=info
      - MAX_FILE_SIZE=104857600
    volumes:
      - ./data:/data
      - ./logs:/var/log/headless-ide
    restart: unless-stopped
    healthcheck:
      test: ["CMD", "curl", "-f", "http://localhost:8080/health"]
      interval: 30s
      timeout: 10s
      retries: 3

  redis:
    image: redis:7-alpine
    ports:
      - "6379:6379"
    volumes:
      - redis-data:/data
    restart: unless-stopped

  postgres:
    image: postgres:15-alpine
    environment:
      - POSTGRES_DB=headless_ide
      - POSTGRES_USER=headless
      - POSTGRES_PASSWORD=${DB_PASSWORD}
    volumes:
      - postgres-data:/var/lib/postgresql/data
    restart: unless-stopped

volumes:
  redis-data:
  postgres-data:
```

## 5. Usage Examples

### Server Startup

```bash
# Build and run with Docker
docker-compose up -d

# Or build and run locally
mkdir build && cd build
cmake ..
make -j4
./headless-ide-server --port 8080 --project-root /path/to/projects
```

### Client Usage

```typescript
import { HeadlessIDEClient, MonacoEditorAdapter } from '@headless-ide/client';
import * as monaco from 'monaco-editor';

// Initialize client
const client = new HeadlessIDEClient({
    baseUrl: 'http://localhost:8080',
    authToken: 'your-auth-token'
});

// Connect for real-time updates
client.connectWebSocket();

// Create Monaco editor
const editor = monaco.editor.create(document.getElementById('editor')!, {
    value: '',
    language: 'typescript',
    theme: 'vs-dark'
});

// Create adapter
const adapter = new MonacoEditorAdapter(client, editor);

// Open a document
await adapter.openDocument('/projects/my-app/src/index.ts');

// Add a hint
await client.addHint('/projects/my-app/src/index.ts', {
    type: HintType.Warning,
    range: {
        start: { line: 10, column: 5 },
        end: { line: 10, column: 15 }
    },
    message: 'Consider using const instead of let',
    source: 'linter'
});

// Search across project
const results = await client.searchAndReplace(
    'oldFunctionName',
    'newFunctionName',
    false,
    ['*.ts', '*.tsx']
);

console.log(`Replaced in ${results.length} files`);
```

## Security Configuration

### `server/src/security.cpp` (Snippet)

```cpp
class SecurityManager {
private:
    std::unordered_map<std::string, std::string> m_rateLimits;
    std::chrono::steady_clock::time_point m_lastReset;
    
public:
    bool checkRateLimit(const std::string& userId, const std::string& operation) {
        auto now = std::chrono::steady_clock::now();
        if (now - m_lastReset > std::chrono::minutes(1)) {
            m_rateLimits.clear();
            m_lastReset = now;
        }
        
        std::string key = userId + ":" + operation;
        int count = ++m_rateLimits[key];
        
        // Max 100 operations per minute per user per operation type
        return count <= 100;
    }
    
    bool sanitizeInput(const std::string& input) {
        // Prevent injection attacks
        static const std::vector<std::string> dangerous = {
            "<script", "javascript:", "onload=", "onerror="
        };
        
        for (const auto& pattern : dangerous) {
            if (input.find(pattern) != std::string::npos) {
                return false;
            }
        }
        return true;
    }
    
    std::string sanitizePath(const std::string& path) {
        // Prevent path traversal
        std::string result = path;
        size_t pos;
        while ((pos = result.find("..")) != std::string::npos) {
            result.replace(pos, 2, "");
        }
        return result;
    }
};
```
