#include "reading.hpp"
#include "sync.hpp"
#include <filesystem>
#include <unistd.h>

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
    char temp[] = "/tmp/weread-clock-XXXXXX"; assert(mkdtemp(temp));
    const auto path = std::string(temp) + "/reading.json";
    ReadingLedger ledger(path);
    ReadingTime clock;
    clock.tick(0, "123", true, false);
    for (int i = 1; i <= 130; ++i) clock.tick(i * 1000, "123", true, false);
    assert(clock.pendingSeconds("123") == 120); // Idle time stops after two minutes.
    clock.checkpoint(ledger);
    clock.checkpoint(ledger);
    assert(ledger.pending("123") == 120 && !clock.pendingSeconds());
    clock.tick(131000, "123", true, true);
    clock.tick(132000, "123", true, false);
    assert(clock.pendingSeconds() == 1);
    clock.tick(3600000, "123", true, false); // Suspension cannot become reading time.
    clock.pause();
    clock.tick(3601000, "123", true, false);
    assert(clock.pendingSeconds() == 1);
    clock.tick(3602000, "123", true, false);
    clock.tick(3603000, "456", true, false);
    clock.tick(3604000, "456", true, false);
    assert(clock.pendingSeconds("123") == 2 && clock.pendingSeconds("456") == 1);
    clock.tick(3605000, "", false, false);
    clock.tick(3606000, "", false, true);
    clock.checkpoint(ledger);
    assert(ledger.pending("123") == 122 && ledger.pending("456") == 1);
    ReadingLedger restarted(path);
    assert(restarted.pending() == 123);
    // A failed SD write keeps the live clock available for retry.
    ReadingLedger unavailable(std::string(temp) + "/missing/reading.json");
    clock.tick(3607000, "123", true, true);
    clock.tick(3608500, "123", true, false);
    bool failed = false;
    try { clock.checkpoint(unavailable); } catch (const std::runtime_error&) { failed = true; }
    assert(failed && clock.pendingSeconds() == 1);
    clock.checkpoint(ledger);
    clock.tick(3609000, "123", true, false);
    clock.checkpoint(ledger);
    assert(ledger.pending("123") == 124); // Fractional seconds survive checkpoints.
    std::filesystem::remove_all(temp);

    const std::string html = R"(<script>window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"43208843"},"token":"stale-page-token","psvts":"test-ps","pclts":"","progress":{"book":{"chapterUid":119,"chapterIdx":12,"chapterOffset":1543,"progress":25.0,"summary":"读书! '你好'"}}}};(function(){})();</script>)";
    const std::string cloud = R"({"book":{"chapterUid":119,"chapterIdx":12,"chapterOffset":1543,"progress":25.0,"summary":"读书! '你好'"}})";
    const auto output = makeReadReport(html, cloud, "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2", "test-reader-token");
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
    checkReadReceipt(R"({"succ":true})");
    checkReadReceipt(R"({"success":1})");
    checkReadReceipt(R"({"success":true})");
    for (const char* text : {"{}", "not-json", R"({"errCode":-2010,"synckey":12})", R"({"succ":0,"synckey":12})"}) {
        bool rejected = false;
        try { checkReadReceipt(text); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    for (const auto& invalid : {std::string("<html>login required</html>"),
            std::string(R"(window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"999"}}};(function)"),
            std::string(R"(window.__INITIAL_STATE__={"reader":{"bookInfo":{"bookId":"43208843"},"token":""}};(function)")}) {
        bool rejected = false;
        try { makeReadReport(invalid, cloud, "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2", "test-reader-token"); }
        catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    bool oversized = false;
    try { makeReadReport(html, cloud, "43208843", 61, 1780666397000, 123, "SwitchWeRead/0.1.2", "test-reader-token"); }
    catch (const std::runtime_error&) { oversized = true; }
    assert(oversized);
    bool missingToken = false;
    try { makeReadReport(html, cloud, "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2", ""); }
    catch (const std::runtime_error&) { missingToken = true; }
    assert(missingToken); // Page state cannot substitute for the /web/getConfig credential.
    bool rejected = false;
    try { makeReadReport(html, "{}", "43208843", 30, 1780666397000, 123, "SwitchWeRead/0.1.2", "test-reader-token"); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected); // Missing cloud progress must never overwrite it with a guessed position.
}
