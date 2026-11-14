#include "document.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <cassert>
#include <stdexcept>

int main() {
    using namespace weread;
    const auto doc = parseDocument("<html><body><h1>标题</h1><p class='center'>中文<strong>加粗</strong><em>斜体</em></p><figure><img src='../images/a.png' alt='图一'><figcaption>图注</figcaption></figure><script>hidden</script></body></html>", ".center {text-align:center;text-indent:0} h1 {font-size:1.5em}", true);
    DocumentCache cache;
    auto cached = std::make_shared<IDocument>(doc);
    cache.put("book:1", cached);
    cache.put("book:2", cached);
    cache.put("book:3", cached);
    assert(cache.get("book:1") == cached);
    cache.put("other:1", cached);
    assert(!cache.get("book:2") && cache.get("other:1") == cached);
    auto incomplete = std::make_shared<IDocument>(doc);
    incomplete->warning = "image failed";
    cache.put("book:4", incomplete);
    assert(!cache.get("book:4"));
    auto oversized = std::make_shared<IDocument>(doc);
    oversized->images["large"] = std::string(49 * 1024 * 1024, 'x');
    cache.put("large:1", oversized);
    assert(!cache.get("large:1") && cache.get("book:1"));
    cache.clear();
    assert(!cache.get("book:1"));
    assert(doc.blocks.size() == 4);
    assert(resourceName("https://res.weread.qq.com/image.png?signature=test#figure") == "image.png");
    assert(doc.blocks[0].runs[0].style.bold && doc.blocks[0].runs[0].style.heading && doc.blocks[0].style.scale == 1.5f);
    assert(doc.blocks[1].style.align == 1 && doc.blocks[1].style.indent == 0);
    assert(doc.blocks[1].runs[1].style.bold && doc.blocks[1].runs[2].style.italic);
    assert(doc.blocks[2].image == "../images/a.png" && doc.blocks[2].alt == "图一");
    assert(doc.blocks[3].runs[0].text == "图注");
    const auto styled = parseDocument("<div class='letter'><p id='opening'>  开头\n<em>斜体\t文字</em>  后文 <span style='font-size:80%'>小字</span></p><p>次段</p></div>",
        ".letter {font-size:1.25em;font-family:KaiTi} #opening {text-indent:0;margin-bottom:1em} .letter > p {text-indent:1em} p {text-indent:3em}", true);
    assert(styled.blocks.size() == 2 && styled.blocks[0].style.indent == 0 && styled.blocks[1].style.indent == 1);
    assert(styled.blocks[0].runs[0].style.family == 2 && styled.blocks[0].style.after == 1);
    assert(styled.blocks[0].runs[1].text == "斜体 文字" && styled.blocks[0].runs[1].style.italic);
    assert(styled.blocks[0].runs.back().style.scale == 1); // 80% of inherited 1.25em, not of the reader default.
    const auto inlineFirst = parseDocument("<p><span style='font-size:0.7em'>小字</span>正文<sup>1</sup><sub>2</sub></p>", "", true);
    assert(inlineFirst.blocks[0].style.scale == 1 && inlineFirst.blocks[0].runs[0].style.scale == .7f);
    assert(inlineFirst.blocks[0].runs[2].style.shift < 0 && inlineFirst.blocks[0].runs[3].style.shift > 0);
    const auto poem = parseDocument("<pre>first  line\n  second line</pre>", "", true);
    assert(poem.blocks[0].runs[0].text == "first  line\n  second line" && poem.blocks[0].style.preformatted);
    const auto annotated = parseDocument("<p>前文<img class='extra qqreader-footnote' src='../Images/note.png' alt='译者的说明'/>后文<img class='qqreader-footnote' src='../Images/note.png' alt='另一条说明'/></p><img src='map.jpg'/>", "", true);
    assert(annotated.blocks[0].runs.size() == 4);
    std::string paragraph;
    for (const auto& run : annotated.blocks[0].runs) paragraph += run.text;
    assert(paragraph == "前文[1]后文[2]");
    size_t imageCount = 0;
    for (const auto& block : annotated.blocks) if (!block.image.empty()) { ++imageCount; assert(block.image == "map.jpg"); }
    assert(imageCount == 1);
    assert(annotated.blocks[annotated.blocks.size()-2].runs[0].text == "[1] 译者的说明");
    assert(annotated.blocks.back().runs[0].text == "[2] 另一条说明");
    assert(annotated.blocks.back().offset > annotated.blocks[0].offset);
    const auto plain = parseDocument("第一段\n第二段", "", false);
    assert(plain.blocks.size() == 2 && plain.blocks[1].offset == std::string("第一段").size()+1);
    bool failed = false;
    try { unpackImages("invalid archive"); } catch (const std::runtime_error&) { failed = true; }
    assert(failed);
    char buffer[4096]; size_t used = 0;
    auto* out = archive_write_new(); archive_write_set_format_ustar(out);
    assert(archive_write_open_memory(out, buffer, sizeof(buffer), &used) == ARCHIVE_OK);
    auto* entry = archive_entry_new(); archive_entry_set_pathname(entry, "../../image.png");
    archive_entry_set_size(entry, 4); archive_entry_set_filetype(entry, AE_IFREG); archive_entry_set_perm(entry, 0600);
    assert(archive_write_header(out, entry) == ARCHIVE_OK); assert(archive_write_data(out, "test", 4) == 4);
    archive_entry_free(entry); archive_write_close(out); archive_write_free(out);
    const auto images = unpackImages(std::string(buffer, used));
    assert(images.at("image.png") == "test"); // Resources stay in memory; archive paths never reach disk.
}
