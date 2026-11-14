#include "pagination.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>

int main() {
    using namespace weread;
    const std::vector<IChapter> chapters{{10,"短章","",100},{20,"长章","",300}};
    const auto document = parseDocument("<p>中a😀</p>", "", true);
    assert(bookPercent(chapters, 0, document, 0) == 0);
    assert(bookPercent(chapters, 1, document, 0) == 25); // Weighted by words, not chapter count.
    assert(bookPercent(chapters, 1, document, 4) == 55); // UTF-16 character progress: two out of five units.
    assert(bookPercent(chapters, 1, document, 9) == 100);
    assert(bookPercent({}, 0, document, 0) == 0);
    assert(progressLabel(55, false, {2,4,3}, 1, 2) == "55%");
    assert(progressLabel(55, true, {2,4,3}, 1, 2) == "5 / 9");
    assert(progressLabel(55, true, {}, 1, 2) == "55%");
    assert(progressLabel(55, true, {2,0,3}, 0, 1) == "55%");
    assert(progressLabel(55, true, {2,4,3}, 1, 4) == "55%");

    char temp[] = "/tmp/weread-pages-XXXXXX"; assert(mkdtemp(temp));
    DownloadStore store(temp); store.begin({"1","书","作者","",0,0}, chapters);
    const auto first = parseDocument("<p>A</p><p>B</p>", "", true);
    const auto second = parseDocument("<p>C</p>", "", true);
    int calls = 0;
    const auto count = [&](const IDocument& doc) { ++calls; return doc.blocks.size(); };
    const auto neverCancelled = [] { return false; };
    store.save("1", 10, first);
    assert(paginateBook(store, "1", chapters, "font30", count, neverCancelled).empty() && calls == 0);
    store.save("1", 20, second);
    assert((paginateBook(store, "1", chapters, "font30", count, neverCancelled) == std::vector<size_t>{2,1}));
    assert(calls == 2);
    DownloadStore reopened(temp);
    assert((paginateBook(reopened, "1", chapters, "font30", count, neverCancelled) == std::vector<size_t>{2,1}) && calls == 2);
    paginateBook(store, "1", chapters, "font40", count, neverCancelled); assert(calls == 4);
    store.save("1", 20, parseDocument("<p>D</p>", "", true)); // Same byte size, changed content checksum.
    paginateBook(store, "1", chapters, "font40", count, neverCancelled); assert(calls == 6);
    bool cancelled = false;
    const auto interrupted = paginateBook(store, "1", chapters, "serif40", [&](const IDocument& doc) {
        cancelled = true; return count(doc);
    }, [&] { return cancelled; });
    assert(interrupted.empty() && store.pageCounts("1", store.pageIndexKey("1", chapters, "serif40"), 2).empty());
    std::ofstream(std::string(temp) + "/1/pages.json") << "invalid index";
    const auto rebuilt = paginateBook(store, "1", chapters, "font40", count, neverCancelled);
    assert((rebuilt == std::vector<size_t>{2,1}));
    const std::vector<IChapter> reordered{chapters[1], chapters[0]};
    store.begin({"1","书","作者","",0,0}, reordered);
    assert((paginateBook(store, "1", reordered, "font40", count, neverCancelled) == std::vector<size_t>{1,2}));
    std::filesystem::resize_file(std::string(temp) + "/1/10.chapter", 10);
    assert(paginateBook(store, "1", reordered, "font40", count, neverCancelled).empty());
    std::filesystem::remove_all(temp);
}
