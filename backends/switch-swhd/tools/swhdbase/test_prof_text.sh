#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base, base/cpuprof; licence TBD by USER) Host tests of the profile hand-over: yexp_prof_text.h (C++, ASan+UBSan),
# tools/swhdbase/prof_text.py + evtrace_batches.py (Python), and the C++ -> Python round trip of one file.
# --mutate: every listed mutant of the three sources must fail these tests. (Not listed, equivalent: dropping
# `frame >= base` in frame_text; the unsigned difference of an address below the base is above the window anyway.)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/proftext.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
run() {  # $1 include dir (yexp/yexp_prof_text.h below it), $2 dir with the Python tools
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" "$here/test_prof_text.cpp" -o "$tmp/t" || return 1
  rm -rf "$tmp/rt"; mkdir -p "$tmp/rt"
  "$tmp/t" "$tmp/rt" || return 1
  cp "$here/test_prof_tools.py" "$2/test_prof_tools.py" 2>/dev/null || true
  PROF_ROUNDTRIP_DIR="$tmp/rt" python3 -I "$2/test_prof_tools.py" 2>&1 | tail -3
  return "${PIPESTATUS[0]}"
}
mkdir -p "$tmp/py"; cp "$here/prof_text.py" "$here/evtrace_batches.py" "$tmp/py/"
run "$root/runtime/src" "$tmp/py"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='^' read -r file name old new; do
  [ -z "$file" ] && continue
  total=$((total + 1)); rm -rf "$tmp/m"; mkdir -p "$tmp/m/inc/yexp" "$tmp/m/py"
  cp "$root/runtime/src/yexp/yexp_prof_text.h" "$tmp/m/inc/yexp/"; cp "$here/prof_text.py" "$here/evtrace_batches.py" "$tmp/m/py/"
  case $file in h) target="$tmp/m/inc/yexp/yexp_prof_text.h";; p) target="$tmp/m/py/prof_text.py";; e) target="$tmp/m/py/evtrace_batches.py";; esac
  python3 -I -c 'import sys; s=open(sys.argv[1]).read(); assert s.count(sys.argv[2])==1, "STALE"; open(sys.argv[1],"w").write(s.replace(sys.argv[2], sys.argv[3]))' "$target" "$old" "$new" || { echo "STALE $name"; continue; }
  if run "$tmp/m/inc" "$tmp/m/py" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
