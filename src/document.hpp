#pragma once
#include <map>
#include <string>
#include <vector>

namespace weread {
struct ITextStyle {
    float scale = 1, leading = 1.6f, indent = 0;
    bool bold = false, italic = false;
    int align = 0;
};
struct IRun { std::string text; ITextStyle style; };
struct IBlock {
    std::vector<IRun> runs;
    std::string image, alt;
    ITextStyle style;
    size_t offset = 0;
};
struct IDocument {
    std::vector<IBlock> blocks;
    std::map<std::string, std::string> images;
    std::string warning;
};
IDocument parseDocument(const std::string& content, const std::string& css, bool html);
std::string resourceName(const std::string& source);
std::map<std::string, std::string> unpackImages(const std::string& bytes);
}
