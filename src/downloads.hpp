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
    std::vector<IDownload> list() const;
    void erase(const std::string& book);
private:
    std::string directory(const std::string& book) const;
    std::string _directory;
    mutable std::recursive_mutex _mutex;
};
}