h^guest tag dropped^if (frame & kGuestTag) return snprintf(out, size, "g%" PRIx64, frame & ~kGuestTag);^if (frame & kGuestTag) return snprintf(out, size, "g%" PRIx64, frame);
h^base not subtracted^return snprintf(out, size, "%" PRIx64, frame - base);^return snprintf(out, size, "%" PRIx64, frame);
h^window edge^if (frame >= base && frame - base < kInside)^if (frame >= base && frame - base <= kInside)
h^frame cap off by one^if (head[1] > kMaxFrames) return false;^if (head[1] >= kMaxFrames) return false;
h^frame cap gone^if (head[1] > kMaxFrames) return false;^if (head[1] > kMaxFrames * 2) return false;
h^cut record kept^if (fread(frames, 8, head[1], in) != head[1]) break;^fread(frames, 8, head[1], in);
h^records not counted^if (records) ++*records;^if (records) *records = 1;
h^header any^if (sscanf(line, "WWHDSAMP1 %d", &n) != 1 || n < 0 || n > 4096) return false;^if (sscanf(line, "WWHDSAMP%*d %d", &n) != 1 || n < 0 || n > 4096) return false;
h^negative threads^n < 0 || n > 4096) return false;^n > 4096) return false;
h^base line unchecked^if (sscanf(line, "base %llx", &b) != 1) return false;^sscanf(line, "base %llx", &b);
h^thread as signed^if (fprintf(out, "%u", unsigned(thread)) < 0) return false;^if (fprintf(out, "%d", int(thread)) < 0) return false;
h^chunk cap off by one^if (count > kMaxFrames || size - at - 8 < size_t(count) * 8) return false;^if (count >= kMaxFrames || size - at - 8 < size_t(count) * 8) return false;
h^chunk cut record kept^if (count > kMaxFrames || size - at - 8 < size_t(count) * 8) return false;^if (count > kMaxFrames) return false;
h^chunk cut head^if (size - at < 8) return false;^if (size - at < 4) return false;
h^chunk records reset^if (records) *records += 1;^if (records) *records = 1;
h^chunk step^at += 8 + size_t(count) * 8;^at += 8 + size_t(count) * 4;
h^header base not out^*base = b;^*base = 0;
p^guest tag not set^frames.append(GUEST_TAG | v)^frames.append(v)
p^base not added^frames.append(base + int(f, 16))^frames.append(int(f, 16))
p^absolute plus base^frames.append(int(f[1:], 16))^frames.append(base + int(f[1:], 16))
p^whole-value letter a^                elif f[0] == "x":^                elif f[0] == "a":
h^whole-value letter a^return snprintf(out, size, "x%" PRIx64, frame);^return snprintf(out, size, "a%" PRIx64, frame);
p^frame cap^if len(frames) > MAX_FRAMES or^if len(frames) > MAX_FRAMES + 1 or
p^thread range^not 0 <= thread < 1 << 32 or^not 0 <= thread < 1 << 33 or
p^record packing^struct.pack("<II%dQ" % len(frames), thread, len(frames), *frames)^struct.pack("<IQ%dQ" % len(frames), thread, len(frames), *frames)
p^wait counted busy^busy = n - waits^busy = n
p^wait leaves listed^c = collections.Counter(x for x in leaves if x not in WAIT_LEAVES)^c = collections.Counter(leaves)
p^frame ms^frame_ms = wall_ms / swaps if wall_ms and swaps else None^frame_ms = wall_ms if wall_ms and swaps else None
p^nm data symbols^if len(p) >= 3 and p[-2] in ("t", "T", "w", "W"):^if len(p) >= 3:
p^symbol lookup side^i = bisect.bisect_right(addrs, frame - base) - 1^i = bisect.bisect_left(addrs, frame - base) - 1
p^empty record as leaf^if thread < len(tags) and frames:^if thread < len(tags):
e^main is any thread^swaps = collections.Counter(e[2] for e in events if e[1] == "F")^swaps = collections.Counter(e[2] for e in events)
e^last frame counted^ev = [e for e in events if t0 <= e[0] < t1]^ev = [e for e in events if t0 <= e[0] <= t1 + 10**9]
e^rdv other threads^        if th != main:^        if th == 0:
e^poll from continue^                poll_ns += last_i - last_r^                poll_ns += ns - last_r
e^misses dropped^            poll_miss += lr^            poll_miss += 1
e^wake from first continue^                    d["wake_ns"] += ns - cs[ci - 1]^                    d["wake_ns"] += ns - cs[0]
e^work to suspend^                    end = arrived if arrived is not None else ns^                    end = ns
e^cpu no wrap^                        d["cpu_us"] += (lr - last_cpu) & 0xFFFFFFFF^                        d["cpu_us"] += lr - last_cpu
e^core waits^                d["core_ns"] += ns - q_open^                d["core_ns"] += ns
e^tail from arrive^                        d["tail_ns"] += ns - left^                        d["tail_ns"] += ns - arrived
e^overlap of longer^        shorter = min(sum(e - s for s, e in a), sum(e - s for s, e in b))^        shorter = max(sum(e - s for s, e in a), sum(e - s for s, e in b)) * 2
e^intersect advance^        if a[i][1] < b[j][1]:^        if a[i][1] > b[j][1]:
e^own rdv^                d["own_rdv_ns"] += ns - arrived^                d["own_rdv_ns"] += ns - woke
p^outside as last symbol^    if frame < base or frame - base >= INSIDE:^    if frame < base:
M
echo "mutants: $killed of $total killed"
[ "$killed" = "$total" ]
