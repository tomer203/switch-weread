#include "reader.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

int main() {
    using namespace weread;
    const std::string original = "中文🙂排版与English";
    const auto measure = [](const std::string& value) {
        int width = 0;
        for (unsigned char byte : value) if ((byte & 0xc0) != 0x80) width += 10;
        return width;
    };
    const auto lines = wrapText(original, 30, measure);
    std::string rebuilt;
    for (const auto& line : lines) {
        assert(line.offset == rebuilt.size());
        assert(measure(line.text) <= 30);
        rebuilt += line.text;
    }
    assert(rebuilt == original);
    assert(lines.front().text == "中文🙂");
    const auto newlines = wrapText("第一行\r\n第二行\r第三行", 1000, measure);
    assert(newlines.size() == 3 && newlines[1].text == "第二行" && newlines[2].text == "第三行");
    const auto narrow = wrapText(original, 1, measure);
    assert(narrow.size() == static_cast<size_t>(measure(original) / 10));
    bool invalid = false;
    try { wrapText(std::string("\xf0\x80", 2), 30, measure); } catch (const std::runtime_error&) { invalid = true; }
    assert(invalid);

    char directory[] = "/tmp/switch-weread-test-XXXXXX";
    assert(mkdtemp(directory));
    const auto path = std::string(directory) + "/progress.json";
    saveFile(path, "original");
    assert(mkdir((path + ".tmp").c_str(), 0700) == 0);
    bool failed = false;
    try { saveFile(path, "replacement"); } catch (const std::runtime_error&) { failed = true; }
    assert(failed);
    std::ifstream file(path);
    std::string saved;
    file >> saved;
    assert(saved == "original");
    file.close();
    assert(rmdir((path + ".tmp").c_str()) == 0);
    saveFile(path, "updated");
    file.open(path);
    file >> saved;
    assert(saved == "updated");
    file.close();
    assert(std::rename(path.c_str(), (path + ".bak").c_str()) == 0);
    recoverFile(path);
    file.open(path);
    file >> saved;
    assert(saved == "updated");
    file.close();
    assert(std::remove(path.c_str()) == 0);
    assert(rmdir(directory) == 0);
    std::cout << "reader: UTF-8 wrapping and recoverable save passed\n";
}
