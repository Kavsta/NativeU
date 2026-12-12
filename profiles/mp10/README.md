# Mario Party 10 compatibility profile

The dual builder selects this profile for the US executable in
[the title config](../../configs/mario-party-10-us.toml). Use the
[build guide](../../docs/dual-native-build.md#mario-party-10-usa) with the complete
merged game directory. SPIRV-Cross and SDL3 are required for the Mac runner.

## Scope

The source is derived from the local `codex/mario-party-10-bringup` development
checkout at `8c01b08` including its in-progress changes. That checkout and its
objects are unnecessary for a fresh build. The profile contains no game data.

The development runtime changed CPU state, scheduler behavior, block chaining,
RPL loading, controller emulation and Metal rendering together. The compiler
and the runner must agree on the block ABI. With `NWIIU_MP10_COMPAT=ON`,
CMake uses a profile file when present and the common source otherwise.
The builder uses separate output directories for the full and partial paths.
The generic runtime also handles offline Friends initialization and finalization.
It does not implement online Friends services.

Changes to common headers or shared sources should be tested against both builds.
Port changes out of this directory as their dependencies and tests are reconciled.
The MP10 profile uses its own virtual Wii Remote keyboard and mouse bindings.
It does not inherit every feature of the shared renderer.

## Testing

Run the following from the repository root on a Mac with the build prerequisites.

```sh
cmake -S . -B build/test-mp10 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix)" -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
  -DNWIIU_MP10_COMPAT=ON -DNWIIU_ENABLE_METAL=ON
cmake --build build/test-mp10 -j4
ctest --test-dir build/test-mp10 --output-on-failure
```

For a controlled local test, set `NWIIU_USER_DIR` to a new directory and
`SDL_AUDIO_DRIVER=dummy` before invoking the packaged launcher. The optional
`NWIIU_REMOTE_REPLAY` text file supplies decimal triples of first swap, duration
in swaps and WPAD button mask. For instance, `522 10 2` holds Right for ten
swaps and `602 10 2048` holds A. The replay replaces live remote input until
the app exits. Use a separate timeout or instruction budget when automating.
Normal launches use live input and have no scripted buttons or forced mute.
