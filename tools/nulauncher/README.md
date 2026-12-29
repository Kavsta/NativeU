# nu

One build front end for the recompilers in this repository. It runs the existing builders
(`tools/native_build.py`) as child processes and links nothing from them. Python 3.11+, standard library only.

    tools/nulauncher/nu titles
    tools/nulauncher/nu plan  yoshi --target mac --game <dump> [--update <folder>]
    tools/nulauncher/nu build yoshi --target mac --game <dump> [--update <folder>] [--events]
    tools/nulauncher/nu run   yoshi --target mac    # prints the launch command; does not launch yet
    tools/nulauncher/nu status yoshi
    tools/nulauncher/nu clean  yoshi --dry-run

`nu inspect --game <dump>` says what a dump is. `plan` (or `build --dry-run`) prints every command.
macOS only. Only the `mac` target exists so far; a manifest may list another target as `disabled` with its reason,
and then nu does not offer it.

## Where things go

Everything built is game-derived and stays under `$NU_HOME` (default
`~/Library/Application Support/nulauncher`), never in a git work tree. `--out` must be under it too.

    titles/<name>/mac/plan.json, result.json, steps/<step>.json, steps/<step>.log, steps/package/<name>.app
    work/src/<tree id>/    a copy of this repository's HEAD; the builder's build/ directory is inside it
    settings.json          the dump last used for each title
    build.lock

Uncommitted changes are not built (the result says so). `NWIIU_*`, `WII_RECOMP_*` and `YEXP_*` variables of
your shell do not reach the builder.

## Refusals

Key files and `keys` folders are never opened. nu has no option that takes a key. A dump that needs
decrypting is not a supported form.

## Exit codes

| code | meaning |
|---|---|
| 0 | done |
| 1 | a system error outside any step |
| 2 | usage |
| 3 | prerequisite missing |
| 4 | game not found or not a supported form |
| 5 | not the known version (`--allow-unknown` builds it, marked in the result) |
| 6 | refused for safety: key file, output place, lock held |
| 7 | disk below the floor (`--floor-gb`, default 10) |
| 8 | `run`: nothing built to launch, or it changed since the build |
| 9 | `run`: the player ended with an error (reserved) |
| 10+ | a step failed: inspect 10, source 11, recompile 12, runtime 13, packs 14, package 15, verify 16, sd-plan 17 |
| 130 | stopped by a signal |

`package` covers recompile, runtime, packs and package: `native_build.py` does them in one command.

## Events

`build --events` and `run --events` write one JSON object per line. The schema is `nulauncher/events.py`; fields are
only added. `run.start` and `run.exit` are reserved for the player.

## Tests

    python3 -m pytest tools/nulauncher/tests

Synthetic data only.

## Licence

The files in this folder are under the Mozilla Public License 2.0 (`LICENSE`). That covers nu only, not the
builders it runs.
