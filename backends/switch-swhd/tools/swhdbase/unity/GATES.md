# Unity: what the shared line must pass

The strands are listed in `strands.tsv`. Three layers; the first two are host only.

## 0. It builds\n\nLayer 1 builds the host tests and the host shader tool only. The Switch NRO of each title still has to be built (b1,\n`tools/swhdbase/build_b1.sh` / `build_full_b1.sh`) before layer 3.\n\n## 1. Code, words and tests (run by the tools)

    tools/swhdbase/unity/run_unity.sh base/shared1 --out <dir>          # or a worktree folder
    tools/swhdbase/unity/run_unity.sh nu/switch-shared --target-repo <NativeU> \
        --prefix backends/switch-swhd/ --out <dir>                      # a port in another repository

- `UNITY.txt`: per strand "contained", then every gap (commit, word, default, reading line, function, file, test,
  lost assertion lines). `TESTS.txt`: every strand test, run in the target's own tree. `--mutants` adds the strands' mutation
  scripts (slow).
- `--prefix` lays the prefix folders over scbl-nx 08baf3c (NativeU stores only changed files) and compares patch-ids with
  paths cut at the prefix. There the commit column is a report (`no-twin`): a port may squash; `--strict-commits` makes it
  fail. `backends/switch-pmcs` stores a `runtime.patch`, which a prefix cannot apply: assemble with its `prepare.py` and
  give the assembled folder as TARGET instead.
- A SKIP fails the run unless `--allow-skip PATH` (only check_movie may skip by itself).
- After a strand branch moves: `python3 tools/swhdbase/unity/unity_manifest.py`, commit the new tsv. The check fails as
  "stale" until then. A new strand needs a line in `strands.tsv`.
- Dropping something on purpose: one line in `unity_waivers.tsv` (`kind:name`, reason, who). Nothing else turns a gap off.
- A strand built on the shared line is kind `ontop` (base = where it starts there); the generator refuses it otherwise,\n  because it would "supersede" the strands merged under it and excuse whatever the shared line lost.\n- The union rule: an item is required when a strand tip has it beyond its base, unless another strand removed or changed
  it after the point the two share.

Limits: a reading line is compared as text (with the next line when the statement goes on), so a harmless rewrite of
such a line also reports and needs a waiver; a fallback value more than one line below the `getenv` is not seen; most
words (see the generator's summary) are named by no strand test. Presence is not behaviour: layer 3 is still needed.

## 2. The words a build boots with

The build already prints them: `[env] K=V` (env file), `[env] argument K=V`, `[env] default K=V`. No runtime change.

    python3 tools/swhdbase/unity/words_diff.py <yexp.log> tools/swhdbase/unity/golden/yoshi.words
    python3 tools/swhdbase/unity/words_diff.py <yexp.log> tools/swhdbase/unity/golden/pmcs.words

Goldens: the p8 play env + p8 defaults; the pmcs-movie env + pmcsmovie defaults. Run it on a log booted with that env.
A missing or changed word fails; new words are listed (read them: a new default-on changes behaviour). Regenerate with
`words_diff.py --gen`. Words read in code with a fallback and set nowhere are not in any dump; layer 1 covers those.

## 3. Behaviour gates (NOT run by these tools)

Paths below are from the workspace root. Rig = correctness only, never speed. One game window per machine; take the lane
locks the scripts take. Never screencapture: pictures come from the runner's frame dumps.

### G1 Yoshi 1-1 bot route, Ryujinx rig
Run the p8 NRO and the candidate NRO with the same env, route and pack mode. Scripts:
`work/research/swhd-yoshi-exp/yexp_ry8_route.sh` (box8, via `tools-host/ssh8.sh`; copy the script and inputs there first).

    bash yexp_ry8_route.sh --tag unity-p8   --nro <p8.nro>   --env env-p8-play.txt --route route-w1_1-bench-p8.txt --pack <p8 pack>   --cap 300 YEXP_EXIT_AFTER_FILE=stage/map008 YEXP_EXIT_AFTER_S=150 YEXP_SHOT_AT_S=60,120
    bash yexp_ry8_route.sh --tag unity-cand --nro <cand.nro> --env env-p8-play.txt --route route-w1_1-bench-p8.txt --pack <cand pack> --cap 300 YEXP_EXIT_AFTER_FILE=stage/map008 YEXP_EXIT_AFTER_S=150 YEXP_SHOT_AT_S=60,120

(env: `work/wiiu/yoshi/nxhw/remote/arms/yexp/env-p8-play.txt`; route: same folder.)

Pass:
- 0 live compiles: `python3 tools/swhdbase/check_live.py <run>/yexp.log` exits 0.
- `so_cpu_vdiff 0`: a further candidate run with `YEXP_SO_AOT=2 YEXP_SO_WHOLE=2` (verify mode; the counter is only
  meaningful there).
- picture: `shasum -a 256` of the dumped frames of both runs. Equal = pass. Different = look at both: the animation
  phase differs between runs, so a mismatch alone is not a failure, a missing or wrong object is.
- fresh exit: the log ends with the program leaving by itself ("Returning to the loader" or "ending the process"), no
  `[yexp] watchdog` line; the script reports "program ended itself".
- `words_diff.py` passes on the candidate's log.

### G2 Color Splash: film -> dock, Ryujinx rig
`work/research/pmcs-swhd/pmcs_ry.sh` on b1 (only via `tools-host/sshb1.sh`); route = the movie route used for mv1/mv2
(nxslow log, "pmcsmovie" entry); env = `work/wiiu/yoshi/nxhw/remote/arms/pmcs-movie/env.txt`.

    bash pmcs_ry.sh --tag unity-pmcs --nro <cand.nro> --cap 150 --dump 600,1200,2400,3600 <WORD=V of the env>

Pass: 2500/2500 pictures, 0 errors; "PMCS_MOVIE_DRAINED" followed by about 550-670 draws; the dock and dialogue in
the TV-target dump (with PMCS_TV=1); film max gap not above mv2's 42.6 ms by more than rig noise, audio drop 0;
0 live compiles; `words_diff.py ... golden/pmcs.words` passes.

### G3 HW A/B, candidate >= p8 fps (needs the USER's console; only after G1)
Same queue form as q-p8 (`work/research/swhd-yoshi-exp/q-p8/run.sh`): arms p8 / candidate / p8, default words, route
`route-w1_1-bench-p8.txt`, max 3 runs. Each env file names its NRO in a `# nro=` line.

    cd work/wiiu/yoshi/nxhw && python3 tools/yexprun.py --host <console> --nro <nro> --env <arm env> \
        --route remote/arms/yexp/route-w1_1-bench-p8.txt --arm <name> --out hwlogs/unity --dry-run

(drop `--dry-run` to run). Pass: candidate bench mean frame time not above p8's by more than the spread of the two p8
arms, late 1-1 likewise, check_live PASS, no new frames over 34 ms. Color Splash has no fps reference here: USER play.
