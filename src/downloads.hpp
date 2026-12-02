#pragma once
#include "client.hpp"
#include <mutex>

namespace weread {
struct IDownload {
    IBook book;
    size_t completed = 0, total = 0;
    uint64_t bytes = 0;
    bool complete() const { return total && completed == total; }
};
class DownloadStore {
public:
    explicit DownloadStore(std::string directory);
    void saveShelf(const std::vector<IBook>& books);
    std::vector<IBook> shelf() const;
    void begin(const IBook& book, const std::vector<IChapter>& chapters);
    std::vector<IChapter> chapters(const std::string& book) const;
    void save(const std::string& book, int chapter, const IDocument& document);
    std::shared_ptr<IDocument> load(const std::string& book, int chapter) const;
    // Cheap resume test for the whole-book downloader: it compares the recorded size with the
    // file on disk instead of reading and hashing the chapter, which costs seconds per chapter on SD.
    bool cached(const std::string& book, int chapter) const;
    std::vector<IDownload> list() const;
    std::string pageIndexKey(const std::string& book, const std::vector<IChapter>& catalog, const std::string& layout) const;
    std::vector<size_t> pageCounts(const std::string& book, const std::string& key, size_t chapters) const;
    void savePageCounts(const std::string& book, const std::string& key, const std::vector<size_t>& counts);
    void erase(const std::string& book);
private:
    std::string directory(const std::string& book) const;
    std::string _directory;
    mutable std::recursive_mutex _mutex;
};
}
