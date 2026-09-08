#include "document.hpp"
#include <libxml/HTMLparser.h>
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace weread {

std::shared_ptr<const IDocument> DocumentCache::get(const std::string& key) {
    for (auto it = _entries.begin(); it != _entries.end(); ++it) {
        if (it->key != key) continue;
        _entries.splice(_entries.begin(), _entries, it);
        return _entries.front().document;
    }
    return {};
}

void DocumentCache::put(const std::string& key, std::shared_ptr<const IDocument> document) {
    if (!document || !document->warning.empty() || document->blocks.empty()) return;
    size_t bytes = sizeof(IDocument);
    for (const auto& block : document->blocks) {
        bytes += sizeof(IBlock) + block.image.size() + block.alt.size();
        for (const auto& run : block.runs) bytes += sizeof(IRun) + run.text.size();
    }
    for (const auto& image : document->images) bytes += image.first.size() + image.second.size();
    constexpr size_t limit = 48 * 1024 * 1024;
    if (bytes > limit) return;
    _entries.remove_if([&](const IEntry& entry) { return entry.key == key; });
    _entries.push_front({key, std::move(document), bytes});
    size_t total = 0;
    for (const auto& entry : _entries) total += entry.bytes;
    while (_entries.size() > 3 || total > limit) {
        total -= _entries.back().bytes;
        _entries.pop_back();
    }
}

static std::string prop(xmlNode* node, const char* key) {
    xmlChar* value = xmlGetProp(node, reinterpret_cast<const xmlChar*>(key));
    std::string text = value ? reinterpret_cast<const char*>(value) : "";
    xmlFree(value);
    return text;
}
static std::string trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}
static bool matches(xmlNode* node, const std::string& selector) {
    if (!node || node->type != XML_ELEMENT_NODE || selector.empty()) return false;
    const auto space = selector.find_last_of(" \t");
    if (space != std::string::npos) {
        if (!matches(node, trim(selector.substr(space + 1)))) return false;
        for (auto* parent = node->parent; parent; parent = parent->parent)
            if (matches(parent, trim(selector.substr(0, space)))) return true;
        return false;
    }
    const auto split = selector.find_first_of(".#");
    const auto tag = selector.substr(0, split);
    if (!tag.empty() && tag != "*" && tag != reinterpret_cast<const char*>(node->name)) return false;
    if (split == std::string::npos) return true;
    const auto value = selector.substr(split + 1);
    if (selector[split] == '#') return prop(node, "id") == value;
    return (" " + prop(node, "class") + " ").find(" " + value + " ") != std::string::npos;
}
static void applyStyle(const std::string& css, ITextStyle& s) {
    std::istringstream declarations(css);
    std::string item;
    while (std::getline(declarations, item, ';')) {
        const auto colon = item.find(':');
        if (colon == std::string::npos) continue;
        const auto key = trim(item.substr(0, colon)), value = trim(item.substr(colon + 1));
        if (key == "font-weight") s.bold = value == "bold" || value == "bolder" || value == "600" || value == "700" || value == "800";
        if (key == "font-style") s.italic = value == "italic" || value == "oblique";
        if (key == "text-align") s.align = value == "center" ? 1 : value == "right" ? 2 : 0;
        if (key == "font-size" || key == "line-height" || key == "text-indent") {
            try {
                size_t used = 0; float n = std::stof(value, &used);
                if (!std::isfinite(n)) continue;
                const auto unit = value.substr(used);
                if (key == "font-size") {
                    if (unit == "%") n /= 100;
                    else if (unit == "px" || unit == "pt") n /= unit == "px" ? 16.f : 12.f;
                    else if (unit != "em" && unit != "rem") continue;
                    s.scale = std::clamp(n, .65f, 2.f);
                } else if (key == "line-height") {
                    if (unit == "%") n /= 100;
                    else if (unit == "px") n /= 16;
                    s.leading = std::clamp(n, 1.1f, 2.f);
                } else {
                    if (unit == "px") n /= 16;
                    s.indent = std::clamp(n, 0.f, 4.f);
                }
            } catch (const std::exception&) { /* Unsupported CSS units retain semantic typography. */ }
        }
    }
}
IDocument parseDocument(const std::string& content, const std::string& css, bool html) {
    if (content.size() > 8 * 1024 * 1024 || content.find('\0') != std::string::npos ||
        !xmlCheckUTF8(reinterpret_cast<const xmlChar*>(content.c_str()))) throw std::runtime_error("章节正文无效");
    IDocument result;
    if (!html) {
        std::istringstream stream(content); std::string line; size_t offset = 0;
        while (std::getline(stream, line)) {
            IBlock b; b.offset = offset; b.style.indent = 2; b.runs.push_back({line, b.style});
            offset += line.size() + 1; result.blocks.push_back(std::move(b));
        }
        return result;
    }
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(htmlReadMemory(content.data(), content.size(), nullptr, "UTF-8",
        HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING), xmlFreeDoc);
    if (!doc) throw std::runtime_error("无法解析章节排版");
    std::vector<std::pair<std::string, std::string>> rules;
    const std::regex rule(R"(([^{}]+)\{([^{}]*)\})");
    for (std::sregex_iterator it(css.begin(), css.end(), rule), end; it != end; ++it) {
        std::istringstream selectors((*it)[1]); std::string selector;
        while (std::getline(selectors, selector, ',')) rules.emplace_back(trim(selector), (*it)[2]);
    }
    const std::regex hidden(R"(display\s*:\s*none)");
    IBlock current; size_t offset = 0;
    std::vector<std::string> footnotes;
    const auto flush = [&] {
        if (current.runs.empty() && current.image.empty()) return;
        current.offset = offset;
        for (const auto& run : current.runs) offset += run.text.size();
        offset += current.image.empty() ? 1 : 3;
        result.blocks.push_back(std::move(current)); current = IBlock{};
    };
    std::function<void(xmlNode*, ITextStyle)> walk = [&](xmlNode* node, ITextStyle style) {
        for (; node; node = node->next) {
            if (node->type == XML_TEXT_NODE && node->content) {
                std::string text = reinterpret_cast<const char*>(node->content);
                for (char& c : text) if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                if (trim(text).empty() && current.runs.empty()) continue;
                if (current.runs.empty()) current.style = style;
                current.runs.push_back({text, style}); continue;
            }
            if (node->type != XML_ELEMENT_NODE) continue;
            const std::string tag = reinterpret_cast<const char*>(node->name);
            if (tag == "script" || tag == "style" || tag == "head") continue;
            auto local = style;
            const bool heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
            const bool block = heading || tag == "p" || tag == "div" || tag == "li" || tag == "blockquote" || tag == "figcaption" || tag == "tr";
            if (block) { flush(); local.indent = tag == "p" ? 2 : 0; }
            if (heading) { local.heading = true; local.bold = true; local.scale = tag == "h1" ? 1.3f : 1.15f; local.leading = 1.3f; }
            if (tag == "strong" || tag == "b" || tag == "th") local.bold = true;
            if (tag == "em" || tag == "i") local.italic = true;
            if (tag == "blockquote") { local.indent = 2; local.scale = .9f; }
            if (tag == "figcaption" || tag == "small") { local.scale = .8f; local.align = 1; }
            std::string declarations;
            for (const auto& [selector, values] : rules) if (matches(node, selector)) declarations += values + ";";
            declarations += prop(node, "style");
            if (std::regex_search(declarations, hidden)) continue;
            applyStyle(declarations, local);
            if (tag == "img" && matches(node, ".qqreader-footnote")) {
                const auto note = prop(node, "alt");
                footnotes.push_back(note.empty() ? "注释内容未提供" : note);
                if (current.runs.empty()) current.style = local;
                current.runs.push_back({"[" + std::to_string(footnotes.size()) + "]", local});
                continue;
            }
            if (tag == "img" || tag == "image") {
                flush(); current.image = prop(node, tag == "img" ? "src" : "href");
                if (current.image.empty()) current.image = prop(node, "xlink:href");
                current.alt = prop(node, "alt"); current.style = local; flush();
            } else if (tag == "br") flush();
            else {
                if (tag == "li") current.runs.push_back({"• ", local});
                if ((tag == "td" || tag == "th") && !current.runs.empty()) current.runs.push_back({"  |  ", local});
                walk(node->children, local);
            }
            if (block) flush();
        }
    };
    walk(xmlDocGetRootElement(doc.get()), {}); flush();
    if (!footnotes.empty()) {
        current.style.bold = true;
        current.runs.push_back({"注释", current.style}); flush();
        for (size_t i = 0; i < footnotes.size(); ++i) {
            current.style.scale = .8f;
            current.runs.push_back({"[" + std::to_string(i + 1) + "] " + footnotes[i], current.style});
            flush();
        }
    }
    if (result.blocks.empty()) throw std::runtime_error("本章没有可显示的内容");
    return result;
}
std::string resourceName(const std::string& source) {
    const auto path = source.substr(0, source.find_first_of("?#"));
    return path.substr(path.find_last_of('/') + 1);
}
std::map<std::string, std::string> unpackImages(const std::string& bytes) {
    std::unique_ptr<archive, decltype(&archive_read_free)> input(archive_read_new(), archive_read_free);
    archive_read_support_filter_all(input.get()); archive_read_support_format_tar(input.get());
    if (archive_read_open_memory(input.get(), bytes.data(), bytes.size()) != ARCHIVE_OK) throw std::runtime_error("图片资源包无效");
    std::map<std::string, std::string> result; archive_entry* entry = nullptr; size_t total = 0;
    int status;
    while ((status = archive_read_next_header(input.get(), &entry)) == ARCHIVE_OK) {
        if (archive_entry_filetype(entry) != AE_IFREG) { archive_read_data_skip(input.get()); continue; }
        const auto size = archive_entry_size(entry);
        if (size < 0 || size > 8 * 1024 * 1024 || total + size > 32 * 1024 * 1024 || result.size() >= 256)
            throw std::runtime_error("章节图片超出内存限制");
        const char* path = archive_entry_pathname(entry);
        if (!path) throw std::runtime_error("图片文件名无效");
        std::string name = path; name = name.substr(name.find_last_of('/') + 1);
        std::string data(size, '\0'); size_t read = 0;
        while (read < data.size()) {
            const auto n = archive_read_data(input.get(), data.data() + read, data.size() - read);
            if (n <= 0) throw std::runtime_error("图片资源不完整");
            read += n;
        }
        total += data.size();
        if (!result.emplace(name, std::move(data)).second) throw std::runtime_error("图片资源存在重名");
    }
    if (status != ARCHIVE_EOF) throw std::runtime_error("图片资源包读取失败");
    return result;
}
}
