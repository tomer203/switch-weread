#include "downloads.hpp"
#include "protocol.hpp"
#include "reader.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

namespace weread {
static void mkdirChecked(const std::string& path) {
    if (mkdir(path.c_str(), 0700) && errno != EEXIST) throw std::runtime_error("无法创建下载目录");
}
static std::string read(const std::string& path, size_t limit) {
    recoverFile(path); std::ifstream file(path, std::ios::binary);
    if (!file) return "";
    file.seekg(0, std::ios::end); const auto size = file.tellg();
    if (size < 0 || static_cast<uint64_t>(size) > limit) throw std::runtime_error("下载文件大小无效");
    file.seekg(0); std::string bytes(static_cast<size_t>(size), '\0');
    if (!file.read(bytes.data(), bytes.size())) throw std::runtime_error("下载文件不完整");
    return bytes;
}
static Json parse(const std::string& value) { return Json(json_loadb(value.data(), value.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref); }
static std::string encode(json_t* object) {
    std::unique_ptr<char, decltype(&std::free)> data(json_dumps(object, JSON_COMPACT), std::free);
    if (!data) throw std::runtime_error("无法保存下载资料");
    return data.get();
}
static std::string string(json_t* object, const char* key) {
    const auto* value = json_string_value(json_object_get(object, key)); return value ? value : "";
}
static Json bookJson(const IBook& book) {
    return Json(json_pack("{s:s,s:s,s:s,s:s,s:I,s:i}", "id", book.id.c_str(), "title", book.title.c_str(),
        "author", book.author.c_str(), "cover", book.cover.c_str(), "readTime", json_int_t(book.readTime), "progress", book.progress), json_decref);
}
static IBook parseBook(json_t* object) {
    return {string(object, "id"), string(object, "title"), string(object, "author"), string(object, "cover"),
        json_integer_value(json_object_get(object, "readTime")), static_cast<int>(json_integer_value(json_object_get(object, "progress")))};
}
static Json styleJson(const ITextStyle& style) {
    return Json(json_pack("{s:f,s:f,s:f,s:b,s:b,s:i,s:b,s:i,s:f,s:f,s:f,s:b}", "scale", double(style.scale), "leading", double(style.leading),
        "indent", double(style.indent), "bold", style.bold, "italic", style.italic, "align", style.align, "heading", style.heading,
        "family", style.family, "before", double(style.before), "after", double(style.after), "shift", double(style.shift), "pre", style.preformatted), json_decref);
}
static ITextStyle parseStyle(json_t* object) {
    if (!json_is_object(object)) throw std::runtime_error("章节样式无效");
    ITextStyle style;
    style.scale = json_number_value(json_object_get(object, "scale")); style.leading = json_number_value(json_object_get(object, "leading"));
    style.indent = json_number_value(json_object_get(object, "indent")); style.align = json_integer_value(json_object_get(object, "align"));
    style.bold = json_is_true(json_object_get(object, "bold")); style.italic = json_is_true(json_object_get(object, "italic"));
    style.heading = json_is_true(json_object_get(object, "heading"));
    style.family = json_integer_value(json_object_get(object, "family"));
    style.before = json_number_value(json_object_get(object, "before")); style.after = json_number_value(json_object_get(object, "after"));
    style.shift = json_number_value(json_object_get(object, "shift")); style.preformatted = json_is_true(json_object_get(object, "pre"));
    if (style.scale < .5f || style.scale > 3 || style.leading < 1 || style.leading > 4 || style.indent < 0 || style.indent > 8 || style.align < 0 || style.align > 2)
        throw std::runtime_error("章节样式范围无效");
    if (style.family < -1 || style.family > 2 || style.before < 0 || style.before > 4 || style.after < 0 || style.after > 4 || std::abs(style.shift) > 1)
        throw std::runtime_error("章节样式范围无效");
    return style;
}
static void appendLength(std::string& out, size_t value) { for (int i = 0; i < 4; ++i) out += static_cast<char>((value >> (8 * i)) & 255); }
static size_t length(const std::string& bytes, size_t& at) {
    if (at + 4 > bytes.size()) throw std::runtime_error("章节文件不完整");
    size_t result = 0; for (int i = 0; i < 4; ++i) result |= size_t(static_cast<unsigned char>(bytes[at++])) << (8 * i);
    return result;
}
static std::string piece(const std::string& bytes, size_t& at, size_t limit) {
    const auto size = length(bytes, at);
    if (size > limit || size > bytes.size() - at) throw std::runtime_error("章节文件长度无效");
    auto result = bytes.substr(at, size); at += size; return result;
}
DownloadStore::DownloadStore(std::string directory) : _directory(std::move(directory)) { mkdirChecked(_directory); }
std::string DownloadStore::directory(const std::string& book) const {
    if (book.empty() || book.size() > 32 || book.find_first_not_of("0123456789") != std::string::npos) throw std::runtime_error("下载书籍标识无效");
    return _directory + "/" + book;
}
void DownloadStore::saveShelf(const std::vector<IBook>& books) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    Json list(json_array(), json_decref);
    for (const auto& book : books) json_array_append_new(list.get(), bookJson(book).release());
    saveFile(_directory + "/shelf.json", encode(list.get()));
}
std::vector<IBook> DownloadStore::shelf() const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    auto json = parse(read(_directory + "/shelf.json", 8 * 1024 * 1024));
    std::vector<IBook> result;
    if (json_is_array(json.get())) for (size_t i = 0; i < json_array_size(json.get()); ++i) result.push_back(parseBook(json_array_get(json.get(), i)));
    for (const auto& downloaded : list()) if (std::none_of(result.begin(), result.end(), [&](const IBook& b) { return b.id == downloaded.book.id; })) result.push_back(downloaded.book);
    return result;
}
void DownloadStore::begin(const IBook& book, const std::vector<IChapter>& chapters) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (chapters.empty()) throw std::runtime_error("目录为空，无法下载");
    const auto path = directory(book.id); mkdirChecked(path);
    auto manifest = parse(read(path + "/manifest.json", 4 * 1024 * 1024));
    if (!manifest) manifest.reset(json_object());
    json_object_set_new(manifest.get(), "book", bookJson(book).release());
    Json entries(json_array(), json_decref);
    for (const auto& chapter : chapters) {
        if (chapter.uid <= 0) throw std::runtime_error("下载章节标识无效");
        json_array_append_new(entries.get(), json_pack("{s:i,s:s,s:s,s:I}", "uid", chapter.uid, "title", chapter.title.c_str(), "resources", chapter.resources.c_str(),
            "wordCount", json_int_t(std::max<int64_t>(1, chapter.wordCount))));
    }
    json_object_set_new(manifest.get(), "chapters", entries.release());
    if (!json_is_object(json_object_get(manifest.get(), "sizes"))) json_object_set_new(manifest.get(), "sizes", json_object());
    // A crash can occur after the chapter commit but before the manifest commit.
    // Recover its size here; load() still verifies the checksum before reuse.
    for (const auto& chapter : chapters) {
        const auto key = std::to_string(chapter.uid); const auto file = path + "/" + key + ".chapter";
        recoverFile(file); struct stat info{};
        if (stat(file.c_str(), &info) == 0 && info.st_size > 39 && info.st_size <= 48 * 1024 * 1024 + 64)
            json_object_set_new(json_object_get(manifest.get(), "sizes"), key.c_str(), json_integer(info.st_size));
    }
    saveFile(path + "/manifest.json", encode(manifest.get()));
}
std::vector<IChapter> DownloadStore::chapters(const std::string& book) const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    auto manifest = parse(read(directory(book) + "/manifest.json", 4 * 1024 * 1024));
    auto* items = json_object_get(manifest.get(), "chapters"); std::vector<IChapter> result;
    if (!json_is_array(items)) return result;
    for (size_t i = 0; i < json_array_size(items); ++i) {
        auto* item = json_array_get(items, i); const auto uid = json_integer_value(json_object_get(item, "uid"));
        if (uid <= 0 || uid > 2147483647) throw std::runtime_error("下载目录损坏");
        result.push_back({static_cast<int>(uid), string(item, "title"), string(item, "resources"), std::max<json_int_t>(1, json_integer_value(json_object_get(item, "wordCount")))});
    }
    return result;
}
void DownloadStore::save(const std::string& book, int chapter, const IDocument& document) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (chapter <= 0 || document.blocks.empty()) throw std::runtime_error("章节未完整下载，可稍后继续");
    if (!document.warning.empty()) throw std::runtime_error("章节未完整下载：" + document.warning);
    const auto path = directory(book);
    auto manifest = parse(read(path + "/manifest.json", 4 * 1024 * 1024));
    if (!manifest) throw std::runtime_error("请先下载目录");
    Json blocks(json_array(), json_decref);
    for (const auto& block : document.blocks) {
        Json item(json_pack("{s:s,s:s,s:I}", "image", block.image.c_str(), "alt", block.alt.c_str(), "offset", json_int_t(block.offset)), json_decref);
        json_object_set_new(item.get(), "style", styleJson(block.style).release());
        Json runs(json_array(), json_decref);
        for (const auto& run : block.runs) { auto* value = json_pack("{s:s}", "text", run.text.c_str()); json_object_set_new(value, "style", styleJson(run.style).release()); json_array_append_new(runs.get(), value); }
        json_object_set_new(item.get(), "runs", runs.release()); json_array_append_new(blocks.get(), item.release());
    }
    const auto json = encode(blocks.get());
    if (json.size() > 16 * 1024 * 1024 || document.images.size() > 256) throw std::runtime_error("章节超过下载限制");
    std::string payload; appendLength(payload, json.size()); payload += json; appendLength(payload, document.images.size());
    for (const auto& [name, bytes] : document.images) {
        if (name.size() > 4096 || bytes.size() > 8 * 1024 * 1024) throw std::runtime_error("章节图片超过下载限制");
        appendLength(payload, name.size()); payload += name; appendLength(payload, bytes.size()); payload += bytes;
        if (payload.size() > 48 * 1024 * 1024) throw std::runtime_error("章节超过下载限制");
    }
    const auto bytes = "SWRD1\n" + md5(payload) + "\n" + payload;
    const auto key = std::to_string(chapter);
    saveFile(path + "/" + key + ".chapter", bytes);
    json_object_set_new(json_object_get(manifest.get(), "sizes"), key.c_str(), json_integer(bytes.size()));
    saveFile(path + "/manifest.json", encode(manifest.get()));
}
std::shared_ptr<IDocument> DownloadStore::load(const std::string& book, int chapter) const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (chapter <= 0) throw std::runtime_error("章节标识无效");
    const auto path = directory(book) + "/" + std::to_string(chapter) + ".chapter";
    try {
        const auto bytes = read(path, 48 * 1024 * 1024 + 64);
        if (bytes.empty()) return {};
        if (bytes.size() < 39 || bytes.substr(0, 6) != "SWRD1\n" || bytes[38] != '\n' || md5(bytes.substr(39)) != bytes.substr(6, 32)) throw std::runtime_error("下载校验失败");
        size_t at = 39; auto blocks = parse(piece(bytes, at, 16 * 1024 * 1024));
        if (!json_is_array(blocks.get()) || !json_array_size(blocks.get())) throw std::runtime_error("下载校验失败");
        auto document = std::make_shared<IDocument>();
        for (size_t i = 0; i < json_array_size(blocks.get()); ++i) {
            auto* item = json_array_get(blocks.get(), i); IBlock block;
            const auto offset = json_integer_value(json_object_get(item, "offset")); if (offset < 0) throw std::runtime_error("下载校验失败");
            block.offset = static_cast<size_t>(offset); block.image = string(item, "image"); block.alt = string(item, "alt"); block.style = parseStyle(json_object_get(item, "style"));
            auto* runs = json_object_get(item, "runs"); if (!json_is_array(runs)) throw std::runtime_error("下载校验失败");
            for (size_t j = 0; j < json_array_size(runs); ++j) { auto* run = json_array_get(runs, j); block.runs.push_back({string(run, "text"), parseStyle(json_object_get(run, "style"))}); }
            document->blocks.push_back(std::move(block));
        }
        const auto count = length(bytes, at); if (count > 256) throw std::runtime_error("下载校验失败");
        for (size_t i = 0; i < count; ++i) { auto name = piece(bytes, at, 4096); auto image = piece(bytes, at, 8 * 1024 * 1024); if (!document->images.emplace(name, std::move(image)).second) throw std::runtime_error("下载校验失败"); }
        if (at != bytes.size()) throw std::runtime_error("下载校验失败");
        return document;
    } catch (const std::exception&) { std::remove(path.c_str()); return {}; }
}
bool DownloadStore::cached(const std::string& book, int chapter) const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (chapter <= 0) return false;
    auto manifest = parse(read(directory(book) + "/manifest.json", 4 * 1024 * 1024));
    const auto key = std::to_string(chapter);
    const auto expected = json_integer_value(json_object_get(json_object_get(manifest.get(), "sizes"), key.c_str()));
    if (expected <= 39) return false;
    struct stat info{};
    return stat((directory(book) + "/" + key + ".chapter").c_str(), &info) == 0 && info.st_size == expected;
}
std::vector<IDownload> DownloadStore::list() const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const auto close = [](DIR* value) { closedir(value); };
    std::unique_ptr<DIR, decltype(close)> dir(opendir(_directory.c_str()), close);
    if (!dir) throw std::runtime_error("无法读取下载目录");
    std::vector<IDownload> result;
    while (auto* item = readdir(dir.get())) {
        const std::string id = item->d_name;
        if (id.empty() || id.size() > 32 || id.find_first_not_of("0123456789") != std::string::npos) continue;
        auto manifest = parse(read(directory(id) + "/manifest.json", 4 * 1024 * 1024));
        if (!json_is_object(manifest.get())) continue;
        IDownload download; download.book = parseBook(json_object_get(manifest.get(), "book"));
        if (download.book.id != id) continue;
        const auto catalog = chapters(id); download.total = catalog.size();
        for (const auto& chapter : catalog) {
            const auto key = std::to_string(chapter.uid); struct stat info{};
            const auto expected = json_integer_value(json_object_get(json_object_get(manifest.get(), "sizes"), key.c_str()));
            if (expected > 39 && stat((directory(id) + "/" + key + ".chapter").c_str(), &info) == 0 && info.st_size == expected) {
                ++download.completed; download.bytes += info.st_size;
            }
        }
        result.push_back(std::move(download));
    }
    std::sort(result.begin(), result.end(), [](const IDownload& a, const IDownload& b) { return a.book.title < b.book.title; });
    return result;
}
void DownloadStore::erase(const std::string& book) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const auto path = directory(book);
    const auto close = [](DIR* value) { closedir(value); };
    std::unique_ptr<DIR, decltype(close)> dir(opendir(path.c_str()), close);
    if (!dir) { if (errno == ENOENT) return; throw std::runtime_error("无法清理下载"); }
    while (auto* item = readdir(dir.get())) {
        const std::string name = item->d_name; if (name == "." || name == "..") continue;
        if (std::remove((path + "/" + name).c_str())) throw std::runtime_error("下载文件删除失败");
    }
    dir.reset(); if (rmdir(path.c_str())) throw std::runtime_error("下载目录删除失败");
}
std::string DownloadStore::pageIndexKey(const std::string& book, const std::vector<IChapter>& catalog, const std::string& layout) const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const auto saved = chapters(book);
    if (catalog.empty() || saved.size() != catalog.size()) return "";
    auto manifest = parse(read(directory(book) + "/manifest.json", 4 * 1024 * 1024));
    std::string identity = layout;
    for (size_t i = 0; i < catalog.size(); ++i) {
        if (saved[i].uid != catalog[i].uid) return "";
        const auto id = std::to_string(catalog[i].uid), path = directory(book) + "/" + id + ".chapter";
        recoverFile(path); struct stat info{};
        if (stat(path.c_str(), &info) || info.st_size <= 39 || info.st_size != json_integer_value(json_object_get(json_object_get(manifest.get(), "sizes"), id.c_str()))) return "";
        std::ifstream input(path, std::ios::binary); char header[39];
        if (!input.read(header, sizeof(header)) || std::string(header, 6) != "SWRD1\n" || header[38] != '\n') return "";
        identity += ":" + id + ":" + std::string(header + 6, 32);
    }
    return md5(identity);
}
std::vector<size_t> DownloadStore::pageCounts(const std::string& book, const std::string& key, size_t count) const {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    try {
        auto index = parse(read(directory(book) + "/pages.json", 4 * 1024 * 1024));
        auto* values = json_object_get(index.get(), "counts");
        if (key.empty() || string(index.get(), "key") != key || !json_is_array(values) || json_array_size(values) != count) return {};
        std::vector<size_t> result;
        for (size_t i = 0; i < count; ++i) {
            auto* value = json_array_get(values, i);
            if (!json_is_integer(value) || json_integer_value(value) <= 0 || json_integer_value(value) > 1000000) return {};
            result.push_back(static_cast<size_t>(json_integer_value(value)));
        }
        return result;
    } catch (const std::exception&) { return {}; } // Rebuild an expendable index from downloaded chapters.
}
void DownloadStore::savePageCounts(const std::string& book, const std::string& key, const std::vector<size_t>& counts) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (key.empty() || counts.empty() || std::any_of(counts.begin(), counts.end(), [](size_t n) { return !n || n > 1000000; }))
        throw std::runtime_error("全书页数无效");
    Json index(json_pack("{s:s,s:[]}", "key", key.c_str(), "counts"), json_decref);
    for (auto count : counts) json_array_append_new(json_object_get(index.get(), "counts"), json_integer(count));
    saveFile(directory(book) + "/pages.json", encode(index.get()));
}
}
