#include "reading.hpp"

#include <jansson.h>
#include <cassert>
#include <memory>
#include <stdexcept>

int main() {
    weread::ListeningTimer listeningTimer;
    listeningTimer.start(1000, 15, "book:chapter");
    assert(!listeningTimer.expired(900999, "book:chapter") && listeningTimer.expired(901000, "book:chapter"));
    listeningTimer.start(0, -1, "book:chapter");
    assert(!listeningTimer.expired(999999, "book:chapter"));
    assert(listeningTimer.expired(1, "book:chapter", true) && listeningTimer.expired(1, "book:next"));
    listeningTimer.start(0, 0, "book:chapter"); assert(!listeningTimer.expired(999999, "book:next", true));
    weread::AutoPageTimer timer;
    assert(!timer.tick(1000, 5, true, false, "page1"));
    for (int t = 2000; t < 6000; t += 1000) assert(!timer.tick(t, 5, true, false, "page1"));
    assert(timer.tick(6000, 5, true, false, "page1"));
    assert(!timer.tick(7000, 5, true, false, "page2"));
    assert(!timer.tick(8000, 5, true, true, "page2"));
    assert(!timer.tick(9000, 5, false, false, "page2"));
    assert(!timer.tick(20000, 5, true, false, "page2"));
    assert(!timer.tick(21000, 0, true, false, "page2"));
    using namespace weread;
    ReadingTime clock;
    clock.tick(0, "123", true, false);
    for (int i = 1; i <= 130; ++i) clock.tick(i * 1000, "123", true, false);
    assert(clock.take().at("123") == 120); // Idle time stops after two minutes.
    assert(clock.take().empty()); // An interval is never sent twice.
    clock.tick(131000, "123", true, true);
    clock.tick(132000, "123", true, false);
    assert(clock.take().at("123") == 1);
    clock.tick(3600000, "123", true, false); // Suspension cannot become reading time.
    assert(clock.take().empty());
    clock.pause();
    clock.tick(3601000, "123", true, false);
    assert(clock.take().empty());
    clock.tick(3602000, "123", true, false);
    clock.tick(3603000, "456", true, false);
    clock.tick(3604000, "456", true, false);
    const auto books = clock.take();
    assert(books.at("123") == 1 && books.at("456") == 1);
    clock.tick(3605000, "", false, false);
    clock.tick(3606000, "", false, true);
    assert(clock.take().empty());

    const std::string html = R"(<script>window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"43208843"},"token":"test-reader-token","psvts":"test-ps","pclts":"","progress":{"book":{"chapterUid":119,"chapterIdx":12,"chapterOffset":1543,"progress":25.0,"summary":"读书! '你好'"}}}};(function(){})();</script>)";
    const std::string cloud = R"({"book":{"chapterUid":119,"chapterIdx":12,"chapterOffset":1543,"progress":25.0,"summary":"读书! '你好'"}})";
    const auto output = makeReadReport(html, cloud, "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2");
    std::unique_ptr<json_t, decltype(&json_decref)> payload(json_loads(output.c_str(), 0, nullptr), json_decref);
    assert(payload);
    assert(json_integer_value(json_object_get(payload.get(), "rt")) == 30);
    assert(json_integer_value(json_object_get(payload.get(), "co")) == 1543);
    assert(json_integer_value(json_object_get(payload.get(), "ci")) == 12);
    assert(json_integer_value(json_object_get(payload.get(), "pr")) == 25);
    assert(std::string(json_string_value(json_object_get(payload.get(), "c"))) == "07e323f027707e1cd7dc674");
    assert(std::string(json_string_value(json_object_get(payload.get(), "sm"))) == "读书! '你好'");
    // Independently calculated SHA-256 and web query-signature interoperability vectors.
    assert(std::string(json_string_value(json_object_get(payload.get(), "sg"))) == "92280e05154d3d6fdae70a2d1596347e0d419f76b7c7b1f50f9e20bde0af14bf");
    assert(std::string(json_string_value(json_object_get(payload.get(), "s"))) == "8bd445d9");
    assert(output.find("test-reader-token") == std::string::npos);
    checkReadReceipt(R"({"synckey":1234})");
    checkReadReceipt(R"({"succ":1})");
    for (const char* text : {"{}", "not-json", R"({"errCode":-2010,"synckey":12})", R"({"succ":0,"synckey":12})"}) {
        bool rejected = false;
        try { checkReadReceipt(text); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    for (const auto& invalid : {std::string("<html>login required</html>"),
            std::string(R"(window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"999"}}};(function)"),
            std::string(R"(window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"43208843"},"token":""}};(function)")}) {
        bool rejected = false;
        try { makeReadReport(invalid, cloud, "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2"); }
        catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    bool rejected = false;
    try { makeReadReport(html, "{}", "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2"); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected); // Missing cloud progress must never overwrite it with a guessed position.
}
