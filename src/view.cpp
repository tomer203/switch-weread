#include "view.hpp"
#include "reader.hpp"
#include <SDL_image.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace weread {
Texture imageTexture(SDL_Renderer* renderer, const std::string& bytes) {
    std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> source(
        IMG_Load_RW(SDL_RWFromConstMem(bytes.data(), bytes.size()), 1), SDL_FreeSurface);
    if (!source || source->w <= 0 || source->h <= 0 || source->w > 8192 || source->h > 8192)
        return {};
    const auto scale = std::min({1.f, 1088.f / source->w, 1088.f / source->h});
    std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> resized(SDL_CreateRGBSurfaceWithFormat(0,
        std::max(1, static_cast<int>(source->w * scale)), std::max(1, static_cast<int>(source->h * scale)), 32, SDL_PIXELFORMAT_RGBA32), SDL_FreeSurface);
    if (!resized || SDL_BlitScaled(source.get(), nullptr, resized.get(), nullptr)) return {};
    return Texture(SDL_CreateTextureFromSurface(renderer, resized.get()), SDL_DestroyTexture);
}
static void text(SDL_Renderer* renderer, const std::string& value, int x, int y, TTF_Font* font, SDL_Color color, int maxWidth) {
    if (value.empty()) return;
    std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> surface(TTF_RenderUTF8_Blended(font, value.c_str(), color), SDL_FreeSurface);
    if (!surface) throw std::runtime_error(TTF_GetError());
    Texture texture(SDL_CreateTextureFromSurface(renderer, surface.get()), SDL_DestroyTexture);
    if (!texture) throw std::runtime_error(SDL_GetError());
    SDL_Rect from{0, 0, std::min(maxWidth, surface->w), surface->h}, to{x, y, from.w, from.h};
    SDL_RenderCopy(renderer, texture.get(), &from, &to);
}
std::vector<IPage> layoutDocument(SDL_Renderer* renderer, const IDocument& doc, int baseSize, const FontLookup& font) {
    constexpr int width = 1088, height = 456;
    std::vector<IPage> pages(1); int y = 0;
    std::map<std::pair<TTF_Font*, std::string>, std::pair<int, int>> widths;
    const auto measure = [&](TTF_Font* face, const std::string& value) {
        const auto key = std::make_pair(face, value); const auto found = widths.find(key);
        if (found != widths.end()) return found->second;
        int w = 0, h = 0;
        if (TTF_SizeUTF8(face, value.c_str(), &w, &h)) throw std::runtime_error(TTF_GetError());
        if (widths.size() >= 4096) widths.clear();
        return widths.emplace(key, std::make_pair(w, h)).first->second;
    };
    const auto firstCharacter = [](const std::string& value, size_t at) {
        if (at >= value.size()) return std::string{};
        const auto c = static_cast<unsigned char>(value[at]);
        return value.substr(at, c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4);
    };
    const auto nextPage = [&](size_t offset) { pages.push_back({{}, offset}); y = 0; };
    for (const auto& block : doc.blocks) {
        y += static_cast<int>(block.style.before * baseSize);
        if (!block.image.empty()) {
            auto name = resourceName(block.image);
            auto found = doc.images.find(name);
            if (found == doc.images.end()) found = doc.images.find(name.substr(0, name.find_last_of('.')));
            Texture image = found == doc.images.end() ? Texture{} : imageTexture(renderer, found->second);
            int w = 0, h = 0;
            if (image) SDL_QueryTexture(image.get(), nullptr, nullptr, &w, &h);
            if (w > 0 && h > 0) {
                const auto scale = std::min({1.f, static_cast<float>(width) / w, static_cast<float>(height - 24) / h});
                w = std::max(1, static_cast<int>(w * scale)); h = std::max(1, static_cast<int>(h * scale));
                if (y + h > height && !pages.back().items.empty()) nextPage(block.offset);
                pages.back().items.push_back({"", {}, {96 + (width - w) / 2, 146 + y, w, h}, image, block.offset});
                y += h + 24;
            } else {
                if (y + 48 > height) nextPage(block.offset);
                pages.back().items.push_back({block.alt.empty() ? "图片未加载（可重新打开章节重试）" : block.alt,
                    {.8f, 1.6f, 0, false, false, 1}, {96, 146 + y, width, 32}, {}, block.offset});
                y += 48;
            }
            continue;
        }
        int x = static_cast<int>(block.style.indent * baseSize), lineHeight = 0, ascent = 0, descent = 0;
        std::vector<IDrawItem> line; size_t offset = block.offset;
        const auto flush = [&] {
            if (line.empty()) return;
            lineHeight = std::max(lineHeight, ascent + descent);
            if (y + lineHeight > height && !pages.back().items.empty()) nextPage(line.front().offset);
            const int shift = block.style.align == 1 ? (width - x) / 2 : block.style.align == 2 ? width - x : 0;
            for (auto& item : line) {
                item.rect.x += 96 + std::max(0, shift);
                item.rect.y += 146 + y + ascent + (lineHeight - ascent - descent) / 2;
                pages.back().items.push_back(std::move(item));
            }
            y += lineHeight; x = 0; lineHeight = ascent = descent = 0; line.clear();
        };
        for (size_t runIndex = 0; runIndex < block.runs.size(); ++runIndex) {
            const auto& run = block.runs[runIndex];
            TTF_Font* f = font(run.style); size_t at = 0, splitWordUntil = 0;
            while (at < run.text.size()) {
                if (run.text[at] == '\n' || run.text[at] == '\r') {
                    if (line.empty()) y += static_cast<int>(baseSize * run.style.leading); else flush();
                    ++at; ++offset; continue;
                }
                const auto c = static_cast<unsigned char>(run.text[at]);
                size_t size = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
                // Keep Latin words together, splitting only if the word itself exceeds a line.
                if (at >= splitWordUntil && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
                    while (at + size < run.text.size() && static_cast<unsigned char>(run.text[at + size]) < 128 &&
                        std::isalnum(static_cast<unsigned char>(run.text[at + size]))) ++size;
                auto part = run.text.substr(at, size); auto dimensions = measure(f, part);
                if (dimensions.first > width && size > 1 && c < 128) {
                    splitWordUntil = at + size; size = 1; part = run.text.substr(at, 1); dimensions = measure(f, part);
                }
                const auto merges = [&] {
                    if (line.empty()) return false;
                    const auto& style = line.back().style;
                    return style.scale == run.style.scale && style.heading == run.style.heading && style.bold == run.style.bold &&
                        style.italic == run.style.italic && style.family == run.style.family && style.shift == run.style.shift;
                };
                int w = merges() ? measure(f, line.back().text + part).first - line.back().rect.w : dimensions.first;
                // Keep closing punctuation clusters with their predecessor, including across styled runs.
                const std::string opening = "（《【「『“‘(", closing = "，。！？；：、）》】」』”’…,.!?;:%)";
                size_t lookRun = runIndex, lookAt = at + size;
                bool needsCharacter = opening.find(part) != std::string::npos;
                int reserve = 0;
                while (lookRun < block.runs.size() && reserve < width) {
                    const auto& look = block.runs[lookRun];
                    if (lookAt >= look.text.size()) { ++lookRun; lookAt = 0; continue; }
                    const auto next = firstCharacter(look.text, lookAt);
                    if (next == "\n" || (!needsCharacter && closing.find(next) == std::string::npos)) break;
                    reserve += measure(font(look.style), next).first;
                    needsCharacter = opening.find(next) != std::string::npos;
                    lookAt += next.size();
                }
                if (x + w + reserve > width && !line.empty()) { flush(); w = dimensions.first; }
                if (!(line.empty() && part == " " && !run.style.preformatted)) {
                    const int h = dimensions.second, raise = static_cast<int>(baseSize * run.style.shift), fontAscent = TTF_FontAscent(f);
                    if (merges()) { line.back().text += part; line.back().rect.w += w; }
                    else line.push_back({part, run.style, {x, raise - fontAscent, w, h}, {}, offset});
                    ascent = std::max(ascent, fontAscent - raise); descent = std::max(descent, h - fontAscent + raise);
                    x += w; lineHeight = std::max(lineHeight, std::max(h, static_cast<int>(baseSize * run.style.scale * run.style.leading)));
                }
                at += size; offset += size;
            }
        }
        flush(); y += static_cast<int>(baseSize * block.style.after);
    }
    if (pages.size() > 1 && pages.back().items.empty()) pages.pop_back();
    return pages;
}
size_t documentPage(const std::vector<IPage>& pages, size_t offset) {
    auto it = std::upper_bound(pages.begin(), pages.end(), offset, [](size_t value, const IPage& p) { return value < p.offset; });
    return it == pages.begin() ? 0 : static_cast<size_t>(it - pages.begin() - 1);
}
ISpeechPage speechPage(const IPage& page) {
    ISpeechPage result;
    for (const auto& item : page.items) {
        if (item.text.empty() || item.image) continue;
        if (!result.offsets.empty() && item.offset > result.offsets.back() + 1) {
            result.text += '\n'; result.offsets.push_back(item.offset - 1);
        }
        result.text += item.text;
        for (size_t i = 0; i < item.text.size(); ++i) result.offsets.push_back(item.offset + i);
    }
    return result;
}
void drawPage(SDL_Renderer* renderer, const IPage& page, const FontLookup& font, SDL_Color color, const std::vector<IHighlight>& highlights, std::pair<size_t, size_t> speaking) {
    for (const auto& item : page.items) {
        if (!item.text.empty() && item.offset < speaking.second && item.offset + item.text.size() > speaking.first) {
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, 82, 165, 125, 90);
            SDL_RenderFillRect(renderer, &item.rect);
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
        }
        for (const auto& mark : highlights) {
            const auto begin = std::max(item.offset, mark.start), end = std::min(item.offset + item.text.size(), mark.end);
            if (begin >= end || item.text.empty()) continue;
            int left = 0, width = 0, height = 0;
            TTF_SizeUTF8(font(item.style), item.text.substr(0, begin - item.offset).c_str(), &left, &height);
            TTF_SizeUTF8(font(item.style), item.text.substr(begin - item.offset, end - begin).c_str(), &width, &height);
            const SDL_Color colors[]{{194, 142, 48, 255}, {69, 143, 157, 255}, {190, 104, 132, 255}};
            const auto c = colors[std::clamp(mark.color, 0, 2)];
            SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
            const SDL_Rect line{item.rect.x + left, item.rect.y + item.rect.h - 2, width, 2};
            SDL_RenderFillRect(renderer, &line);
        }

        if (item.image) SDL_RenderCopy(renderer, item.image.get(), nullptr, &item.rect);
        else text(renderer, item.text, item.rect.x, item.rect.y, font(item.style), color, item.rect.w);
    }
}
void drawBook(SDL_Renderer* renderer, const IBook& book, const Texture& cover, SDL_Rect r,
        bool selected, bool dark, TTF_Font* font, TTF_Font* small) {
    const SDL_Color ink = dark ? SDL_Color{233,233,221,255} : SDL_Color{34,48,46,255};
    const SDL_Color muted = dark ? SDL_Color{165,180,171,255} : SDL_Color{91,108,99,255};
    SDL_SetRenderDrawColor(renderer, dark ? 43 : 226, dark ? 58 : 233, dark ? 51 : 222, 255);
    if (selected) {
        SDL_RenderFillRect(renderer, &r);
        SDL_SetRenderDrawColor(renderer, 70, 133, 103, 255);
        for (int i = 0; i < 3; ++i) { SDL_Rect border{r.x+i,r.y+i,r.w-2*i,r.h-2*i}; SDL_RenderDrawRect(renderer,&border); }
    }
    SDL_Rect image{r.x+16,r.y+12,80,112};
    if (cover) {
        int w,h; SDL_QueryTexture(cover.get(),nullptr,nullptr,&w,&h);
        const float scale = std::min(80.f/w,112.f/h); image.w=w*scale;image.h=h*scale;
        SDL_RenderCopy(renderer,cover.get(),nullptr,&image);
    } else {
        SDL_SetRenderDrawColor(renderer, dark ? 64 : 207, dark ? 77 : 218, dark ? 67 : 205,255); SDL_RenderFillRect(renderer,&image);
        text(renderer,"微信读书",image.x+4,image.y+44,small,muted,72);
    }
    text(renderer,book.author,r.x+112,r.y+20,small,muted,r.w-128);
    text(renderer,book.progress>=0 ? "已读 "+std::to_string(book.progress)+"%" : "尚无阅读进度",r.x+112,r.y+60,small,muted,r.w-128);
    const auto title = wrapText(book.title, r.w-32, [&](const std::string& value) { int w=0; TTF_SizeUTF8(font,value.c_str(),&w,nullptr);return w; });
    for(size_t i=0;i<std::min<size_t>(2,title.size());++i)
        text(renderer,title[i].text + (i==1 && title.size()>2 ? "…" : ""),r.x+16,r.y+140+i*28,font,ink,r.w-32);
}
void drawSync(SDL_Renderer* renderer, int x, int y, int64_t seconds, SyncState state, bool dark, TTF_Font* font) {
    const SDL_Color ink = state == SyncState::Failed ? SDL_Color{186,85,63,255} : dark ? SDL_Color{169,195,178,255} : SDL_Color{70,112,89,255};
    SDL_SetRenderDrawColor(renderer, ink.r, ink.g, ink.b, 255);
    constexpr double pi = 3.141592653589793;
    const double angle = std::min<int64_t>(60, seconds) * 2 * pi / 60;
    for (int dy = -10; dy <= 10; ++dy) for (int dx = -10; dx <= 10; ++dx) {
        const int radius = dx * dx + dy * dy;
        double theta = std::atan2(dx, -dy); if (theta < 0) theta += 2 * pi;
        if ((radius >= 81 && radius <= 100) || (state == SyncState::Pending && radius < 65 && theta < angle))
            SDL_RenderDrawPoint(renderer, x + dx, y + dy);
    }
    if (state == SyncState::Failed) {
        SDL_RenderDrawLine(renderer, x, y - 5, x, y + 2); SDL_RenderDrawPoint(renderer, x, y + 6);
    } else if (state == SyncState::Saved) {
        SDL_RenderDrawLine(renderer, x - 5, y, x - 1, y + 4); SDL_RenderDrawLine(renderer, x - 1, y + 4, x + 5, y - 4);
    } else if (state == SyncState::Sending) {
        SDL_RenderDrawLine(renderer, x - 5, y - 3, x + 4, y - 3); SDL_RenderDrawLine(renderer, x + 4, y - 3, x + 1, y - 6);
        SDL_RenderDrawLine(renderer, x + 5, y + 3, x - 4, y + 3); SDL_RenderDrawLine(renderer, x - 4, y + 3, x - 1, y + 6);
    }
    if (seconds) {
        const auto value = seconds < 3600 ? std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60) : std::to_string(seconds / 3600) + "h " + std::to_string(seconds % 3600 / 60) + "m";
        text(renderer, value, x + 20, y - TTF_FontHeight(font) / 2, font, ink, 145);
    }
}
void drawReaderHeader(SDL_Renderer* renderer, const std::string& title, const std::string& status,
        const std::string& page, int64_t seconds, SyncState state, bool dark, TTF_Font* heading, TTF_Font* label, TTF_Font* small) {
    const SDL_Color ink = dark ? SDL_Color{231,228,218,255} : SDL_Color{36,47,49,255};
    const SDL_Color muted = dark ? SDL_Color{169,177,179,255} : SDL_Color{88,105,107,255};
    text(renderer, title, 96, 40, heading, ink, 910);
    text(renderer, "设置", 1120, 48, label, ink, 96);
    text(renderer, status, 96, 94, small, muted, 688);
    drawSync(renderer, 824, 108, seconds, state, dark, small);
    text(renderer, page, 1040, 94, label, muted, 144);
}
void drawDownloads(SDL_Renderer* renderer, const std::vector<IDownload>& books, size_t selection,
        const std::string& active, bool dark, TTF_Font* heading, TTF_Font* label, TTF_Font* small) {
    const SDL_Color ink = dark ? SDL_Color{231,228,218,255} : SDL_Color{36,47,49,255};
    const SDL_Color muted = dark ? SDL_Color{169,177,179,255} : SDL_Color{88,105,107,255};
    const auto bytes = [](uint64_t n) { char value[32]; std::snprintf(value, sizeof(value), "%.1f MB", n / 1048576.); return std::string(value); };
    uint64_t total = 0; for (const auto& book : books) total += book.bytes;
    text(renderer, "下载管理", 96, 40, heading, ink, 880);
    text(renderer, "返回", 1120, 48, label, ink, 96);
    text(renderer, std::to_string(books.size()) + " 本 · " + bytes(total), 96, 98, small, muted, 700);
    if (books.empty()) text(renderer, "暂无缓存，打开一本书后可在目录按 X 下载全书。", 96, 280, label, muted, 1088);
    const size_t first = selection / 4 * 4;
    for (size_t i = first; i < std::min(first + 4, books.size()); ++i) {
        const auto& book = books[i]; const int y = 152 + static_cast<int>(i - first) * 112;
        if (i == selection) {
            SDL_SetRenderDrawColor(renderer, dark ? 45 : 222, dark ? 64 : 232, dark ? 65 : 225, 255);
            const SDL_Rect selected{80,y,1120,100}; SDL_RenderFillRect(renderer, &selected);
            SDL_SetRenderDrawColor(renderer, 70,133,103,255);
            const SDL_Rect edge{80,y,3,100}; SDL_RenderFillRect(renderer, &edge);
        }
        text(renderer, book.book.title, 104, y + 9, label, ink, 720);
        const bool running = book.book.id == active;
        text(renderer, book.complete() ? "已下载" : running ? "下载中" : "部分缓存", 1060, y + 12, small, muted, 112);
        text(renderer, book.book.author, 104, y + 46, small, muted, 540);
        const auto count = std::to_string(book.completed) + " / " + std::to_string(book.total) + " 章 · " + bytes(book.bytes);
        text(renderer, count, 752, y + 46, small, muted, 420);
        SDL_SetRenderDrawColor(renderer, dark ? 62 : 202, dark ? 77 : 214, dark ? 73 : 204, 255);
        SDL_Rect track{104,y + 82,1072,4}; SDL_RenderFillRect(renderer, &track);
        SDL_SetRenderDrawColor(renderer, 70,133,103,255);
        track.w = book.total ? static_cast<int>(1072 * book.completed / book.total) : 0; SDL_RenderFillRect(renderer, &track);
    }
    text(renderer, std::to_string(books.empty() ? 0 : selection / 4 + 1) + " / " + std::to_string((books.size() + 3) / 4), 1040, 98, small, muted, 144);
    text(renderer, "A 阅读", 104, 671, label, muted, 260);
    text(renderer, "X 下载 / 暂停", 420, 671, label, muted, 300);
    text(renderer, "Y 清理", 800, 671, label, muted, 210);
    text(renderer, "B 返回", 1080, 671, label, muted, 120);
}
}
