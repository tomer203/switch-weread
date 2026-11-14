#pragma once
#include "downloads.hpp"
#include <functional>

namespace weread {
int bookPercent(const std::vector<IChapter>& chapters, size_t chapter, const IDocument& document, size_t offset);
std::string progressLabel(int percent, bool showPages, const std::vector<size_t>& counts, size_t chapter, size_t page);
std::vector<size_t> paginateBook(DownloadStore& store, const std::string& book, const std::vector<IChapter>& chapters,
    const std::string& layout, const std::function<size_t(const IDocument&)>& count, const std::function<bool()>& cancelled);
}
