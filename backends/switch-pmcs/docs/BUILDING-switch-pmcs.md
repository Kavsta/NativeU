# Building the independent Color Splash EU backend

Start with the [source preparation command](../README.md#prepare-a-local-source-tree). The commands below run in that verified checkout. The [original build guide](../upstream/docs/BUILDING-switch-pmcs.md) is available there with a link to the handheld results.

## Inputs

- An extracted EU v0 game with `code/main.rpx`, `content/` and `meta/meta.xml`. The tested identity is `WUP-P-CNFP`, title ID `000500001F600B00`.
- Python 3.11+, CMake, Ninja, devkitPro, devkitA64, libnx and Switch zlib. Set `DEVKITPRO` and put the devkitA64 and devkitPro tools on your path.
- A Switch codec installation with headers in `include/` and static `libavcodec.a`, `libswresample.a`, `libavutil.a` and `libdav1d.a` in `lib/`. Set `PMCS_CODECS` to that installation and `EU_ROOT` to your extracted game. Use absolute paths.
- For the host shader tools, a C++20 compiler with zlib. The first-visit extractor uses clang++. Retain `NATIVEU_ROOT` pointing to the NativeU repository.

## Generate and compile

These commands build the **lab**. Set `YEXP_DEV_TOOLS=ON` for scripted routes, the remote launcher and frame measurements. For normal play, use the [single-screen player instructions](PLAYER.md) in a separate build directory and leave developer tools off.

For the fixed player or lab, include `--fountain` at source preparation. The three optional hooks edit fresh generated units in place. The EU checks accept the original generator and the default fused generator from `best-0101`. Other generator options may produce different hashes. Their SHA-256 guards reject unexpected code. Run each once after generating the matching units. Stop if the layout differs.

```sh
set -eu
cd "$PMCS_SOURCE"
python3 tools/recomp/recomp.py --title pmcs "$EU_ROOT/code/main.rpx" build/gen
python3 tools/swhdbase/pmcs_lz_hooks.py build/gen/code_028.c
python3 tools/swhdbase/pmcs_movie_hooks.py build/gen/code_009.c
python3 tools/swhdbase/pmcs_movie_drain.py build/gen/code_036.c
cmake -S . -B build/switch -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DYEXP_TITLE=pmcs \
  -DYEXP_BASE_REG=ON -DYEXP_SWITCH_HIDDEN=ON \
  -DYEXP_DEV_TOOLS=ON -DYEXP_HOME=sdmc:/switch/pmcs-eu-test \
  -DPMCS_CODECS="$PMCS_CODECS"
cmake --build build/switch --target scbl_nro --parallel 5
```

The final hook waits for an occupied PCM slot to become free before the last
stereo flush. It handles guest cancellation and checks both input and output
hashes. Use all three hooks to reproduce the latest handheld test.

The NRO is `build/switch/scbl.nro`. The compiled home above is an example for an isolated test. Keep the NRO, private shaders and paths for each test together. Avoid reusing saves or a live cache across backends.

## Host shaders and test settings

Build the host compiler in a separate directory with the native toolchain.

```sh
cmake -S tools/switch/dksh_cache -B build/host-dksh -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/host-dksh --target dksh_cache
export DKSH_CACHE="$PWD/build/host-dksh/dksh_cache"
export NRO="$PWD/build/switch/scbl.nro"
```

Follow [the conversion guide](PMCS-HANDHELD.md#private-shader-conversion) with local source records and the matching shader profile. The two [example presets](../../switch-swhd/tools/swhdbase/pmcs-handheld/) omit machine-specific paths. Set the four paths described in [test isolation](PMCS-HANDHELD.md#build-and-isolate-the-test). The supplied route automates controls and exits. Leave it out of manual play and remove the timed exit and capture settings for that use.

## Checks without a game launch

Run from the assembled checkout. Use a host compiler with assertions enabled.

```sh
T=tools/swhdbase/pmcs-handheld
D=runtime/src/gfx/deko
P=titles/pmcs/src
N="$NATIVEU_ROOT/nWiiURuntime"
mkdir -p build/host-checks
(
  set -e
  tests="$NATIVEU_ROOT/backends/switch-pmcs/tests/shared-host-tests.patch"
  git apply --whitespace=error "$tests"
  trap 'git apply -R "$tests"' EXIT
  python3 -B tools/swhdbase/test_headless_audio.py
  bash tools/swhdbase/test_yexp_pack.sh
)
( cd "$T" && python3 -B -m unittest test_mac_to_dksh test_profiles )
for test in check_dsp lease check_native verify_component; do
  clang++ -std=c++20 -O2 -I"$D" -Iruntime/src/hle -I"$P" -I"$N/include" "$T/$test.cpp" -o "build/host-checks/$test"
  "build/host-checks/$test"
done
clang++ -std=c++20 -O2 -I"$D" tools/swhdbase/test_tex_check.cpp -o build/host-checks/textures
build/host-checks/textures
clang++ -std=c++20 -O2 -I"$P" -I"$N/include" "$T/check_lz.cpp" "$N/src/lz.cpp" -lz -o build/host-checks/lz
build/host-checks/lz
```

The [host test patch](../tests/shared-host-tests.patch) temporarily updates two test scripts in the assembled checkout. The audio check follows calls into `titles/*/src`. The shader test uses the position macro and entry point layout the decompiler emits. Export `DKSH_CACHE` as above to exercise the actual compiler, including the 17-input vertex shader. Without it the pack test skips that section. The patch leaves the runtime and pinned source export unchanged.

The no-argument LZ check compares 40,000 seeded inputs. To validate archive members, supply private `Fld_TN_*.lzarc` files as additional arguments. The optional `check_movie.cpp` test needs the opening film and host FFmpeg. The measured results and remaining uncertainties are in [the handheld report](PMCS-HANDHELD.md).
