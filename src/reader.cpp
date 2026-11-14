#include <libxml/HTMLparser.h>

#include "reader.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace weread {

std::vector<ILine> wrapText(const std::string& text, int width, const std::function<int(const std::string&)>& measure) {
    if (width <= 0 || text.find('\0') != std::string::npos ||
        !xmlCheckUTF8(reinterpret_cast<const xmlChar*>(text.c_str())))
        throw std::runtime_error("分页输入无效");
    std::vector<ILine> lines;
    size_t start = 0, cursor = 0;
    while (cursor < text.size()) {
        if (text[cursor] == '\n' || text[cursor] == '\r') {
            lines.push_back({start, text.substr(start, cursor - start)});
            if (text[cursor] == '\r' && cursor + 1 < text.size() && text[cursor + 1] == '\n') ++cursor;
            start = ++cursor;
            continue;
        }
        const auto c = static_cast<unsigned char>(text[cursor]);
        const size_t bytes = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        const auto candidate = text.substr(start, cursor + bytes - start);
        if (cursor > start && measure(candidate) > width) {
            lines.push_back({start, text.substr(start, cursor - start)});
            start = cursor;
        }
        cursor += bytes;
    }
    if (start < text.size()) lines.push_back({start, text.substr(start)});
    return lines;
}

void recoverFile(const std::string& path) {
    struct stat current;
    if (stat(path.c_str(), &current) == 0) return;
    if (errno != ENOENT) throw std::runtime_error("无法读取保存的数据");
    if (std::rename((path + ".bak").c_str(), path.c_str()) != 0 && errno != ENOENT)
        throw std::runtime_error("无法恢复上次保存的数据");
}

void saveFile(const std::string& path, const std::string& content) {
    recoverFile(path);
    const auto temp = path + ".tmp";
    const auto backup = path + ".bak";
    const int file = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (file < 0) throw std::runtime_error("无法写入 SD 卡");
    size_t offset = 0;
    while (offset < content.size()) {
        const auto count = write(file, content.data() + offset, content.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        offset += static_cast<size_t>(count);
    }
    const bool synced = fsync(file) == 0;
    const bool closed = close(file) == 0;
    if (offset != content.size() || !synced || !closed) {
        std::remove(temp.c_str());
        throw std::runtime_error("保存失败，原有数据已保留");
    }
    // Switch fsFsRenameFile does not replace an existing destination.
    // Keep the previous file until the complete replacement has been installed.
    if (std::remove(backup.c_str()) != 0 && errno != ENOENT)
        throw std::runtime_error("无法清理上次保存的备份");
    const bool previous = std::rename(path.c_str(), backup.c_str()) == 0;
    if (!previous && errno != ENOENT) throw std::runtime_error("无法保留原数据，保存已停止");
    if (std::rename(temp.c_str(), path.c_str()) != 0) {
        if (previous && std::rename(backup.c_str(), path.c_str()) != 0)
            throw std::runtime_error("保存中断，原数据保留在 .bak 文件中");
        throw std::runtime_error("保存失败，原有数据已保留");
    }
    // The append is already committed. Reporting failure here would replay reading time.
    // Any leftover backup is removed before the next replacement.
    if (previous) std::remove(backup.c_str());
}

}
