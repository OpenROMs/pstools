# pstools

`pstools` is a clean C++17 PlayStation toolkit for the jobs OpenROM needs:

- **PS3**: decrypt and re-encrypt region-table ISOs with a user-supplied AES-128 disc key.
- **PS4 / PS5**: inspect `\x7FCNT` / `\x7FFIH` / `\x7FLIH` `.pkg` headers, entry tables, `param.sfo`, `param.json` and artwork; extract every entry, including encrypted ones as `.enc` plus the raw `pfs.img`.
- **PS1 to PSP**: build a PSP `EBOOT.PBP` from a `.cue` / `.bin` PS1 disc, and extract an `EBOOT.PBP` back to `disc.bin` + `disc.cue`.
- **Info**: one `info` command with human-readable and `--json` output.

`pstools` bundles **zero Sony keys**. PS3 and encrypted PKG work needs key material you supply. The only bundled PSP files are the MIT-licensed `DATA.PSP` loader and `startdat.png` from [rom-converto](https://github.com/DevYukine/rom-converto), with their hashes and source credited below.

## Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The only build dependencies are CMake 3.20+, a C++17 compiler, Python 3 (for embedding the two PSP resources at configure time), and a C compiler. zlib, OpenSSL and libpng are **not** required: AES, deflate and JSON are vendored under `third_party/`.

Release builds cover `windows-x86_64`, `linux-x86_64`, `linux-arm64`, `macos-arm64` and `macos-x86_64`. The Linux and macOS jobs run `ldd` / `otool -L` and fail if the executable has an unresolved or non-system dependency, so the archives stay self-contained.

## Commands

```bash
# PS3
pstools ps3-decrypt game.iso game.decrypted.iso --key disc.dkey
pstools ps3-encrypt game.decrypted.iso game.iso --key disc.dkey

# PS4 / PS5
pstools info game.pkg --json
pstools pkg-extract game.pkg ./game-pkg

# PS1 -> PSP
pstools ps1-to-pbp game.cue EBOOT.PBP --title "Game" --disc-id SLUS-99999
pstools ps1-to-pbp game.bin EBOOT.PBP --disc-id SLUS-99999   # one-track BIN
pstools pbp-extract EBOOT.PBP ./eboot-out

# Any supported input
pstools info game.iso --json
pstools info EBOOT.PBP --json
```

Every command accepts `--force` to overwrite an existing output and `--quiet` to suppress `Progress:` lines. `info` accepts `--key <hex|file>` when you want a PS3 encryption verdict.

### PS3 key files

`--key` takes either 32 hex digits or a file. A 16-byte file is used as the raw key. A text file may contain one or more 32-hex-digit keys, one per line or separated by whitespace; `label = <hex>` lines are accepted. When several keys are present, the first one that turns a sampled encrypted sector into plausible plaintext is used.

## Format notes

### PS3 region table

Sector 0 holds `N` at `0x00` and a flat big-endian `u32` array at `0x0C`. The disc alternates plain and encrypted regions (`2N-1` regions, first and last plain). Encrypted sectors are AES-128-CBC with a zeroed 12-byte prefix and the absolute LBA as a big-endian `u32` in the last four IV bytes; the chain resets every sector. `pstools` writes the region-table span, matching the reference implementation.

### PS4 / PS5 PKG

`pstools` reads the container header, entry table and name table. `param.sfo` and `param.json` are parsed for title, title ID, category, versions, firmware and artwork metadata. `pkg-extract` writes every entry using its package name; encrypted entries are written with a `.enc` suffix and the raw PFS image is written as `pfs.img`. A `pkg.json` manifest records every entry and its flags. Decrypting encrypted PKG entries is intentionally out of scope: that needs per-entry keys and is not part of this release.

### PS1 EBOOT.PBP

`ps1-to-pbp` accepts a CUE with raw 2352-byte `MODE1/2352`, `MODE2/2352` or `AUDIO` tracks, or a single `.bin`. It rejects non-binary files, partial sectors, stored pregaps/postgaps, tracks out of order and discs past `99:59:74`. The builder writes a `PSISOIMG` with stored-deflate blocks, a standard nine-key `PARAM.SFO`, the `DATA.PSP` loader, and a `STARTDAT` splash. `pbp-extract` inflates stored or deflated blocks back to `disc.bin` and regenerates `disc.cue` from the TOC.

## Verification

The test suite covers:

- NIST AES-128-CBC vectors.
- PS3 region-table parsing, per-sector IV construction, decrypt and re-encrypt byte-for-byte round trips.
- PS3 `PS3_DISC.SFB` / `PARAM.SFO` info reads.
- `PARAM.SFO` writer/parser agreement.
- PS4 CNT `param.sfo` metadata and extraction.
- PS1 CUE -> `EBOOT.PBP` -> `disc.bin` / `disc.cue` byte-for-byte round trips.
- PBP header, segment and `PSISOIMG` magic parsing.

Run `ctest --test-dir build --output-on-failure` after every change.

## Upstream credit

`pstools` is a C++17 port of the PlayStation parts of **[DevYukine/rom-converto](https://github.com/DevYukine/rom-converto)** (MIT), pinned at commit [`b0a14ba`](https://github.com/DevYukine/rom-converto/commit/b0a14ba06d71d7274dbb22702ebb7d23b869c388) (`v0.28.0`). The PS3 region/crypto logic, SFO/SFB readers, PKG container layout and PS1 PBP layout follow that project. The two PSP resources are copied from the same MIT-licensed project:

- `resources/psx/DATA.PSP` — SHA-256 `30c0517dd5463dcb43ce768485fc8e9d756b41b7b7e831966dfcadf5bef94db3`; source [`resources/psx/data_psp/`](https://github.com/DevYukine/rom-converto/tree/main/resources/psx/data_psp).
- `resources/psx/startdat.png` — SHA-256 `048ae127729352dd099faff77cc32efb7421c5afc022081894e9d2193004a73b`; source [`resources/psx/startdat.svg`](https://github.com/DevYukine/rom-converto/tree/main/resources/psx).

Other vendored libraries and their licences are listed in [`ATTRIBUTION.md`](ATTRIBUTION.md).

## Licence

MIT. See [`LICENSE`](LICENSE).
