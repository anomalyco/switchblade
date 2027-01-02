# Bundled Quicklink Favicons

Offline monochrome vector sources (`.svg`) and 64×64 white-on-transparent PNG
masks (`.png`) for the ten built-in Quicklink hosts defined in
`builtin_quicklinks()` (`src/quicklinks/quicklinks.blood`). The PNG masks are
compiled into the macOS, Windows, and Linux binaries via
`libs/switchblade_host/mac/bundled_favicons.h` so fresh installs, `--demo`, and
headless runs render crisp, tintable site icons with **no runtime HTTP** and
**no disk-cache reads**.

All ten PNGs are deterministic, non-interlaced 64×64 8-bit straight-alpha RGBA
(color type 6) files containing only `IHDR`, `IDAT`, and `IEND` chunks
(10,770 bytes total; vector sources are 5,505 bytes total). Every pixel stores
`RGB = (255, 255, 255)` with the mark coverage in the alpha channel (including
`alpha = 0` pixels so straight-alpha bilinear filtering never introduces dark
edge fringes). Each mark is normalized so its longest visible side
(`alpha >= 128`) is 64 px, centered, with no padding.

## Sources and Provenance

Nine of the ten vector sources are copied **verbatim** from
[Simple Icons](https://github.com/simple-icons/simple-icons) release
**`16.42.0`** (commit `665f320c106486c2de51f338983f16a11a50bc61`, published
2026-12-27), retrieved on **2027-01-02** from
`https://raw.githubusercontent.com/simple-icons/simple-icons/16.42.0/icons/<slug>.svg`.
The tenth (`maps.apple.com`) uses an original generic map-pin fallback (see
below).

| Host | SVG / PNG stem | Source | Brand owner | Upstream source (per Simple Icons) | Brand guidelines |
| --- | --- | --- | --- | --- | --- |
| `developer.mozilla.org` | `developer.mozilla.org` | Simple Icons `16.42.0` (`mdnwebdocs`) | Mozilla Corporation / Mozilla Foundation | `https://github.com/mdn/yari/blob/77e6cda02f7013219e9da27a00b9424085e60fdb/client/src/assets/mdn-logo.svg` | — |
| `docs.rs` | `docs.rs` | Simple Icons `16.42.0` (`docsdotrs`) | Rust Foundation / docs.rs | `https://docs.rs` | — |
| `en.wikipedia.org` | `en.wikipedia.org` | Simple Icons `16.42.0` (`wikipedia`) | Wikimedia Foundation | `https://commons.wikimedia.org/wiki/File:Wikipedia-logo-v2.svg` | — |
| `github.com` | `github.com` | Simple Icons `16.42.0` (`github`) | GitHub, Inc. | `https://github.com/logos` | `https://github.com/logos` |
| `google.com` | `google.com` | Simple Icons `16.42.0` (`google`) | Google LLC | `https://partnermarketinghub.withgoogle.com` | `https://about.google/brand-resource-center/brand-elements/` |
| `maps.apple.com` | `maps.apple.com` | Original generic map-pin fallback (MIT) | Switchblade (no brand mark) | Authored for Switchblade (24×24 single-path geometric pin) | — |
| `npmjs.com` | `npmjs.com` | Simple Icons `16.42.0` (`npm`) | npm, Inc. / GitHub, Inc. | `https://www.npmjs.com` | `https://docs.npmjs.com/policies/logos-and-usage` |
| `stackoverflow.com` | `stackoverflow.com` | Simple Icons `16.42.0` (`stackoverflow`) | Stack Exchange, Inc. | `https://stackoverflow.design/brand/logo/` | `https://stackoverflow.com/legal/trademark-guidance` |
| `x.com` | `x.com` | Simple Icons `16.42.0` (`x`) | X Corp. | `https://x.com` | `https://about.x.com/en/who-we-are/brand-toolkit` |
| `youtube.com` | `youtube.com` | Simple Icons `16.42.0` (`youtube`) | Google LLC (YouTube) | `https://www.youtube.com/howyoutubeworks/resources/brand-resources/#logos-icons-and-colors` | `https://www.youtube.com/howyoutubeworks/resources/brand-resources/#logos-icons-and-colors` |

### Apple Maps Fallback (`maps.apple.com`)

Simple Icons `16.42.0` does not include an Apple Maps icon (`icons/applemaps.svg`
does not exist; only `Apple`, `Apple Arcade`, `Apple Music`, `Apple News`,
`Apple Pay`, `Apple Podcasts`, and `Apple TV` are present). Rather than
substituting the generic Apple logo or bundling Apple's proprietary raster Maps
app icon, `maps.apple.com.svg` is an original, generic 24×24 single-`<path>`
filled teardrop map pin (opposite-winding circular cutout, compatible with both
`nonzero` and `evenodd` fill rules) authored for Switchblade and licensed under
the repository's MIT `LICENSE`.

### Licensing and Trademark Notice

- **Simple Icons (`16.42.0`):** The Simple Icons repository is released under
  [CC0 1.0 Universal](https://github.com/simple-icons/simple-icons/blob/16.42.0/LICENSE.md).
  Per the Simple Icons
  [Disclaimer](https://github.com/simple-icons/simple-icons/blob/16.42.0/DISCLAIMER.md),
  CC0-1.0 does **not** imply that every individual brand icon in the collection
  is itself CC0, and it does **not** waive any trademark, patent, or third-party
  rights. None of the nine selected entries carry an individual `license` field
  in `data/simple-icons.json` at `16.42.0` (note that `docs.rs` uses
  `docsdotrs`, not `rust`).
- **Brand marks:** The nine brand icons are trademarks, service marks, and/or
  copyrighted brand assets of their respective owners listed above and are
  **not** licensed under Switchblade's repository `LICENSE`. They are bundled
  solely to identify the corresponding built-in Quicklink search destinations
  (nominative/referential use); no affiliation, sponsorship, or endorsement by
  any owner is implied. Downstream distributors (including strict FOSS-only
  Linux distributions or commercial repackagers) should review each owner's
  brand and trademark guidelines before redistributing these assets.
- **Generic map pin (`maps.apple.com.svg` / `maps.apple.com.png`):** Original
  work licensed under Switchblade's MIT `LICENSE`.

## Normalization and Rasterization

Each `<host>.svg` is a `viewBox="0 0 24 24"` file with a single `<path>`. Masks
are generated with optical stroke-weight compensation and tight bounding-box
normalization (rendered with `rsvg-convert 2.63.5` / Cairo `1.18.6`, decoded to
raw RGBA via `ffmpeg n9.1`, and encoded with `zlib` deflate level 9):

1. **Measure (`measure(stroke)`):** Render the `<path>` via `rsvg-convert` inside
   `<svg xmlns="http://www.w3.org/2000/svg" width="832" height="832" viewBox="-1 -1 26 26"><g stroke="black" stroke-width="${stroke}" stroke-linejoin="round">${path}</g></svg>`
   (32 px per SVG unit, 1-unit margin on every side). Sum `alpha / 255` over all
   pixels as `sum`, and take the tight bounding box `[l, t, r, b)` of pixels with
   `alpha >= 128`. Let `d = max(r - l, b - t)`, and return
   `x = (l + r) / 64 - 1`, `y = (t + b) / 64 - 1`, `span = d / 32`, and
   `fill = sum / (d * d)`.
2. **Optical stroke weight:** Compute
   `stroke = min(0.85, max(0, (0.415 - measure(0).fill) * 4))`, then measure
   `m = measure(stroke)`.
3. **Render 64×64 mask:** Render via `rsvg-convert`:
   `<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64"><g transform="translate(32 32) scale(${64 / m.span}) translate(${-m.x} ${-m.y})" fill="#ffffff" stroke="#ffffff" stroke-linejoin="round" stroke-width="${stroke}">${path}</g></svg>`.
4. **Deterministic PNG encoding:** Set every pixel to straight-alpha
   `(255, 255, 255, alpha)` using the rendered alpha channel. Encode as
   non-interlaced 8-bit RGBA (color type 6) with only `IHDR`, `IDAT`, and `IEND`
   chunks (stripping Cairo's `bKGD` chunk), selecting the smallest `zlib`
   deflate stream (`level = 9`, `memLevel = 8`, `Z_DEFAULT_STRATEGY`) across
   fixed PNG filters `0..4` and the adaptive min-sum-of-signed-bytes filter
   (tie-breaking by first candidate).

Any future permanent generator added to this repository must be written in Blood
under `tools/*.blood` (no Python).

### Measured Parameters and Sizes

| Host | SVG bytes | PNG bytes | `fill` (s=0) | `stroke` | `fill` (final) | `m.span` | Visible bbox (`a >= 128`) | Corner alpha `(TL,TR,BL,BR)` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `developer.mozilla.org` | 233 | 1,047 | 0.396412 | 0.074351 | 0.407165 | 24.06250 | `[0, 3, 64, 61)` (64×58) | `0, 0, 0, 0` |
| `docs.rs` | 778 | 1,028 | 0.439379 | 0.000000 | 0.439379 | 24.00000 | `[0, 4, 64, 60)` (64×56) | `0, 0, 0, 0` |
| `en.wikipedia.org` | 1,408 | 1,225 | 0.179154 | 0.850000 | 0.264009 | 24.87500 | `[0, 11, 64, 53)` (64×42) | `0, 0, 0, 0` |
| `github.com` | 822 | 1,327 | 0.428428 | 0.000000 | 0.428428 | 24.00000 | `[0, 1, 64, 63)` (64×62) | `0, 0, 0, 0` |
| `google.com` | 457 | 1,264 | 0.379548 | 0.141808 | 0.392366 | 24.12500 | `[1, 0, 63, 64)` (62×64) | `0, 0, 0, 0` |
| `maps.apple.com` | 291 | 958 | 0.436191 | 0.000000 | 0.436191 | 24.00000 | `[9, 0, 55, 64)` (46×64) | `0, 0, 0, 0` |
| `npmjs.com` | 317 | 399 | 0.725029 | 0.000000 | 0.725029 | 24.00000 | `[0, 0, 64, 64)` (64×64) | `0, 0, 0, 0` |
| `stackoverflow.com` | 441 | 1,276 | 0.316902 | 0.392392 | 0.373289 | 24.37500 | `[5, 0, 59, 64)` (54×64) | `0, 0, 0, 0` |
| `x.com` | 299 | 1,562 | 0.245732 | 0.677071 | 0.332781 | 24.68750 | `[1, 0, 63, 64)` (62×64) | `44, 0, 44, 44` |
| `youtube.com` | 459 | 684 | 0.624334 | 0.000000 | 0.624334 | 24.00000 | `[0, 9, 64, 55)` (64×46) | `0, 0, 0, 0` |

All ten marks measure center `(m.x, m.y) = (12, 12)`.

### Bundled File SHA-256 Checksums

Vector sources (`.svg`):

```text
76815945fb831b28faebd3b936473d768c83ce186e0b6e38e1b2c79ccf330d90  developer.mozilla.org.svg
dafa7d188bd5a148acf76eab64b70205887e0561e25661bb9e15fbee84d06094  docs.rs.svg
2b2acdcf513d7e4d4d6a137bc047d64162ab55955602a01984edf81019efa9f4  en.wikipedia.org.svg
3bf8cceead820aec50d4ee825a3fd02c5a1cd6665cc9cf4cbf3d9c8861a204bb  github.com.svg
d8cf9fb2d5e234e03254f1d6400d8cc8160c309b010d031a64f37084b5a21d01  google.com.svg
ce14cab8524479434f35ead1d8f562097fa095626382e2f8079f45779f3af1b9  maps.apple.com.svg
00b410dc2c839cfa62910a065eaf28a48cbdb4babe503cf34d475cc94ba03be1  npmjs.com.svg
a074c44f111abcb2413908af449687304ab0d77e6dc579743aca2592f677e3d7  stackoverflow.com.svg
693e68863eceb8dc9f72e2acd386ab9c20a10858dab2c076212f7084cb7a32fe  x.com.svg
5038808acbbc4e6edda16cbeb1cc6dec80e4e4ee4e227e039c41229fa222aa8c  youtube.com.svg
```

PNG masks (`.png`):

```text
1d334fb9de121b568db1c6fe4e748caaf6ea2e949b1610eff2a1ed86860f7400  developer.mozilla.org.png
f837360150a48246ad54ec768eaea181b4cf836f290cce5844d9d0a580617531  docs.rs.png
a5b5f3e883ca429687d71d667a3f88d1468ad3f72a6de60abdd93088b1dbaedd  en.wikipedia.org.png
22ea83d9a945a55a4c4748c9c186d39df154f28e51d798709b7523adf8a1f2c6  github.com.png
85ac72deb5db029a06b485d1d5555cd153c1b08f954e0e4e987736b029a9508a  google.com.png
5e67df3edf9195dfeaa330241d6bd6a1a62023034a465d1fcc6676bc1bbbe326  maps.apple.com.png
fc65b3151dffdff583daa704c12a7c89192346d3e8736ce2983d096157a232a3  npmjs.com.png
c29ab71d8169035335f30cd4d5eac1088a7c164911fd3c6b71839609c2de53fa  stackoverflow.com.png
1db44941e3ea83c1f04e1575c71dd70db8917985d6e028b1604bcdc36c4c3910  x.com.png
cff175c1aaacd1dcd25e874ad527324055a7cba759ba724d41ea2af12dfade51  youtube.com.png
```

## Caveats

- **White masks require theme tinting:** Because every PNG is a pure white
  (`#ffffff`) transparent mask with no background plate, callers must tint it
  with the active foreground/pill ink color (especially in light themes, where
  untinted white is invisible on light surfaces).
- **No built-in padding and `x.com` corners:** Each mask fills 64 px along its
  longest visible axis with zero padding. `x.com.png` has anti-aliased alpha
  `44` at `(0, 0)`, `(0, 63)`, and `(63, 63)` because its stroked diagonal
  corners reach the canvas edge; callers/tests that bypass outer padding must
  not assume `px[3] == 0` at `(0, 0)` for every raw mask.
- **Premultiplied decoders and `alpha == 0`:** Although the PNGs store
  `RGB = (255, 255, 255)` for `alpha == 0`, decoders that pass through a
  premultiplied buffer (Cairo `ARGB32`, CoreGraphics `PremultipliedLast`) and
  unpremultiply back to straight RGBA will zero `RGB` where `alpha == 0`. Upload
  premultiplied or restore `RGB = 255` before straight-alpha bilinear sampling
  to avoid dark fringes.
- **Static snapshots take precedence:** For these ten hosts, `resolve_thumb`
  serves the embedded PNG directly without consulting `favicons-v2/` on disk or
  issuing HTTP requests (avoiding stale/low-res fetches and keeping
  demo/headless runs isolated from user cache files). Upstream rebrands require
  updating the SVG, regenerating the PNG, and updating
  `libs/switchblade_host/mac/bundled_favicons.h`.
- **Host-keyed lookup (`map` on Linux/Windows):** The built-in `map` Quicklink
  uses `https://maps.apple.com/?q={query}` on macOS (showing
  `maps.apple.com.png`, the generic map pin) and
  `https://www.google.com/maps/search/{query}` on Linux and Windows (host
  `google.com`, so it shows `google.com.png`).
- **Exact host matching:** `sb_bundled_favicon_lookup` matches ASCII
  case-insensitively after stripping at most one leading `www.` (matching
  `quicklink_host` and `bang_favicon_host`). Other subdomains (such as
  `gist.github.com` or `de.wikipedia.org`), paths, ports, and embedded NULs do
  not match.
- **C11 byte arrays instead of C23 `#embed`:** macOS and Windows compile with
  `-std=c23`, but Linux builds and CI (Ubuntu 24.04 Clang 18) compile
  `libs/gui2/linux` with `-std=c11 -Wall -Wextra -Werror`. Storing C11
  `static const uint8_t` arrays in
  `libs/switchblade_host/mac/bundled_favicons.h` shares one header across all
  three platforms and triggers the existing `*.h` object-cache invalidation in
  `scripts/build.sh` and `scripts/build-windows.sh`. `tests/image_linux_test.c`
  and `tests/favicon_win_core_test.c` assert byte-for-byte equality with
  `assets/favicons/*.png`.
- **Linux non-bundled favicons:** Linux still does not fetch or disk-cache
  arbitrary third-party favicons; non-bundled hosts continue to fall back to the
  configured Quicklink symbol, site initial, or globe.

## Regenerating Byte Arrays

To format an updated PNG as 32-byte-per-line C11 hex literals (POSIX `od` +
`awk`, no Python or Perl) for `libs/switchblade_host/mac/bundled_favicons.h`:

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
