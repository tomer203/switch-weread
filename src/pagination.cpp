#include "pagination.hpp"
#include <algorithm>
#include <numeric>

namespace weread {
int bookPercent(const std::vector<IChapter>& chapters, size_t chapter, const IDocument& document, size_t offset) {
    size_t length = 0, preceding = 0;
    for (const auto& block : document.blocks) {
        size_t at = block.offset;
        for (const auto& run : block.runs) for (size_t i = 0; i < run.text.size();) {
            const auto c = static_cast<unsigned char>(run.text[i]);
            const size_t bytes = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            const size_t units = bytes == 4 ? 2 : 1; // Match Lite's UTF-16 character positions, not UTF-8 byte lengths.
            length += units; if (at + bytes <= offset) preceding += units;
            at += bytes; i += bytes;
        }
        ++length;
        if (offset >= at + (block.image.empty() ? 1 : 3)) ++preceding;
    }
    long double total = 0, completed = 0;
    for (size_t i = 0; i < chapters.size(); ++i) {
        const auto words = std::max<int64_t>(1, chapters[i].wordCount);
        total += words;
        if (i < chapter) completed += words;
        else if (i == chapter) completed += words * (static_cast<long double>(preceding) / std::max<size_t>(1, length));
    }
    return static_cast<int>(std::clamp(completed * 100 / std::max<long double>(1, total), 0.L, 100.L));
}
std::string progressLabel(int percent, bool showPages, const std::vector<size_t>& counts, size_t chapter, size_t page) {
    if (showPages && chapter < counts.size() && page < counts[chapter] &&
            std::all_of(counts.begin(), counts.end(), [](size_t n) { return n > 0; })) {
        const auto total = std::accumulate(counts.begin(), counts.end(), size_t(0));
        const auto current = std::accumulate(counts.begin(), counts.begin() + chapter, size_t(0)) + page + 1;
        return std::to_string(current) + " / " + std::to_string(total);
    }
    return std::to_string(std::clamp(percent, 0, 100)) + "%";
}
std::vector<size_t> paginateBook(DownloadStore& store, const std::string& book, const std::vector<IChapter>& chapters,
        const std::string& layout, const std::function<size_t(const IDocument&)>& count, const std::function<bool()>& cancelled) {
    if (cancelled()) return {};
    const auto key = store.pageIndexKey(book, chapters, layout);
    if (key.empty()) return {};
    auto counts = store.pageCounts(book, key, chapters.size());
    if (!counts.empty()) return cancelled() ? std::vector<size_t>{} : counts;
    for (const auto& chapter : chapters) {
        if (cancelled()) return {};
        const auto content = store.load(book, chapter.uid);
        if (!content) return {};
        const auto pages = count(*content);
        if (!pages) return {};
        counts.push_back(pages);
    }
    if (cancelled() || key != store.pageIndexKey(book, chapters, layout)) return {};
    try { store.savePageCounts(book, key, counts); }
    catch (const std::exception&) { /* A failed index write must not discard the counted pages. */ }
    return counts;
}
}
