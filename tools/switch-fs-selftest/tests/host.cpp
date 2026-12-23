#include "../source/probe.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
using namespace selftest;
namespace fs = std::filesystem;

struct Unexpected : Standard {
    bool write(const string& p) {
        if (!Standard::write(p)) return false;
        std::ofstream(p + ".unexpected") << "keep";
        return true;
    }
};
struct Nonempty : Standard {
    bool rmdir(const string& path) {
        std::ofstream(path + "/unexpected") << "keep";
        return Standard::rmdir(path);
    }
};
int main() {
    char tmp[] = "/tmp/fs-test-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    const string root = "sdmc:/switch/fs-selftest-0123456789abcdef";
    assert(fs::create_directories(root));
    Log log{fopen("report.log", "wx")};
    assert(log.stream);
    Trace t{log, "host", {}, {}};
    Standard io{t};
    RawPath raw;
    assert(!raw.pack(root + "/../escape") && !raw.pack(root + "/" + string(769, 'a')));
    assert(result_text(0xf1eee602).find("module=2 desc=6003 ") != string::npos);
    assert(result_text(0x1002).find("module=2 desc=8 ") != string::npos);
    auto tests = cases();
    assert(tests.size() == 44);
    for (size_t i = 0; i < tests.size(); ++i) {
        auto test = tests[i];
        const auto box = box_name(root, false, i);
        assert(box.size() == box_name(root, true, i).size() && plan(test, box));
        string p = box;
        for (auto& d : test.dirs) p += "/" + d;
        p += "/" + test.src;
        assert(!test.length || test.length == p.size());
        if (i == 10 || i == 11) assert(test.src.size() == 204 && p.size() == (i == 10 ? 250 : 265));
        assert(raw.pack(p) && raw.data == p.substr(5));
        assert(run_case(io, box, test) && fs::is_empty(root));
    }
    Unexpected extra{{t}};
    assert(!run_case(extra, root + "/extra", tests[7]) && t.first == "list:mismatch");
    assert(fs::exists(root + "/extra/a") && fs::exists(root + "/extra/a.unexpected"));
    t.first.clear();
    Nonempty busy{{t}};
    assert(!run_case(busy, root + "/busy", tests[7]) && t.first == "rmdir:" + std::to_string(ENOTEMPTY));
    assert(!run_case(io, root + "/busy", tests[7]) && fs::exists(root + "/busy/unexpected"));
    assert(run_case(io, root + "/after", tests[7]));
    log.sync();
    assert(log.healthy && !fclose(log.stream));
    std::ifstream file("report.log");
    string report(std::istreambuf_iterator<char>(file), {});
    assert(report.contains("name_hex=" + hex("かな.txt")) && report.contains("name_hex=" + hex("中文目录")));
    puts("PASS 44 POSIX cases, path packing, result codes, UTF-8 logs, unexpected entry, ENOTEMPTY, collision, continuation");
}
