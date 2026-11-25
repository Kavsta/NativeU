# Color Splash to general framework handoff

## When to start

Wait until the current Color Splash work has made a meaningful, checked-in step beyond the title screen. The useful handoff point is a reproducible post-title scene or first controllable gameplay, together with the fixes that made it possible. Do not interrupt work that is still in progress or copy an uncommitted working tree.

When the collaborator says the batch is ready, review the exact commits and diffs in the Color Splash repository. Record the source commit for every change moved here so the framework has clear provenance.

## Sort every change before moving it

Classify each change into one of these groups:

1. **Shared Wii U framework:** title-independent runtime, graphics translation, PPC recompilation, HLE services, file handling, diagnostics, or build support that can serve multiple games.
2. **macOS backend:** Apple-specific renderer, video, audio, input, packaging, or system integration. Keep platform choices behind a clear backend boundary where practical.
3. **Game-specific:** title IDs, guest addresses, shader assumptions, assets, timing quirks, configuration values, or patches that only apply to Paper Mario: Color Splash. Keep these in its profile or companion game project.

Do not move a change just because it lives in a common-looking source file. Follow the behavior and dependencies. Avoid copying a whole game branch into the framework repository.

## Evidence required

For each proposed shared change, note:

- What behavior it changes and why it should work for other titles.
- The source commit and relevant files.
- The build or focused test that passed.
- Runtime evidence from logs or a reproducible run, where applicable.
- Any remaining limitations and whether the behavior is verified, partial, or still reported only.

Keep title-specific work out of generic code unless the framework has a profile-driven interface for it. Add or update a focused test when a shared rule can be tested without game files. Do not claim support based on a successful compile or one title's boot alone.

## Cross-title check

Before treating a graphics, HLE, video, audio, or input change as general, check it against both available reference titles where feasible:

- **The Wind Waker HD EU v0:** established comparison baseline in the existing project notes.
- **Paper Mario: Color Splash:** current development title; the last recorded local state rendered coherent title-screen art but was blocked after the title transition by an unbound pixel uniform block in the GX2/PM4 path. Recheck this status against the newly committed run before acting on it.

Record at least build identity, tested Mac model and macOS version, stage reached, and relevant logs. A result for one title is evidence for that title; it is not proof of universal compatibility.

A useful run checklist is: executable analysis, native launch, title screen, first controllable gameplay, main rendering, video playback, audio, controller input, save/reload, and clean exit. Mark each item verified, partial, blocked, or not verified for each title.

## User-owned game data

The eventual tool should accept the user's own Wii U dump, including code, content, and meta, plus the user's own keys.txt. Prefer a default search under ~/WiiURecomp, with separate fields for the game-folder path and key-file path so a user can paste copied pathnames. Do not add dumps or keys to this repository, generated source, logs, or commits.

## Review and integration

Prepare framework changes as a focused branch or pull request with a short explanation of what is reusable and what remains title-specific. Keep original commit attribution and history where practical; do not rewrite anyone's author identity. Ask the repository maintainer to review before merging. Leave licensing decisions for a separate discussion.
