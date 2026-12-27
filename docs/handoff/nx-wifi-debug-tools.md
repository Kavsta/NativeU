# Handoff: `pr/nx-wifi-debug-tools` (host client for the Switch LAN debug server)

## What and why
`tools/nxdbg/`: stdlib-only Python tools that talk to the Switch runtime's LAN debug server, so a developer (or an
agent) can inspect and A/B a running console over Wi-Fi without rebuilding or swapping cards:
- `nxdbg.py`: CLI. Log tail + stats, read-only memory peek/watch, live words (list/get/set; applied at a frame
  boundary), screenshot, draw list dump, shader override/inject, shader bisect (y/n oracle, region saturation or a
  reference image), picture A/B compare with a noise floor.
- `nxlivelib.py`: protocol client + PNG/PPM codecs + diff statistics (shared by the CLI and the tests).
- `nxab.py`: in-boot ABBA timing A/B against the `NWIIU_NX_ABSRV` server (per-window timings, mean +- 95 % CI).
- `test_*.py`: 31 unit tests against a fake console server on synthetic data (ctest `nxdbg_tools_test`).

Server side (in `pr/nu-core`): `platform/switch/src/nx_absrv.cpp`, `platform/switch/include/nx/netdbg.h`,
`platform/switch/include/nx/ab_proto.h`. Enabled with `NWIIU_NX_NETDBG=1` and/or `NWIIU_NX_ABSRV=1` in the title's
env file on the SD card. It accepts LAN peers only and refuses to start unless the console's vendor-host DNS
block is active. Memory access is read-only.

## Build and test
No build step. Tests: `python3 -I -m unittest discover -s tools/nxdbg -p 'test_*.py'` or
`ctest --test-dir build -R nxdbg_tools_test`.

## Use
```sh
python3 -I tools/nxdbg/nxdbg.py <console-lan-ip> log
python3 -I tools/nxdbg/nxdbg.py <console-lan-ip> list
python3 -I tools/nxdbg/nxdbg.py <console-lan-ip> set NWIIU_SOME_WORD 1
python3 -I tools/nxdbg/nxdbg.py <console-lan-ip> shot
python3 -I tools/nxdbg/nxab.py <console-lan-ip> --a NWIIU_SOME_WORD=0 --b NWIIU_SOME_WORD=1 --reps 4
```
Outputs go to `./nxdbg-out` unless `--out` is given. `python3 tools/nxdbg/nxdbg.py --help` lists every command.

## Validate
- Unit tests pass.
- On hardware: `log` streams lines, `shot` writes a PNG, a `set` change shows in the log at the next frame.

## Known issues / next steps
1. Shader override needs the console-side shader set to match the prepared keys; mismatches are reported, not fixed.
2. Add a reconnect/backoff mode for long watches over flaky Wi-Fi.

## Gotchas
Never commit screenshots, draw dumps or shader overrides produced with these tools (game-derived).
Never put console IPs or hostnames in the repo. Rules: [README.md](README.md).
