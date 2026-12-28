# Switchblade landing page

A static page: `index.html` with inlined CSS and a few small scripts. The one built file is the launcher in the hero, and it's committed, so the page itself has no build step. All paths are relative, so it works at a domain root or under a subpath.

## Preview

```sh
bunx serve site
```

## Before launch

1. **URL.** Confirm the address. `https://anoma.ly/switchblade/` is a placeholder in `index.html` (canonical, Open Graph, JSON-LD), `robots.txt`, `sitemap.xml` and `llms.txt`. Crawlers only read `robots.txt` at the domain root, so under a subpath add the sitemap line to the root file.
2. **Downloads.** Every link uses the `dev` channel. Move them to `stable`, then update the sizes, `softwareVersion` and the "development builds" line in `index.html` and `llms.txt`.
3. **GitHub.** The page links to `github.com/anomalyco/switchblade`, which returns 404 to signed-out visitors until the repository is public.
4. **Plugin example.** `coin_flip` uses the plugin SDK from #414. Merge that first, and check the example still matches.
5. **Linux signing key.** Pin `UPDATE_LINUX_ED25519_PUBKEY_HEX` in `src/updater/updater.blood` before cutting signed Linux releases. It's empty today, so the page doesn't say Linux updates are signed.

## Editing

- **The column** is 750 px wide, the launcher's real size, so captures are shown pixel for pixel on a 2x display.
- **Captures** are 1500×920 WebP with transparent corners, from `switchblade --demo --synthetic-catalog --headless-render`. Never use real data. All are lossless except Weather, whose sky compresses badly.
- **`ink.js`** is the water behind the hero: the solver and shader from blood-lang.org, with this page's colors and the app icon as the light. `WINE` sets the color, `FEEL` sets how the water moves, and `[data-ink]` in the CSS swaps in a painted glow where WebGL2 is missing. It stops offscreen and draws one still frame with reduced motion.
- **The launcher** in `assets/app/` is the desktop app itself, compiled to WebAssembly and running on demo data. `site-web/main.blood` stands in for the desktop: it supplies text widths, a clock, input and a staged Storage scan. After a change to `src/` that the page should show, run `site-web/build.sh`, then `bun site-web/check.mjs`, which drives the result without a browser.
  - `launcher.js` waits until the stills are near the screen, then loads the rest. They stay if WebGPU is missing, and wait for a press if the visitor prefers less motion or data.
  - `paint.js` runs the desktop's WGSL for shapes. The browser draws text, icons and frosted backdrops.
  - `icons.js` holds the symbols and app icons, all drawn by hand. The check fails if the app asks for one it doesn't have.
  - `windows.js` holds the small windows that apps open.
- **`storage.js`** is the fallback without WebGPU. It draws the Storage view live over `assets/storage.webp`, using the sizes, colors and springs in `src/storage`. `HOME` holds the demo's folders. Compare it with a fresh capture whenever that view changes. `assets/storage-file.webp` is the footer with a file selected.
- **The answers** are what the app returned in the demo. Run a new query before adding it.
- **The icon** is three layers cut from `assets/AppIcon-1024.png` in the repository root, so the blade can slide out of the handle. Press it to flick it.
- **`og.png`** is 1200×630, with the ink held at one moment. Rename it or add `?v=2` when it changes, because previews are cached.
- **Inter** loads only where the Apple system font is missing.
