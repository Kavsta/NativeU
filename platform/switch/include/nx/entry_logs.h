#pragma once
// best7x nxentrylog (hw37, 12-23): every hbmenu entry of one NRO writes the same sdmc:/nxport files, so the next entry's
// run truncated the previous entry's stderr / yoshi_log (the rerecord test's logs were lost when the profile entry ran).
// At start the previous run's files move to sdmc:/nxport/runs/<previous entry>/ (entry.txt names it; NWIIU_NX_ENTRY,
// "main" when unset), then this run's entry is written to entry.txt. The newest run stays in sdmc:/nxport/ (tools
// unchanged); every entry keeps its own last run. yoshi_boot.txt stays (append-only, split by run).
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace nwii::nx::entrylog {

constexpr const char* kFiles[] = {"stdout.txt", "stderr.txt", "yoshi_log.txt", "watchdog.txt", "bench.csv", "prof.tsv"};

// Entry name -> directory name: [A-Za-z0-9_-] kept, anything else '_', max 32 chars, "" -> "main".
inline std::string dir_name(const char* entry) {
    std::string out;
    if (entry != nullptr)
        for (const char* p = entry; *p && out.size() < 32; ++p) {
            const char c = *p;
            if (c == '\n' || c == '\r') break;
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            out.push_back(ok ? c : '_');
        }
    if (out.empty()) out = "main";
    return out;
}

// pmcs13: kFiles names the first port's title log ("yoshi_log.txt"); another title's NRO writes <slug>_log.txt
// (nx/title_paths.h), so the move uses the running title's name. Other names pass through.
inline std::string file_for(const char* name, const std::string& slug) {
    const std::string n{name};
    if (n == "yoshi_log.txt" && !slug.empty()) return slug + "_log.txt";
    return n;
}

// pmcsb31: entry.txt per title on one shared sdmc:/nxport. The first port (slug "yoshi" or none) writes the bare entry
// name, byte-identical to before. Another title writes "<slug>-<entry>" (its runs go to runs/<slug>-<entry>/, never
// into Yoshi's runs/<entry>/) and its title log name on line 2.
inline std::string state_text(const char* entry, const std::string& slug) {
    if (slug.empty() || slug == "yoshi") return dir_name(entry);
    return dir_name((slug + "-" + dir_name(entry)).c_str()) + "\n" + slug + "_log.txt";
}

// The previous run, read from entry.txt: its archive directory and the files to move there (kFiles order). The title
// log is the PREVIOUS run's (line 2: [A-Za-z0-9_-]+_log.txt; absent or invalid = the first port's yoshi_log.txt), so a
// run of one title archives the other title's last log with that run.
struct PreviousRun {
    std::string dir;
    std::vector<std::string> files;
};
inline PreviousRun previous_run(const char* text) {
    PreviousRun r;
    const std::string t = text != nullptr ? text : "";
    const size_t nl = t.find('\n');
    r.dir = dir_name(t.substr(0, nl).c_str());
    std::string log = "yoshi_log.txt";
    if (nl != std::string::npos) {
        std::string line = t.substr(nl + 1);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        const std::string suffix = "_log.txt";
        bool ok = line.size() > suffix.size() && line.compare(line.size() - suffix.size(), suffix.size(), suffix) == 0 &&
                  line.size() <= 48;
        for (size_t i = 0; ok && i + suffix.size() < line.size(); ++i) {
            const char c = line[i];
            ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        }
        if (ok) log = line;
    }
    for (const char* f : kFiles) r.files.push_back(std::strcmp(f, "yoshi_log.txt") == 0 ? log : std::string(f));
    return r;
}

}  // namespace nwii::nx::entrylog
