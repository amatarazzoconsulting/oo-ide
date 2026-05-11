#ifndef HEADLESS_IDE_PROJECT_H
#define HEADLESS_IDE_PROJECT_H

#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <atomic>
#include <algorithm>

enum class DocumentMode { PlainText, Monospaced, RichText };
enum class EntityType { Highlight, Bold, Italic, Underline };
enum class HintType { Info, Warning, Error, Custom };

struct Entity {
    EntityType type;
    size_t offset;
    size_t length;
    std::string value;
};

struct Hint {
    HintType type;
    size_t offset;
    size_t length;
    std::string message;
};

struct Symbol {
    std::string name;
    std::string type; // e.g., function, section
    size_t startOffset;
    size_t endOffset;
};

struct EditOperation {
    enum class Type { Insert, Delete, Replace };
    Type type;
    size_t offset;
    std::string text;
    std::vector<Entity> entities;
};

class HeadlessIDEProject {
private:
    struct TextDocument {
        std::string content;
        std::vector<Entity> entityStream;
        std::vector<Hint> hints;
        std::vector<Symbol> symbols;
        DocumentMode mode;
        std::mutex mtx;
        std::atomic<uint64_t> versionCounter;

        TextDocument(DocumentMode m = DocumentMode::PlainText) : mode(m), versionCounter(0) {}

        uint64_t applyEdit(const EditOperation& op) {
            std::lock_guard<std::mutex> lock(mtx);
            if (op.type == EditOperation::Type::Insert)
                content.insert(op.offset, op.text);
            else if (op.type == EditOperation::Type::Delete)
                content.erase(op.offset, op.text.size());
            else if (op.type == EditOperation::Type::Replace)
                content.replace(op.offset, op.text.size(), op.text);

            entityStream.insert(entityStream.end(), op.entities.begin(), op.entities.end());
            return ++versionCounter;
        }

        struct View {
            std::string text;
            std::vector<Entity> entities;
            std::vector<Hint> hints;
            std::vector<Symbol> symbols;
            uint64_t version;
        };

        View getView(size_t start, size_t length) {
            std::lock_guard<std::mutex> lock(mtx);
            std::string viewText = content.substr(start, std::min(length, content.size() - start));

            std::vector<Entity> viewEntities;
            for (auto& e : entityStream)
                if (e.offset + e.length > start && e.offset < start + length)
                    viewEntities.push_back(e);

            std::vector<Hint> viewHints;
            for (auto& h : hints)
                if (h.offset + h.length > start && h.offset < start + length)
                    viewHints.push_back(h);

            std::vector<Symbol> viewSymbols;
            for (auto& s : symbols)
                if (s.endOffset > start && s.startOffset < start + length)
                    viewSymbols.push_back(s);

            return {viewText, viewEntities, viewHints, viewSymbols, versionCounter};
        }

        void addHint(const Hint& hint) {
            std::lock_guard<std::mutex> lock(mtx);
            hints.push_back(hint);
        }

        void clearHints() {
            std::lock_guard<std::mutex> lock(mtx);
            hints.clear();
        }

        void addSymbol(const Symbol& sym) {
            std::lock_guard<std::mutex> lock(mtx);
            symbols.push_back(sym);
        }

        void clearSymbols() {
            std::lock_guard<std::mutex> lock(mtx);
            symbols.clear();
        }

        size_t size() { return content.size(); }

        std::string generateSummary(size_t resolution) {
            std::lock_guard<std::mutex> lock(mtx);
            std::string summary;
            size_t chunkSize = std::max(content.size() / resolution, size_t(1));
            for (size_t i = 0; i < resolution; i++) {
                size_t idx = i * chunkSize;
                bool hasHint = std::any_of(hints.begin(), hints.end(), [&](const Hint& h) {
                    return idx >= h.offset && idx < h.offset + h.length;
                });
                summary += hasHint ? "!" : "|";
            }
            return summary;
        }
    };

    std::unordered_map<std::string, std::shared_ptr<TextDocument>> files;

public:
    HeadlessIDEProject() {}

    void addFile(const std::string& path, DocumentMode mode = DocumentMode::PlainText) {
        files[path] = std::make_shared<TextDocument>(mode);
    }

    void removeFile(const std::string& path) { files.erase(path); }

    std::shared_ptr<TextDocument> getFile(const std::string& path) {
        if (files.find(path) != files.end()) return files[path];
        return nullptr;
    }

    std::vector<std::string> listFiles() {
        std::vector<std::string> paths;
        for (auto& [p, _] : files) paths.push_back(p);
        return paths;
    }

    void renameWord(const std::string& target, const std::string& replacement) {
        for (auto& path : listFiles()) {
            auto file = getFile(path);
            if (!file) continue;

            size_t offset = 0;
            while (offset < file->size()) {
                auto view = file->getView(offset, file->size() - offset);
                size_t pos = view.text.find(target);
                if (pos == std::string::npos) break;

                EditOperation op;
                op.type = EditOperation::Type::Replace;
                op.offset = offset + pos;
                op.text = replacement;
                file->applyEdit(op);

                offset += pos + replacement.size();
            }
        }
    }
};

#endif // HEADLESS_IDE_PROJECT_H
