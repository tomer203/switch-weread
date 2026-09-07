#include "shelf.hpp"
#include <algorithm>

namespace weread {
void updateShelfProgress(std::vector<IBook>& books, json_t* progress) {
    std::map<std::string, IBook*> byId;
    for (auto& book : books) byId[book.id] = &book;
    for (size_t i = 0; i < json_array_size(progress); ++i) {
        auto* record = json_array_get(progress, i);
        const char* id = json_string_value(json_object_get(record, "bookId"));
        auto* value = json_object_get(record, "progress");
        if (!id || !byId.count(id) || !json_is_integer(value)) continue;
        const auto percent = json_integer_value(value);
        if (percent < 0 || percent > 100) continue;
        byId[id]->progress = static_cast<int>(percent);
        byId[id]->readTime = std::max(byId[id]->readTime, static_cast<int64_t>(json_integer_value(json_object_get(record, "updateTime"))));
    }
}
static std::string fold(std::string text) {
    for (char& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return text;
}
std::vector<size_t> shelfItems(const std::vector<IBook>& books, const std::string& query,
        ShelfOrder order, const std::map<std::string, int64_t>& localRead) {
    const auto search = fold(query);
    std::vector<size_t> result;
    for (size_t i = 0; i < books.size(); ++i)
        if (fold(books[i].title).find(search) != std::string::npos || fold(books[i].author).find(search) != std::string::npos)
            result.push_back(i);
    const auto recent = [&](const IBook& book) {
        const auto it = localRead.find(book.id);
        return std::max(book.readTime, it == localRead.end() ? int64_t(0) : it->second);
    };
    if (order == ShelfOrder::Original) return result;
    std::stable_sort(result.begin(), result.end(), [&](size_t a, size_t b) {
        if (order == ShelfOrder::Title) return fold(books[a].title) < fold(books[b].title);
        return recent(books[a]) > recent(books[b]);
    });
    return result;
}
size_t moveShelf(size_t index, size_t count, int dx, int dy, int page) {
    if (!count) return 0;
    index = std::min(index, count - 1);
    if (page) return static_cast<size_t>(std::clamp(static_cast<int64_t>(index) + page * 8, int64_t(0), static_cast<int64_t>(count - 1)));
    if (dx && (static_cast<int>(index % 4) + dx < 0 || static_cast<int>(index % 4) + dx >= 4)) return index;
    const auto target = static_cast<int64_t>(index) + dx + dy * 4;
    return target < 0 ? index : std::min(static_cast<size_t>(target), count - 1);
}
}
