# Bundled Quicklink Favicons

Offline PNG site icons for the ten built-in Quicklink hosts defined in
`builtin_quicklinks()` (`src/quicklinks/quicklinks.blood`). They are compiled into
the macOS, Windows, and Linux binaries via `libs/switchblade_host/mac/bundled_favicons.h`
so fresh installs, `--demo`, and headless runs render real site icons with **no runtime
HTTP** and **no disk-cache reads**.

All files are non-interlaced 8-bit RGB or RGBA PNGs containing only `IHDR`, `IDAT`, and
`IEND` chunks (19,131 bytes total).

## Sources and Attribution

Retrieved on **2027-01-02** from each site's public first-party web/CDN icon asset:

| Host | File | Size / Format | Bytes | Owner | Source URL | Processing |
| --- | --- | --- | ---: | --- | --- | --- |
| `google.com` | `google.com.png` | 64×64 RGBA | 3,270 | Google LLC | `https://www.gstatic.com/images/branding/googleg_gradient/1x/googleg_gradient_standard_64dp.png` | Unmodified (matches `www.google.com`'s gradient `G` favicon) |
| `github.com` | `github.com.png` | 64×64 RGB | 2,906 | GitHub, Inc. | `https://github.githubassets.com/apple-touch-icon-144x144.png` | Area-downscaled from 144×144; lossless PNG recompression |
| `youtube.com` | `youtube.com.png` | 64×64 RGBA | 1,009 | Google LLC (YouTube) | `https://www.youtube.com/s/desktop/10f48ce7/img/favicon_144x144.png` | Premultiplied area-downscaled from 144×144; lossless PNG recompression |
| `maps.apple.com` | `maps.apple.com.png` | 64×64 RGBA | 6,935 | Apple Inc. | `https://maps.apple.com/static/maps-app-web-client/images/maps-app-icon-120x120.png` | Premultiplied area-downscaled from 120×120; lossless PNG recompression |
| `en.wikipedia.org` | `en.wikipedia.org.png` | 64×64 RGB | 1,146 | Wikimedia Foundation | `https://en.wikipedia.org/static/apple-touch/wikipedia.png` | Area-downscaled from 160×160; stored as RGB; lossless PNG recompression |
| `developer.mozilla.org` | `developer.mozilla.org.png` | 64×64 RGB | 960 | Mozilla Corporation / Mozilla Foundation | `https://developer.mozilla.org/apple-touch-icon.png` | Area-downscaled from 192×192; stored as RGB; lossless PNG recompression |
| `npmjs.com` | `npmjs.com.png` | 64×64 RGB | 216 | npm, Inc. / GitHub, Inc. | `https://static-production.npmjs.com/3dc95981de4241b35cd55fe126ab6b2c.png` | Area-downscaled from 180×180; lossless PNG recompression |
| `docs.rs` | `docs.rs.png` | 32×32 RGBA | 448 | Rust Foundation / docs.rs | `https://docs.rs/-/static/favicon.ico` | Extracted native 32×32 BGRA frame from `.ico`; lossless PNG recompression |
| `stackoverflow.com` | `stackoverflow.com.png` | 64×64 RGB | 1,103 | Stack Exchange, Inc. | `https://cdn.sstatic.net/Sites/stackoverflow/Img/apple-touch-icon.png` | Area-downscaled from 180×180; stored as RGB; lossless PNG recompression |
| `x.com` | `x.com.png` | 64×64 RGB | 1,138 | X Corp. | `https://abs.twimg.com/responsive-web/client-web/icon-ios.77d25eba.png` | Area-downscaled from 1024×1024; stored as RGB; lossless PNG recompression |

### Trademark and Licensing Notice

These icons are trademarks, service marks, and/or copyrighted brand assets of their
respective owners listed above. They are **not** licensed under Switchblade's repository
`LICENSE`. They are bundled solely to identify the corresponding built-in Quicklink
search destinations (nominative/referential use); no affiliation, sponsorship, or
endorsement by any owner is implied. Downstream distributors (including strict
FOSS-only Linux distributions or commercial repackagers) should review each owner's
brand/trademark guidelines before redistributing these assets.

### Bundled File SHA-256 Checksums

```text
68479dd2b9e2fc5e5558ff5f1e8857b6c8d589db9f7c51c2cad3e40833d8b38d  developer.mozilla.org.png
9357324f0db3efbbeb9f8c1e84b8e7456a5407036109cea56d7e07d49b809db4  docs.rs.png
ffbcf50fec77f36e215bb5e8a54c13addaddc27c415360d41b025343536323c4  en.wikipedia.org.png
df5bbc7cd54517c1c8906a0bf85d250aa9c70510917dcf90f89bcee29d738138  github.com.png
52967cda2692c1db70225842679355c4a3fc5159ebb6df6ea131a1d8555b22ad  google.com.png
923849d39557ec11426490123f5a599747982e2bcb4214d371804f00c063ca16  maps.apple.com.png
a55ea36e94bd721c185b53e24bccc9f1f9bc0d0f16cebd671339518619a16dba  npmjs.com.png
216ba2b767a82e8acdd4d7944e74fd2bc4c2e2ab5602d2bbc6ff498f2a80230a  stackoverflow.com.png
f22f205ba2e8d9839cb7ca554e6e4ad1f868ffaefb4d55a979f95aca317738a3  x.com.png
05ef8d2681b2e2751991507ae57235beac23be5790bc227fe429558509e98fa2  youtube.com.png
```

## Caveats

- **Static snapshots take precedence:** For these ten hosts, `resolve_thumb` serves the
  embedded PNG directly without consulting `favicons-v2/` on disk or issuing HTTP
  requests (avoiding stale/low-res fetches and keeping demo/headless runs isolated from
  user cache files). Upstream rebrands require refreshing the PNG and regenerating
  `libs/switchblade_host/mac/bundled_favicons.h`.
- **Host-keyed lookup (`map` on Linux/Windows):** The built-in `map` Quicklink uses
  `https://maps.apple.com/?q={query}` on macOS (showing `maps.apple.com.png`) and
  `https://www.google.com/maps/search/{query}` on Linux and Windows (host `google.com`,
  so it shows `google.com.png`).
- **Exact host matching:** `sb_bundled_favicon_lookup` matches ASCII case-insensitively
  after stripping at most one leading `www.` (matching `quicklink_host` and
  `bang_favicon_host`). Other subdomains (such as `gist.github.com` or
  `de.wikipedia.org`), paths, ports, and embedded NULs do not match.
- **`docs.rs` native resolution:** `docs.rs` only publishes 17×17 and 32×32 frames in
  `/-/static/favicon.ico`, so `docs.rs.png` is stored at 32×32 rather than upscaled on
  disk. Its upstream white outline keeps the black `R` legible on dark and light tiles.
- **Dark and light theme contrast:** `github.com`, `developer.mozilla.org`, and `x.com`
  use their official opaque dark-tile touch icons, and `en.wikipedia.org` uses its
  official white-matted touch icon, so they stay legible in both dark and light themes
  under the existing favicon rasterizer (which lifts dark monochrome transparent marks to
  near-white ink).
- **C11 byte arrays instead of C23 `#embed`:** macOS and Windows compile with `-std=c23`,
  but Linux builds and CI (Ubuntu 24.04 Clang 18) compile `libs/gui2/linux` with
  `-std=c11 -Wall -Wextra -Werror`. Storing C11 `static const uint8_t` arrays in
  `libs/switchblade_host/mac/bundled_favicons.h` shares one header across all three
  platforms and triggers the existing `*.h` object-cache invalidation in
  `scripts/build.sh` and `scripts/build-windows.sh`. `tests/image_linux_test.c` and
  `tests/favicon_win_core_test.c` assert byte-for-byte equality with `assets/favicons/*.png`.
- **Linux non-bundled favicons:** Linux still does not fetch or disk-cache arbitrary
  third-party favicons; non-bundled hosts continue to fall back to the configured
  Quicklink symbol, site initial, or globe.

## Regenerating Byte Arrays

To format an updated PNG as 32-byte-per-line C11 hex literals (POSIX `od` + `awk`, no
Python or Perl) for `libs/switchblade_host/mac/bundled_favicons.h`:

```sh
od -An -tx1 -v assets/favicons/<host>.png | awk '
  { for (i = 1; i <= NF; i++) {
      if (n % 32 == 0) printf "    "
      printf "0x%s,", $i
      if (++n % 32 == 0) printf "\n"
    }
  }
  END { if (n % 32 != 0) printf "\n" }'
```

Keep `libs/switchblade_host/mac/bundled_favicons.h` at or under 800 lines
(`scripts/style-lint.sh`).
