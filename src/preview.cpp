#include "view.hpp"
#include <SDL_image.h>
#include <filesystem>
#include <iostream>
#include <map>
#include <tuple>

// Host-only preview: original specimen text, no account, cookies or network requests.
int main(int argc, char** argv) {
    using namespace weread;
    if (argc != 2) { std::cerr << "Usage: preview OUTPUT_DIRECTORY (run from repository root)\n"; return 1; }
    if (SDL_Init(0) || TTF_Init()) return 1;
    auto* canvas = SDL_CreateRGBSurfaceWithFormat(0, 1280, 720, 32, SDL_PIXELFORMAT_RGBA32);
    auto* renderer = SDL_CreateSoftwareRenderer(canvas);
    std::map<std::tuple<int,int,bool,int>, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>> fonts;
    int result = 0;
    try {
        if (!renderer) throw std::runtime_error(SDL_GetError());
        std::filesystem::create_directories(argv[1]);
        const FontLookup font = [&](const ITextStyle& style) {
            const int flags = (style.bold && !style.heading && style.family > 0 ? TTF_STYLE_BOLD : 0) | (style.italic ? TTF_STYLE_ITALIC : 0);
            const int size = static_cast<int>(30 * style.scale);
            const auto key = std::make_tuple(size, flags, style.heading || (style.bold && style.family <= 0), style.family);
            auto it = fonts.find(key);
            if (it == fonts.end()) {
                const char* path = style.family == 2 ? "romfs/LXGWWenKaiLite-Regular.ttf" : style.heading || (style.bold && style.family <= 0) ? "romfs/SourceHanSansCN-Medium.otf" :
                    style.family == 1 ? "romfs/SourceHanSerifCN-Regular.otf" : "romfs/SourceHanSansCN-Regular.otf";
                std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> face(TTF_OpenFont(path, size), TTF_CloseFont);
                if (!face) throw std::runtime_error(TTF_GetError());
                TTF_SetFontStyle(face.get(), flags); TTF_SetFontHinting(face.get(), TTF_HINTING_LIGHT); TTF_SetFontKerning(face.get(), 1);
                it = fonts.emplace(key, std::move(face)).first;
            }
            return it->second.get();
        };
        auto* heading = font({32.f / 30, 1.6f, 0, true, false, 0, true});
        auto* label = font({22.f / 30}); auto* small = font({.6f});
        const auto save = [&](const char* name) {
            SDL_RenderPresent(renderer);
            if (IMG_SavePNG(canvas, (std::string(argv[1]) + "/" + name).c_str())) throw std::runtime_error(IMG_GetError());
        };
        auto document = parseDocument(
            "<p class='opening'>那封信到达的时候，山里的第一场雨刚刚停下。</p>"
            "<p>我把窗户推开，潮湿的风带着草木的气息穿过房间。远处的山脊重新显露出来，一条细细的小路从村口伸向树林。桌上只有一杯温茶，和那封还没有拆开的信。</p>"
            "<p class='letter'>“等天气晴了，就沿着河流走一走吧。不要着急赶路，看看桥下的水，也看看那些你从前没有留意的树。”</p>"
            "<p>信末的字比前面小一些：<small>若是走累了，就在老桥边休息。</small>我读了两遍，把纸仔细折好。<strong>有些话，需要慢一点读。</strong></p>"
            "<p>河水的流速记作 v<sub>0</sub>，而那一天的时间，仿佛只与脚步有关。</p>"
            "<p>出门时，屋檐上的最后一滴水落在石阶上。路边的叶子还湿着，阳光从云隙里照下来。</p>",
            ".opening {font-style:italic;text-indent:0;margin-bottom:0.8em} .letter {font-family:KaiTi;text-indent:2em;line-height:1.6;margin-top:0.2em;margin-bottom:0.7em} small {font-size:0.8em}", true);
        auto pages = layoutDocument(renderer, document, 30, font);
        SDL_SetRenderDrawColor(renderer, 246,243,235,255); SDL_RenderClear(renderer);
        drawReaderHeader(renderer, "第十六章  山间来信", "21:36    电量 82%", "1 / " + std::to_string(pages.size()), 42, SyncState::Pending, false, heading, label, small);
        drawPage(renderer, pages.front(), font, {36,47,49,255});
        IPage help; help.items.push_back({"L/R 翻页  ↑ 听书/暂停  ↓ 停止  X 划线  B 目录  ZL/ZR 字号/语速", {22.f / 30}, {96,671,1088,32}, {}, 0});
        drawPage(renderer, help, font, {88,105,107,255}); save("reader.png");
        const std::vector<IDownload> downloads{
            {{"1","山间来信","林间手记","",0,24},18,32,5242880},
            {{"2","沿着河流散步","日常观察","",0,68},24,24,14680064},
            {{"3","城市的另一种语言","行走笔记","",0,12},6,40,2411724},
            {{"4","从一颗种子开始","自然札记","",0,40},16,16,8493465}};
        SDL_SetRenderDrawColor(renderer, 246,243,235,255); SDL_RenderClear(renderer);
        drawDownloads(renderer, downloads, 0, "1", false, heading, label, small); save("downloads.png");
        SDL_SetRenderDrawColor(renderer, 23,26,29,255); SDL_RenderClear(renderer);
        drawReaderHeader(renderer, "第十六章  山间来信", "21:36    电量 82%", "1 / " + std::to_string(pages.size()), 42, SyncState::Pending, true, heading, label, small);
        drawPage(renderer, pages.front(), font, {231,228,218,255}); drawPage(renderer, help, font, {169,177,179,255}); save("reader-dark.png");
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; result = 1; }
    fonts.clear(); SDL_DestroyRenderer(renderer); SDL_FreeSurface(canvas); TTF_Quit(); SDL_Quit(); return result;
}
