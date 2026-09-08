#include "highlights.hpp"
#include <algorithm>
#include <limits>

namespace weread {
std::vector<IHighlight> parseHighlights(json_t* items, bool local) {
    std::vector<IHighlight> result;
    size_t index; json_t* item;
    json_array_foreach(items, index, item) {
        const char* text = json_string_value(json_object_get(item, "markText"));
        const char* id = json_string_value(json_object_get(item, "bookmarkId"));
        const auto chapter = json_integer_value(json_object_get(item, "chapterUid"));
        if (!text || !*text || !id || chapter <= 0 || chapter > std::numeric_limits<int>::max()) continue;
        const auto start = json_integer_value(json_object_get(item, "start"));
        const auto end = json_integer_value(json_object_get(item, "end"));
        if (local && (start < 0 || end <= start)) continue;
        result.push_back({id, text, static_cast<int>(chapter), static_cast<int>(std::clamp<json_int_t>(json_integer_value(json_object_get(item, "colorStyle")), 0, 2)),
            static_cast<size_t>(std::max<json_int_t>(0, start)), static_cast<size_t>(std::max<json_int_t>(0, end)), local});
    }
    return result;
}
void writeHighlights(json_t* book, const std::vector<IHighlight>& marks) {
    auto* items = json_array();
    for (const auto& mark : marks) if (mark.local)
        json_array_append_new(items, json_pack("{s:s,s:s,s:i,s:i,s:I,s:I}", "bookmarkId", mark.id.c_str(), "markText", mark.text.c_str(),
            "chapterUid", mark.chapter, "colorStyle", mark.color, "start", static_cast<json_int_t>(mark.start), "end", static_cast<json_int_t>(mark.end)));
    json_object_set_new(book, "highlights", items);
}
// Match quote text, never assume the web client's offsets equal our reflowed offsets.
std::vector<IHighlight> locateHighlights(const IDocument& document, const std::vector<IHighlight>& marks, int chapter) {
    std::string text; std::vector<size_t> offsets;
    for (const auto& block : document.blocks) {
        size_t offset = block.offset;
        for (const auto& run : block.runs) for (const unsigned char c : run.text) {
            if (c > ' ') { text += static_cast<char>(c); offsets.push_back(offset); }
            ++offset;
        }
    }
    std::vector<IHighlight> result;
    for (auto mark : marks) {
        if (mark.chapter != chapter) continue;
        std::string quote;
        for (const unsigned char c : mark.text) if (c > ' ') quote += static_cast<char>(c);
        if (quote.empty()) continue;
        size_t at = text.find(quote);
        if (mark.local) {
            const auto pos = std::lower_bound(offsets.begin(), offsets.end(), mark.start);
            at = static_cast<size_t>(pos - offsets.begin());
            if (text.compare(at, quote.size(), quote) != 0) continue;
        } else if (at == std::string::npos || text.find(quote, at + 1) != std::string::npos) continue;
        if (at + quote.size() > offsets.size()) continue;
        mark.start = offsets[at]; mark.end = offsets[at + quote.size() - 1] + 1;
        result.push_back(std::move(mark));
    }
    return result;
}
}
