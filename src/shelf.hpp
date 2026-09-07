#pragma once
#include "client.hpp"
#include <map>

namespace weread {
void updateShelfProgress(std::vector<IBook>& books, json_t* progress);
enum class ShelfOrder { Recent, Original, Title };
std::vector<size_t> shelfItems(const std::vector<IBook>& books, const std::string& query,
    ShelfOrder order, const std::map<std::string, int64_t>& localRead);
size_t moveShelf(size_t index, size_t count, int dx, int dy, int page);
}
