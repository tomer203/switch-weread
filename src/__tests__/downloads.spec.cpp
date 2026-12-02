#include "downloads.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>

int main() {
    using namespace weread;
    char temp[] = "/tmp/weread-download-XXXXXX"; assert(mkdtemp(temp));
    const std::string root(temp);
    const IBook first{"1", "第一本书", "作者", "", 0, 30}, second{"2", "另一本书", "作者", "", 0, 0};
    const std::vector<IChapter> catalog{{10,"第一章","",100},{20,"第二章","",900}};
    auto document = parseDocument("<p class='quote'>文字 <em>强调</em><sup>1</sup></p><img src='a.png'>", ".quote {font-family:KaiTi;margin-top:1em}", true);
    document.images["a.png"] = std::string("\0\1\2\xff", 4);
    {
        DownloadStore store(root + "/offline"); store.saveShelf({first, second}); store.begin(first, catalog);
        assert(store.list().at(0).completed == 0 && !store.load("1", 10));
        store.save("1", 10, document);
        // The downloader's resume test must agree with load() without reading the body back.
        assert(store.cached("1", 10) && !store.cached("1", 20) && !store.cached("1", 0) && !store.cached("2", 10));
        const auto items = store.list(); assert(items.at(0).completed == 1 && items.at(0).total == 2 && !items.at(0).complete());
        auto incomplete = document; incomplete.warning = "image request failed";
        bool failed = false; try { store.save("1", 20, incomplete); } catch (const std::runtime_error&) { failed = true; }
        assert(failed && !store.load("1", 20) && store.list().at(0).completed == 1);
    }
    {
        DownloadStore store(root + "/offline"); assert(store.shelf().size() == 2 && store.chapters("1").size() == 2);
        assert(store.chapters("1")[1].wordCount == 900);
        const auto restored = store.load("1", 10); assert(restored);
        assert(restored->blocks.at(0).runs.at(0).text == "文字 " && restored->blocks.at(0).runs.at(1).style.italic);
        assert(restored->blocks.at(0).runs.at(0).style.family == 2 && restored->blocks.at(0).runs.at(2).style.shift < 0);
        assert(restored->images.at("a.png") == document.images.at("a.png"));
        store.begin(first, catalog); store.save("1", 20, document); assert(store.list().at(0).complete());
        const auto manifestPath = root + "/offline/1/manifest.json";
        Json manifest(json_load_file(manifestPath.c_str(), 0, nullptr), json_decref);
        json_object_del(json_object_get(manifest.get(), "sizes"), "20");
        assert(json_dump_file(manifest.get(), manifestPath.c_str(), JSON_COMPACT) == 0);
        store.begin(first, catalog); // Body was committed, manifest update was interrupted.
        assert(store.load("1", 20) && store.list().at(0).complete());
        // Same-length corruption is rejected on load and the chapter becomes resumable.
        const auto file = root + "/offline/1/10.chapter";
        std::fstream damaged(file, std::ios::in | std::ios::out | std::ios::binary); damaged.seekp(45); damaged.put('!'); damaged.close();
        assert(!store.load("1", 10) && store.list().at(0).completed == 1);
        store.save("1", 10, document); assert(store.list().at(0).complete());
        std::filesystem::resize_file(file, 14); assert(!store.load("1", 10) && !store.cached("1", 10));
        store.save("1", 10, document);
        store.begin(second, catalog); store.save("2", 10, document);
        std::ofstream(root + "/reading.json") << "retained";
        store.erase("1");
        assert(!store.load("1", 10) && store.list().size() == 1 && store.load("2", 10));
        assert(std::filesystem::exists(root + "/reading.json") && store.shelf().size() == 2);
        bool invalid = false; try { store.erase("../"); } catch (const std::runtime_error&) { invalid = true; } assert(invalid);
    }
    std::filesystem::remove_all(temp);
}
