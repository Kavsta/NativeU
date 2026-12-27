# Handoff: `pr/nx-wifi-debug-tools` (host client for the Switch LAN debug server)

## What and why
`tools/nxdbg/`: stdlib-only Python tools that talk to the Switch runtime's LAN debug server, so a developer (or an
agent) can inspect and A/B a running console over Wi-Fi without rebuilding or swapping cards:
- `nxdbg.py`: CLI. Log tail + stats, read-only memory peek/watch, live words (list/get/set; applied at a frame
  boundary), screenshot, draw list dump, shader override/inject, shader bisect (y/n oracle, region saturation or a
  reference image), picture A/B compare with a noise floor.
- `nxlivelib.py`: protocol client + PNG/PPM codecs + diff statistics (shared by the CLI and the tests).
- `nxab.py`: in-boot ABBA timing A/B against the `NWIIU_NX_ABSRV` server (per-window timings, mean +- 95 % CI).
- `test_*.py`: 37 unit tests against a fake console server on synthetic data (ctest `nxdbg_tools_test`).

Server side (in `pr/nu-core`): `platform/switch/src/nx_absrv.cpp`, `platform/switch/include/nx/netdbg.h`,
`platform/switch/include/nx/ab_proto.h`. Enabled with `NWIIU_NX_NETDBG=1` and/or `NWIIU_NX_ABSRV=1` in the title's
env file on the SD card. Set `NWIIU_NX_DEBUG_PEER` to the developer computer’s exact LAN IPv4 address. A missing or mismatched value denies the connection. The existing DNS preflight still applies. Keep this service on a trusted private network and disable it after the session. The peer check does not authenticate or encrypt the connection. Memory inspection is read-only. Live settings and shader overrides can change the running session.

## Build and test
No build step. Tests: `python3 -I -m unittest discover -s tools/nxdbg -p 'test_*.py'` or
`ctest --test-dir build -R nxdbg_tools_test`.

## Use

Set the shell variable `SWITCH_HOST` to the console’s LAN address. The `NWIIU_NX_DEBUG_PEER` value on the console points back to your computer.

```sh
python3 -I tools/nxdbg/nxdbg.py "$SWITCH_HOST" log
python3 -I tools/nxdbg/nxdbg.py "$SWITCH_HOST" list
python3 -I tools/nxdbg/nxdbg.py "$SWITCH_HOST" set NWIIU_SOME_WORD 1
python3 -I tools/nxdbg/nxdbg.py "$SWITCH_HOST" shot
python3 -I tools/nxdbg/nxab.py "$SWITCH_HOST" --a NWIIU_SOME_WORD=0 --b NWIIU_SOME_WORD=1 --reps 4
```
Outputs go to `./nxdbg-out` unless `--out` is given. `python3 tools/nxdbg/nxdbg.py --help` lists every command.

## WiFi-EU-02 checks

Use `nxab.py --balanced` to alternate ABBA and BAAB blocks. Compare identical screens with the same clocks, inputs and boot settings. Inspect the TSV for dropped or empty intervals before comparing arms. Elapsed throughput includes measured time when no frame arrived. A completely stalled visit cannot supply a finite per-frame mean. Restore any modified words explicitly after a general `nxab.py` run.

The dedicated `physical02.py` client defaults to identity checks only. It expects the diagnostic build tag `NWIIU_BENCH=wifi02`, the original preflight, the default port and window, `NWIIU_NX_AUDIO_TRIAL=budget`, `NWIIU_AUDIO_DEVICE_CLOCK=1` and `NWIIU_AUDIO_DEVICE_ADAPT=1` with `NWIIU_AUDIO_DIRECT` unset. Supply the host and a new local log path.

```sh
python3 -I tools/nxdbg/physical02.py "$SWITCH_HOST" wifi02-identity.log
```

Only an explicit `--order ABBA`, `BAAB`, `ACCA` or `CAAC` requests live changes. The logo trial requires seven draws per presented frame. It rejects changes of workload, checks owner acknowledgement and readback, and attempts to restore `budget` on exit. If the connection drops, verify the policy after reconnecting or relaunch the diagnostic build. The title animation and Press A screen have different draw counts. Exclude them from logo comparisons.

## Validate
- Unit tests pass.
- On hardware: `log` streams lines, `shot` writes a PNG, a `set` change shows in the log at the next frame.

## Known issues / next steps
1. Shader override needs the console-side shader set to match the prepared keys; mismatches are reported, not fixed.
2. Add a reconnect/backoff mode for long watches over flaky Wi-Fi.

## Gotchas
Never commit screenshots, draw dumps or shader overrides produced with these tools (game-derived).
Never put console IPs or hostnames in the repo. Rules: [README.md](README.md).
