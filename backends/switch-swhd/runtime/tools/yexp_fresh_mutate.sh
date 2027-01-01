#!/bin/bash
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# Mutation check of runtime/tools/yexp_fresh_test.cpp: each mutation changes one rule of yexp/yexp_fresh.h in a copy;
# the test must fail on every one. From the repo root: bash runtime/tools/yexp_fresh_mutate.sh
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/runtime/src/yexp" "$T/runtime/tools"
cp "$ROOT/runtime/tools/yexp_fresh_test.cpp" "$T/runtime/tools/"
H=$T/runtime/src/yexp/yexp_fresh.h
run() { c++ -std=c++20 -w "$T/runtime/tools/yexp_fresh_test.cpp" -o "$T/t" 2>/dev/null && "$T/t" >/dev/null; }
cp "$ROOT/runtime/src/yexp/yexp_fresh.h" "$H"; run || { echo "the test fails on the unmutated header"; exit 2; }
killed=0; survived=0
while IFS='|' read -r name from to; do
  [ -z "$name" ] && continue
  cp "$ROOT/runtime/src/yexp/yexp_fresh.h" "$H"
  python3 - "$H" "$from" "$to" <<'PY' || { echo "SKIP $name (pattern not found)"; continue; }
import sys
p, a, b = sys.argv[1:]
a, b = a.replace('\\n', '\n'), b.replace('\\n', '\n')
s = open(p).read()
if a not in s: sys.exit(1)
open(p, 'w').write(s.replace(a, b, 1))
PY
  if run; then echo "SURVIVED $name"; survived=$((survived+1)); else echo "killed   $name"; killed=$((killed+1)); fi
done <<'LIST'
restart without the kit|    if (!in.kit) return {Exit::next_load|    if (false) return {Exit::next_load
restart without the word|    if (!in.word) return {Exit::next_load|    if (false) return {Exit::next_load
restart on any applet|    if (in.applet_type != kAppletApplication) return|    if (false) return
no agent still loads|    if (!in.remote) return {Exit::none|    if (!in.remote) return {Exit::next_load
no next-load support still loads|    if (!in.has_next_load) return {Exit::none|    if (!in.has_next_load) return {Exit::next_load
word any non-empty|return v != nullptr && v[0] == '1' && v[1] == '\0';|return v != nullptr && v[0] != '\0';
NativeU word ignored|word_on(nativeu);|false;
kit arg in argv[0]|inline bool has_arg(const std::vector<std::string>& args, std::string_view tok) {\n    for (size_t i = 1;|inline bool has_arg(const std::vector<std::string>& args, std::string_view tok) {\n    for (size_t i = 0;
kit arg as prefix|        if (args[i] == tok) return true;|        if (args[i].rfind(tok, 0) == 0) return true;
arg prefix matches|a.size() > name.size() && a.compare(0, name.size(), name) == 0 && a[name.size()] == '='|a.size() > name.size() && a.compare(0, name.size(), name) == 0
loader check off|    return std::string_view(info, size_t(size)).find(kLoaderTag) != std::string_view::npos;|    return true;
loader size ignored|std::string_view(info, size_t(size))|std::string_view(info)
chord is an error|reason == "exit chord")|reason == "exit chord!")
watchdog is an error|    if (reason.rfind("watchdog", 0) == 0) return "timeout";|
field keeps spaces|(c > ' ' && c <= '~') ? c : '_'|(c >= ' ' && c <= '~') ? c : '_'
empty field not dash|    if (v.empty()) return "-";|
run not cut to its folder|" run=" + field(leaf(run))|" run=" + field(run)
build keeps .nro|    if (b.size() > 4 && b.substr(b.size() - 4) == ".nro") b.remove_suffix(4);|
param id uncut|std::string(id.substr(0, 16))|std::string(id)
param keeps control chars|        if (c < ' ' |        if (false && c < ' ' 
after restart swapped|return rc_ok ? kExitNro : home;|return rc_ok ? home : kExitNro;
pack gate any value|inline bool pack_gate_leaves(const char* word, Pack p) { return word_on(word) && p != Pack::ok; }|inline bool pack_gate_leaves(const char* word, Pack p) { return word && *word && p != Pack::ok; }
pack gate on ok|return word_on(word) && p != Pack::ok;|return word_on(word);
pack gate never|return word_on(word) && p != Pack::ok;|return false;
pack gate ignores word|return word_on(word) && p != Pack::ok;|return p != Pack::ok;
pack reason ok text|    default: return "";|    default: return "pack required";
pack mismatch reason|"pack required: pack not this NRO's"|"pack required: pack"
pack word name|"YEXP_PACK_REQUIRED"|"YEXP_PACK_REQUIRE"
port complete not ok|reason == "PMCS_PORT_COMPLETE"|reason == "PMCS_PORT_DONE"
goal FAIL ok|return "aborted:goal-fail";|return "ok";
goal bad ignored|return goal_bad && s == "ok"|return false
goal bad hides timeout|return goal_bad && s == "ok"|return goal_bad
LIST
echo "killed $killed, survived $survived"
[ $survived -eq 0 ]
