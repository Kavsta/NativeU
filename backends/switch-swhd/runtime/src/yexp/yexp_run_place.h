// SPDX-License-Identifier: MPL-2.0
// (swhd-base shared2, main decision 12-29) Where a boot writes its log. Pure logic (no libnx): the host test
// tools/swhdbase/test_run_place.cpp checks both builds.
// - Developer build (YEXP_DEV_TOOLS=ON): a run folder sdmc:/nxport/runs/yexp-<unix time>/ per boot (the remote-test
//   agent fetches files from there), log yexp.log; when that folder cannot be made, <home>/logs/yexp-<time>.log.
// - Player build (OFF): no run folders, ever. One rolling log file, <home>/logs/yexp.log, replaced on every boot.
#pragma once
#include <string>

namespace yexp {
struct RunPlace {
    std::string dir;       // run_dir()
    std::string log;       // the log's file name in dir
    bool runFolder;        // dir is a per-boot folder under sdmc:/nxport/runs (make sdmc:/nxport/runs first)
};
inline constexpr const char kRunsRoot[] = "sdmc:/nxport/runs";
// the first choice; made_run_folder = false after a failed mkdir of a runFolder place: the fallback
inline RunPlace run_place(bool dev_tools, const std::string& home, const std::string& stamp, bool made_run_folder = true) {
    if (!dev_tools) return {home + "/logs", "yexp.log", false};
    if (!made_run_folder) return {home + "/logs", "yexp-" + stamp + ".log", false};
    return {std::string(kRunsRoot) + "/yexp-" + stamp, "yexp.log", true};
}
}  // namespace yexp
