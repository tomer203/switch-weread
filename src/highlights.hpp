#pragma once
#include "document.hpp"
#include <jansson.h>

namespace weread {
struct IHighlight {
    std::string id, text;
    int chapter = 0, color = 0;
    size_t start = 0, end = 0;
    bool local = false;
};
std::vector<IHighlight> parseHighlights(json_t* items, bool local);
void writeHighlights(json_t* book, const std::vector<IHighlight>& marks);
std::vector<IHighlight> locateHighlights(const IDocument& document, const std::vector<IHighlight>& marks, int chapter);
}
