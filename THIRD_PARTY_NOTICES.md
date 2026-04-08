# Third-Party Notices

This repository contains third-party code and materials that remain under their original license terms.

## Included Dependency: Zstandard

- Name: Zstandard (`zstd`)
- Upstream: https://github.com/facebook/zstd
- Copyright: Meta Platforms, Inc. and affiliates
- Local paths:
  - `tools/zstd_src/lib/`
  - `csrc/zstddeclib.c`
  - `third_party/zstd/LICENSE`
  - `third_party/zstd/COPYING`

### How It Is Used Here

- `tools/zstd_src/lib/` contains the bundled upstream zstd library source tree used for headers and reference source material
- `csrc/zstddeclib.c` is an amalgamated single-file decompressor derived from zstd

### License Terms

According to the upstream zstd project, Zstandard is dual-licensed under:

- BSD-style license
- GPLv2

The upstream license files are included in:

- `third_party/zstd/LICENSE`
- `third_party/zstd/COPYING`

You should review those files and comply with the applicable upstream terms when redistributing this repository.

## Project License Boundary

The root `LICENSE` file covers this repository's original project code and repository materials, unless a file or bundled component states otherwise.

Bundled third-party components keep their own notices and license terms.
