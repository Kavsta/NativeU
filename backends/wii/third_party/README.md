# Vendored decoders

Both are BSD-licensed and used unchanged; each folder carries its project's `LICENSE`. They are compiled
into the console (Switch and Mac) so that a disc pack's compressed chunks (`recomp/runtime/disc_pack.c`,
methods 1 and 2) can be read without a system library.

| folder | project | version | release archive (sha-256) | files |
|---|---|---|---|---|
| `zstd/` | [Zstandard](https://github.com/facebook/zstd), BSD-3-Clause (or GPL-2.0, at our choice: BSD) | 1.5.7 | `zstd-1.5.7.tar.gz` eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3 | `zstddeclib.c` (the decoder only, one file), `zstd.h`, `zstd_errors.h`, `LICENSE` |
| `lz4/` | [LZ4](https://github.com/lz4/lz4), BSD-2-Clause | 1.10.0 | `lz4-1.10.0.tar.gz` 537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b | `lib/lz4.c`, `lib/lz4.h`, `lib/LICENSE` |

Both archives' sha-256 equal the `.sha256` files published beside them on the projects' release pages.

`zstddeclib.c` is made from the release's sources by its own script, unchanged:

    cd zstd-1.5.7/build/single_file_libs
    python3 combine.py -r ../../lib -x legacy/zstd_legacy.h -o zstddeclib.c zstddeclib-in.c

(that is `create_single_file_decoder.sh`; it sets `ZSTD_LEGACY_SUPPORT 0` and `ZSTD_DISABLE_ASM 1`).
