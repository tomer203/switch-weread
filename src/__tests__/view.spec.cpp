#include "view.hpp"
#include <tuple>
#include <SDL_image.h>
#include <cassert>
#include <cstdlib>
#include <map>

int main(int argc, char** argv) {
    using namespace weread;
    assert(SDL_Init(0)==0 && TTF_Init()==0);
    auto* canvas = SDL_CreateRGBSurfaceWithFormat(0,1280,720,32,SDL_PIXELFORMAT_RGBA32);
    auto* renderer = SDL_CreateSoftwareRenderer(canvas); assert(renderer);
    const char* path = std::getenv("WEREAD_TEST_FONT");
    if (!path) path = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    std::map<std::tuple<int,int,bool>,TTF_Font*> fonts;
    int size = 30;
    const FontLookup font = [&](const ITextStyle& style) {
        const auto key = std::make_tuple(static_cast<int>(size*style.scale), (style.bold && !style.heading?TTF_STYLE_BOLD:0)|(style.italic?TTF_STYLE_ITALIC:0), style.heading);
        if (!fonts.count(key)) { const char* heading = std::getenv("WEREAD_TEST_HEADING_FONT"); fonts[key]=TTF_OpenFont(style.heading && heading ? heading : path,std::get<0>(key)); assert(fonts[key]); TTF_SetFontStyle(fonts[key],std::get<1>(key)); }
        return fonts[key];
    };
    {
        auto doc = parseDocument("<h1>在纸页之间，重新发现阅读</h1><p>原生阅读保留段落的呼吸，也保留<strong>值得注意的重点</strong>。字号调整后，文字和插图一起重新分页。</p><p class='caption'>图文排版示例 · 并非实际书籍内容</p><img src='image.bmp' alt='插图'><p>图片按原始比例显示，下一段会继续排在图片之后。</p>",".caption {text-indent:0;text-align:center;font-size:0.8em}",true);
        auto* img = SDL_CreateRGBSurfaceWithFormat(0,640,240,32,SDL_PIXELFORMAT_RGBA32);
        SDL_FillRect(img,nullptr,SDL_MapRGB(img->format,213,227,217));
        SDL_Rect a{60,44,180,150},b{300,80,250,80};
        SDL_FillRect(img,&a,SDL_MapRGB(img->format,89,133,107)); SDL_FillRect(img,&b,SDL_MapRGB(img->format,155,183,161));
        std::string bytes(1024*1024,'\0'); auto* rw = SDL_RWFromMem(bytes.data(),bytes.size());
        assert(SDL_SaveBMP_RW(img,rw,0)==0);bytes.resize(SDL_RWtell(rw));SDL_FreeRW(rw);SDL_FreeSurface(img);
        doc.images["image.bmp"]=bytes;
        auto pages=layoutDocument(renderer,doc,size,font);assert(pages.size()>=2);
        for (int value : {24,30,40}) {
            size = value;
            assert(countDocumentPages(doc, size, font, [] { return false; }) == layoutDocument(renderer, doc, size, font).size());
        }
        size = 30;
        bool cancelled = false;
        try { countDocumentPages(doc, size, font, [] { return true; }); } catch (const std::runtime_error&) { cancelled = true; }
        assert(cancelled);
        bool image=false,bold=false;
        for(const auto& p:pages) for(const auto& item:p.items) {
            assert(item.rect.x>=96 && item.rect.x+item.rect.w<=1184 && item.rect.y>=146 && item.rect.y+item.rect.h<=602);
            if(item.image){image=true;assert(std::abs(item.rect.w*240-item.rect.h*640)<640);}
            if(item.style.bold)bold=true;
        }
        assert(image && bold);
        const auto saved=pages.back().offset;size=40;
        const auto larger=layoutDocument(renderer,doc,size,font);
        assert(documentPage(larger,saved)<larger.size());
        const auto nextChapter = parseDocument("<p>Next chapter body</p>", "", true);
        size = 24;
        const auto smallChapter = layoutDocument(renderer, nextChapter, size, font);
        size = 40;
        DocumentCache cache;
        cache.put("book:next", std::make_shared<IDocument>(nextChapter));
        const auto nextPages = layoutDocument(renderer, *cache.get("book:next"), size, font);
        assert(nextPages.front().items.front().rect.w > smallChapter.front().items.front().rect.w);
        assert(nextPages.front().items.front().rect.h > smallChapter.front().items.front().rect.h);
        size=30;
        const auto baseline = layoutDocument(renderer, parseDocument("<p>Normal <span style='font-size:0.7em'>small</span><sup>1</sup></p>", "", true), size, font);
        const auto& aligned = baseline.front().items;
        assert(aligned.size() == 3);
        assert(aligned[0].rect.y + TTF_FontAscent(font(aligned[0].style)) == aligned[1].rect.y + TTF_FontAscent(font(aligned[1].style)));
        assert(aligned[2].rect.y + TTF_FontAscent(font(aligned[2].style)) < aligned[0].rect.y + TTF_FontAscent(font(aligned[0].style)));
        std::string cjk;
        for (int i = 0; i < 100; ++i) cjk += "山川（远处），灯火。“河流”。";
        const auto wrapped = layoutDocument(renderer, parseDocument("<p>" + cjk + "</p>", "", true), size, font);
        for (const auto& p : wrapped) for (const auto& item : p.items) {
            assert(item.rect.x >= 96 && item.rect.x + item.rect.w <= 1184);
            const auto first = item.text.substr(0, 3), last = item.text.substr(item.text.size() - 3);
            assert(first != "，" && first != "。" && first != "）" && first != "”" && last != "（" && last != "“");
        }
        SDL_SetRenderDrawColor(renderer,246,243,235,255);SDL_RenderClear(renderer);
        drawPage(renderer,pages[0],font,{36,47,49,255});SDL_RenderPresent(renderer);
        if(argc>1) {
            assert(IMG_SavePNG(canvas,(std::string(argv[1])+"-reader.png").c_str())==0);
            SDL_SetRenderDrawColor(renderer,246,243,235,255);SDL_RenderClear(renderer);
            drawPage(renderer,pages[1],font,{36,47,49,255});SDL_RenderPresent(renderer);
            assert(IMG_SavePNG(canvas,(std::string(argv[1])+"-image.png").c_str())==0);
        }
        SDL_SetRenderDrawColor(renderer,246,243,235,255);SDL_RenderClear(renderer);
        std::vector<IBook> books{{"1","时间的形状：生活与观察","作者甲","",0,32},{"2","山间的来信","作者乙","",0,18},{"3","从一颗种子开始","作者丙","",0,0},{"4","城市的另一种语言","作者丁","",0,76},{"5","关于设计的日常思考","作者戊","",0,40},{"6","沿着河流散步","作者己","",0,12},{"7","如何理解一幅画","作者庚","",0,95},{"8","与世界保持好奇","作者辛","",0,5}};
        IPage heading;heading.items.push_back({"我的书架 · 布局示例",{1.2f,1.6f,0,true},{64,40,1000,46},{},0});
        heading.items.push_back({"最近阅读 · 8 本",{.73f},{64,104,1000,32},{},0});
        drawPage(renderer,heading,font,{36,47,49,255});
        for(size_t i=0;i<books.size();++i)drawBook(renderer,books[i],{}, {64+static_cast<int>(i%4)*288,168+static_cast<int>(i/4)*224,272,212},i==0,false,font({.8f}),font({.6f}));
        SDL_RenderPresent(renderer);
        if(argc>1)assert(IMG_SavePNG(canvas,(std::string(argv[1])+"-shelf.png").c_str())==0);
        auto* label = font({22.f / 30}); auto* small = font({.6f});
        for (const auto& value : {"4%", "87%", "113 / 298", "9999 / 10000"}) {
            const auto status = readerStatusLayout(value, 42, label, small);
            assert(status.sync.x + status.sync.w < status.progress.x);
            SDL_SetRenderDrawColor(renderer,255,255,255,255); SDL_RenderClear(renderer);
            drawReaderHeader(renderer, "", "", value, 42, SyncState::Pending, false, font({1.f}), label, small);
            SDL_RenderPresent(renderer);
            int rightmost = -1;
            for (int y = 94; y < 132; ++y) for (int x = status.progress.x; x < 1200; ++x) {
                const auto pixel = reinterpret_cast<Uint32*>(static_cast<Uint8*>(canvas->pixels) + y * canvas->pitch)[x];
                Uint8 r,g,b,a; SDL_GetRGBA(pixel, canvas->format, &r,&g,&b,&a);
                if (r < 230 && g < 230 && b < 230) rightmost = std::max(rightmost, x);
            }
            assert(rightmost >= 1180 && rightmost < 1184); // Visible glyphs stay aligned to the reading column's right edge.
        }
    }
    for(auto& [key,f]:fonts){(void)key;TTF_CloseFont(f);}
    SDL_DestroyRenderer(renderer);SDL_FreeSurface(canvas);TTF_Quit();SDL_Quit();
}
