#include "probe.hpp"

#ifndef FS_LIBNX_LABEL
#define FS_LIBNX_LABEL "unknown"
#endif

using namespace selftest;

namespace {
struct Row {
    string label;
    std::array<string, 2> status{"-", "-"};
};

void display(const std::vector<Row>& rows, size_t page, const string& message, const string& path) {
    consoleClear();
    std::printf("Switch FS Selftest 1.0.0  libnx " FS_LIBNX_LABEL "    %s\n\n", message.c_str());
    std::printf("%-16s%-28s%s\n", "Case", "Standard (errno)", "Native (Result)");
    for (size_t i = page * 12; i < std::min(rows.size(), page * 12 + 12); ++i) {
        const Row& r = rows[i];
        std::printf("%-16s%-28s%s\n", r.label.c_str(), r.status[0].c_str(), r.status[1].c_str());
    }
    std::printf("\n%s\n\nFailures left in place. No recursive cleanup.\n", path.c_str());
    std::printf("L/R: pages    +: exit after current test\n");
    consoleUpdate(nullptr);
}

FILE* start(string& path, string& root, string& status) {
    for (int i = 0; i < 8; ++i) {
        char id[24];
        std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(randomGet64()));
        root = string("sdmc:/switch/fs-selftest-") + id;
        path = root;
        if (::mkdir(root.c_str(), 0700)) {
            const int e = errno;
            if (e == EEXIST) continue;
            status = "mkdir failed, errno=" + std::to_string(e);
            return nullptr;
        }
        path += "/report.log";
        int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        FILE* stream = fd < 0 ? nullptr : fdopen(fd, "w");
        if (!stream) {
            const int e = errno;
            if (fd >= 0) ::close(fd);
            status = "Log open failed, errno=" + std::to_string(e);
        }
        return stream;
    }
    status = "No unused directory ID";
    return nullptr;
}
} // namespace

int main() {
    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);
    string path, root, message;
    std::vector<Row> rows;
    bool quit = false;
    if (FILE* stream = start(path, root, message)) {
        static char buffer[32768];
        setvbuf(stream, buffer, _IOFBF, sizeof buffer);
        Log log{stream};
        log.line("Switch FS Selftest 1.0.0 hos=" + code_hex(hosversionGet()) +
                 " libnx=" FS_LIBNX_LABEL " atmosphere=" + (hosversionIsAtmosphere() ? "1" : "0") + describe("root", root));
        log.line("api=standard op=mkdir result=NA errno=0" + describe("src", root));
        log.line("api=standard op=create-log result=NA errno=0" + describe("src", path));
        FsFileSystem fs{};
        const Result rc = fsOpenSdCardFileSystem(&fs);
        log.line("api=native op=open-sd " + result_text(rc));
        log.sync();
        const auto tests = cases();
        std::array<string, 2> first_limit{};
        size_t passed = 0, total = 0;
        for (size_t i = 0; i < tests.size() && log.healthy && !quit; ++i) {
            rows.push_back(Row{tests[i].label});
            for (size_t side = 0; side < 2 && log.healthy; ++side) {
                padUpdate(&pad);
                if (!appletMainLoop() || (padGetButtonsDown(&pad) & HidNpadButton_Plus)) { quit = true; break; }
                display(rows, i / 12, "Running " + std::to_string(i+1) + "/" + std::to_string(tests.size()), path);
                Test test = tests[i];
                const string box = box_name(root, side, i);
                Trace t{log, "case=" + test.label + (side ? " api=native" : " api=standard"), {}, {}};
                bool ok = false;
                if (!plan(test, box)) t.check("plan", box, false);
                else if (side && rc) t.native("open-sd", box, rc);
                else if (side) {
                    Native native{t, &fs};
                    ok = run_case(native, box, test);
                } else {
                    Standard standard{t};
                    ok = run_case(standard, box, test);
                }
                ++total;
                if (ok) ++passed;
                rows.back().status[side] = ok ? "PASS" : t.first;
                if (!ok && test.length && first_limit[side].empty() && (!side || !rc))
                    first_limit[side] = test.label + "/" + t.first;
                log.line(t.prefix + (ok ? " outcome=PASS" : " outcome=FAIL first=" + t.first +
                    describe("failed_path", t.failure_path) + describe("retained_or_attempted", box)));
                log.sync();
            }
        }
        if (!rc) {
            fsFsClose(&fs);
            log.line("api=native op=close-sd status=void result=NA errno=NA");
        }
        message = std::to_string(passed) + "/" + std::to_string(total) + " passed";
        log.line(string("summary completed=") + (quit ? "0" : "1") + " passed=" + std::to_string(passed) +
            " total=" + std::to_string(total) + " first_length_failure_standard=" +
            (first_limit[0].empty() ? "NA" : first_limit[0]) + " first_length_failure_native=" +
            (first_limit[1].empty() ? "NA" : first_limit[1]));
        log.sync();
        if (std::fclose(stream) || !log.healthy) message = "LOG ERROR - report incomplete";
    }
    size_t page = 0;
    const size_t pages = std::max<size_t>(1, (rows.size() + 11) / 12);
    while (!quit && appletMainLoop()) {
        padUpdate(&pad);
        const auto keys = padGetButtonsDown(&pad);
        if (keys & HidNpadButton_Plus) break;
        if (keys & HidNpadButton_L) page = (page + pages - 1) % pages;
        if (keys & HidNpadButton_R) page = (page + 1) % pages;
        display(rows, page, message + "    Page " + std::to_string(page+1) + "/" + std::to_string(pages), path);
        svcSleepThread(16000000);
    }
    consoleExit(nullptr);
    return 0;
}
