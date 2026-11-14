#pragma once
#include <map>
#include <list>
#include <memory>
#include <string>
#include <vector>

namespace weread {
struct ITextStyle {
    float scale = 1, leading = 1.6f, indent = 0;
    bool bold = false, italic = false;
    int align = 0;
    bool heading = false;
    int family = -1; // -1 follows the reader setting; 0 sans, 1 serif, 2 Kai.
    float before = 0, after = .5f, shift = 0;
    bool preformatted = false;
};
struct IRun { std::string text; ITextStyle style; };
struct IBlock {
    std::vector<IRun> runs;
    std::string image, alt;
    ITextStyle style;
    size_t offset = 0;
};
struct IDocument {
    std::vector<IBlock> blocks;
    std::map<std::string, std::string> images;
    std::string warning;
};
// Bounded hot cache, independent of the persistent offline library.
class DocumentCache {
public:
    std::shared_ptr<const IDocument> get(const std::string& key);
    void put(const std::string& key, std::shared_ptr<const IDocument> document);
    void clear() { _entries.clear(); }
private:
    struct IEntry { std::string key; std::shared_ptr<const IDocument> document; size_t bytes; };
    std::list<IEntry> _entries;
};
IDocument parseDocument(const std::string& content, const std::string& css, bool html);
std::string resourceName(const std::string& source);
std::map<std::string, std::string> unpackImages(const std::string& bytes);
}
