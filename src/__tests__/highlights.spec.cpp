#include "highlights.hpp"
#include <cassert>

int main() {
    using namespace weread;
    const auto doc = parseDocument("<p>第一行文字<strong>加粗</strong>。</p><p>第二行文字。</p>", "", true);
    auto* remote = json_loads(R"([{"bookmarkId":"cloud:1","chapterUid":4,"markText":"文字加粗。","colorStyle":1},{"bookmarkId":"wrong","chapterUid":5,"markText":"第二行文字。"}])", 0, nullptr);
    auto marks = parseHighlights(remote, false); json_decref(remote);
    auto located = locateHighlights(doc, marks, 4);
    assert(located.size() == 1 && located[0].start == std::string("第一行").size());
    assert(located[0].end == std::string("第一行文字加粗。").size());
    marks.push_back({"local:1", "第二行文字。", 4, 2, doc.blocks[1].offset, doc.blocks[1].offset + std::string("第二行文字。").size(), true});
    auto* book = json_pack("{s:i}", "offset", 42);
    writeHighlights(book, marks);
    auto restored = parseHighlights(json_object_get(book, "highlights"), true);
    assert(restored.size() == 1 && restored[0].text == marks.back().text && restored[0].color == 2);
    assert(json_integer_value(json_object_get(book, "offset")) == 42);
    assert(locateHighlights(doc, restored, 4).size() == 1);
    json_decref(book);
    const auto repeated = parseDocument("<p>重复文字</p><p>重复文字</p>", "", true);
    assert(locateHighlights(repeated, {{"ambiguous", "重复文字", 4}}, 4).empty());
    restored[0].start = 100000;
    assert(locateHighlights(doc, restored, 4).empty());
    auto* invalid = json_loads(R"([{"bookmarkId":"invalid","chapterUid":4,"markText":"text","start":-1,"end":2}])", 0, nullptr);
    assert(parseHighlights(invalid, true).empty()); json_decref(invalid);
}
