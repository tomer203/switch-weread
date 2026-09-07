#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace weread {

struct ILine {
    size_t offset;
    std::string text;
};

std::vector<ILine> wrapText(const std::string& text, int width, const std::function<int(const std::string&)>& measure);
void recoverFile(const std::string& path);
void saveFile(const std::string& path, const std::string& content);

}
