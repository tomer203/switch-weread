#include "sync.hpp"
#include <cassert>
#include <filesystem>
#include <unistd.h>

struct IRemote : weread::IReadingRemote {
    int64_t cloud = 1000;
    int sent = 0, seconds = 0, reject = 0, refreshed = 0;
    bool timeout = false, invalid = false;
    std::string readingProgress(const std::string&) override {
        return invalid ? "{}" : "{\"book\":{\"readingTime\":" + std::to_string(cloud) + "}}";
    }
    std::string prepareReport(const std::string&, const std::string&, int value, int64_t, bool refresh) override {
        seconds = value; if (refresh) ++refreshed; return "payload";
    }
    void sendReport(const std::string&, const std::string&) override {
        ++sent;
        if (reject) { const auto code = reject; reject = 0; throw weread::ReportRejected(code); }
        if (timeout) throw std::runtime_error("timeout");
    }
};
int main() {
    using namespace weread;
    char temp[] = "/tmp/weread-sync-XXXXXX"; assert(mkdtemp(temp));
    const auto path = std::string(temp) + "/reading.json";
    int64_t time = 1000000;
    const auto now = [&] { return time; };
    IRemote remote;
    {
        ReadingLedger ledger(path); ledger.add({{"1", 90000}});
        auto result = syncReading(ledger, remote, now);
        assert(result.error.empty() && remote.sent == 1 && remote.seconds == 60);
        assert(ledger.pending() == 90); // Acknowledgement alone cannot consume time.
    }
    {
        ReadingLedger ledger(path);
        time += 5000;
        syncReading(ledger, remote, now);
        assert(remote.sent == 1 && ledger.pending() == 90); // Restart must not replay an ambiguous POST.
        remote.cloud += 25;
        syncReading(ledger, remote, now);
        assert(ledger.pending() == 65 && remote.sent == 1);
        time += 55000;
        syncReading(ledger, remote, now);
        assert(remote.sent == 1); // Partial credit waits for readback before retrying the remainder.
        remote.cloud += 35;
        syncReading(ledger, remote, now);
        assert(ledger.pending() == 30 && remote.sent == 2 && remote.seconds == 30);
        remote.cloud += 30;
        syncReading(ledger, remote, now);
        assert(ledger.pending() == 0 && remote.sent == 2);
    }
    {
        ReadingLedger ledger(std::string(temp) + "/timeout.json"); ledger.add({{"1", 60000}});
        remote.timeout = true; const int before = remote.sent;
        assert(!syncReading(ledger, remote, now).error.empty());
        remote.timeout = false; time += 60000;
        syncReading(ledger, remote, now);
        assert(remote.sent == before + 1 && ledger.pending() == 60);
        remote.cloud += 20; syncReading(ledger, remote, now);
        assert(ledger.pending() == 40);
        time += 240000; syncReading(ledger, remote, now);
        assert(remote.sent == before + 2 && remote.seconds == 40); // Five-minute reconciliation window elapsed.
        remote.cloud += 40; syncReading(ledger, remote, now); assert(!ledger.pending());
    }
    {
        ReadingLedger ledger(std::string(temp) + "/token.json"); ledger.add({{"1", 90000}, {"2", 20000}});
        const int before = remote.sent;
        remote.reject = -2054;
        assert(syncReading(ledger, remote, now, "2").error.empty());
        assert(remote.sent == before + 2 && remote.refreshed == 1 && remote.seconds == 20);
        assert(ledger.pending() == 110 && ledger.ready("1", time) == 0);
        remote.cloud += 20; time += 59000; syncReading(ledger, remote, now);
        assert(remote.sent == before + 2 && ledger.pending() == 90);
        time += 1000; syncReading(ledger, remote, now);
        assert(remote.sent == before + 3 && remote.seconds == 60); // Rate limit is shared by all books.
    }
    {
        ReadingLedger ledger(std::string(temp) + "/rejected.json"); ledger.add({{"1", 60000}});
        remote.reject = -2010;
        assert(!syncReading(ledger, remote, now).error.empty());
        assert(ledger.pending() == 60 && ledger.ready("1", time) == 60);
        const int before = remote.sent;
        remote.invalid = true; assert(!syncReading(ledger, remote, now).error.empty()); remote.invalid = false;
        assert(remote.sent == before && ledger.pending() == 60);
        ReadingLedger otherAccount(std::string(temp) + "/other-account.json"); assert(!otherAccount.pending());
    }
    std::filesystem::remove_all(temp);
}
