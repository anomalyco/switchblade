# Switchblade

Fast native launcher (macOS arm64 Liquid Glass + Linux x86_64 Wayland/X11) written in **Blood** over owned Metal/Vulkan (`libs/ui`) and `libs/switchblade_host`.

## Try the `dev` build

Download the latest `dev` build:

| Platform | Download (`dev`) |
| --- | --- |
| **macOS** | [Apple Silicon (`.dmg`)](https://anoma.ly/release/switchblade/desktop/stable/macos-arm64-dmg) · [Apple Silicon (`.zip`)](https://anoma.ly/release/switchblade/desktop/stable/macos-arm64) |
| **Linux x64** | [AppImage](https://anoma.ly/release/switchblade/desktop/stable/linux-x64-appimage) · [DEB](https://anoma.ly/release/switchblade/desktop/stable/linux-x64-deb) · [RPM](https://anoma.ly/release/switchblade/desktop/stable/linux-x64-rpm) · [Executable](https://anoma.ly/release/switchblade/desktop/stable/linux-x64) |

<sub>macOS builds are signed, notarized, and auto-update in the background on <code>dev</code>. On Linux, set <code>chmod +x</code> on the AppImage or standalone executable (placing the standalone executable in a writable <code>PATH</code> directory enables atomic self-updates), then run <code>switchblade --background</code> and bind your compositor shortcut to <code>switchblade</code>.</sub>

## Build & Contribute (for Humans & Agents)

Default branch is **`dev`** — open PRs against `dev`. See **`AGENTS.md`** for Blood idioms, semantic compiler tools, and PR gates.

The compiler and its sealed standard library ship together. `scripts/install-toolchain.sh` downloads the pinned release archive directly from the public [`anomalyco/blood`](https://github.com/anomalyco/blood/releases) repository and verifies its SHA-256 against `scripts/toolchain.sh`. For an older checkout, move any existing top-level `std/` aside first.

### macOS arm64
```sh
gh repo clone anomalyco/switchblade && cd switchblade
./scripts/bootstrap.sh          # fetches pinned Blood compiler and std-store + sets up persistent dev signing cert
./scripts/build.sh              # lints, compiles Blood + ObjC/Metal, signs .build/Switchblade.app
./scripts/run.sh                # launches Switchblade.app via LaunchServices
```

**Storage (macOS):** Open **Storage** to explore disk use. Press Return to open a folder and Escape to go back. ⌘D marks or unmarks an eligible item. Marks follow you across folders. ⌘L opens the review, where ⌘Return moves the reviewed items to Trash. Escape leaves the review. Items that changed or could not be moved stay on the list.

**Contacts:** Open the Contacts command or choose **Settings → Permissions → Contacts → Allow** to request access. Use the signed app, not the bare CLI.

macOS adds Switchblade to **System Settings → Privacy & Security → Contacts** after the request; you can't add it there manually. If you denied access, enable it there and return to Switchblade. If access is restricted, check Screen Time or ask your administrator. Search, birthdays and photos use only the contacts macOS shares. Switchblade skips empty and identifier-only cards and loads small contact photos on demand. They stay in memory; Switchblade never edits your address book.

**Uninstall (macOS):** Type `uninstall <app>` or choose **Uninstall App** from an app’s ⌘K menu. Review sizes (estimates), click or press Space to toggle a row, ⌘A to toggle the app and files, ⌘R to rescan, or Esc to cancel. ⌘Return confirms the action shown in the footer. If the app is running, Switchblade asks it to quit normally and waits up to 30 seconds. Save any work in the app. If it stays open or a reviewed item changes, removal stops. Rescan with ⌘R to try again. Ordinary removals go to Finder’s Trash.

- Switchblade offers only exact `CFBundleIdentifier` data in allowlisted Library folders. Login and background LaunchAgents must point into this app. They start unchecked, ⌘A skips them, and changes apply next sign-in. For macOS-managed items, use **⌘K → Review Login Items in System Settings**.
- A verified single-app Homebrew cask in a standard prefix uses `brew uninstall --cask` instead of Trash for the app. Homebrew removal is permanent. **Deep Clean** is a separate opt-in for casks with a zap stanza: `--zap` replaces manual file selection and can permanently remove data outside the checklist.

### Linux x86_64

All four Linux downloads for 0.1.0 require glibc 2.38 or newer. Check your version with `getconf GNU_LIBC_VERSION`.

```sh
gh repo clone anomalyco/switchblade && cd switchblade
./scripts/install-toolchain.sh linux-x86_64
./scripts/build-linux.sh        # builds .build/switchblade
```

### Windows 11 x64
Requires Git Bash, LLVM (Clang 16+ and `lld-link`), MSVC C++ Build Tools, and the Windows 10/11 SDK:
```sh
gh repo clone anomalyco/switchblade && cd switchblade
./scripts/install-toolchain.sh windows-x86_64
./scripts/build-windows.sh      # builds .build/win/switchblade.exe + switchblade.com
```
Or from PowerShell: `powershell -File scripts/build-windows.ps1`.

### CLI & Dev Workflow
```sh
./scripts/test.sh                            # run the Blood test suite
./scripts/store.sh callers <sym>             # semantic compiler lookup (also: tests, dead, lint, status)
./scripts/blood-feedback.sh audit            # audit local Blood refusals & slow runs
./.build/switchblade --demo                  # sandboxed demo data (use for all screenshots)
./.build/switchblade --demo --motion-trace   # synthetic 120 Hz motion audit
./.build/switchblade --doctor                # Linux only: print platform/icon/catalog diagnostics
./.build/switchblade --demo --headless-daemon --socket /tmp/sb.sock  # persistent offscreen daemon (zero CUA)
./.build/switchblade ctl --socket /tmp/sb.sock inspect               # semantic UI tree + layout audit
./.build/switchblade ctl --socket /tmp/sb.sock screenshot /tmp/s.png # offscreen 1500x920 Retina PNG
./.build/switchblade mcp                     # stdio MCP server for controlling Switchblade
```

See [deterministic interaction tests](docs/SIMULATION.md) to generate longer sequences or replay a failure.

## Launcher shortcuts

- From the launcher, try `settings accent` to jump to a setting or search for an audio
  device by name on macOS. Choose **Input** or **Output** to make it the default.
- Open **Files** with an empty search to see recently used files. In **Schedule**, choose
  **⌘K → Copy Running Late Message** on a meeting to get a draft you can send yourself.
- **Emoji** → **Make a Combo…**: choose up to six emoji, including repeats. Return adds,
  Delete removes the last pick when search is empty, and ⌘↵ names the combo. You can also
  start with ⌥↵ on a tile.
- **Clipboard**: try `from:Slack today type:link` or `from:"Google Chrome" yesterday`.
  Open Paste Deck with ⌘D. With at least two text clips queued, press ⌘↵ to preview them
  together. Tab switches between lines and a Markdown list. Return pastes; Escape cancels.
- **Switch Window** on macOS: ⌘J pairs the selected window with the current one. ⌘S saves
  a layout for the current Space. Use ⌘K to apply or delete saved layouts.
- **Search Screenshots** on macOS searches Spotlight's index of saved screenshots.
  In a native Open dialog, press ⇧⌘G first, then use **Use in Open Dialog** from a file's
  ⌘K menu in Switchblade. You confirm the selection yourself.

## Docs

- **[Extensions](docs/EXTENSIONS.md)** — declarative `switchblade.toml` command packs (`schema = 1`) and built-in icon names.
- **[WebAssembly Plugins](docs/PLUGINS.md)** — sandboxed `schema = 2` plugins built with the Blood `plugin` SDK, `scripts/build-plugin.sh`, and `switchblade ext new|install|remove`.
- **[Import from Raycast or Alfred](docs/MIGRATING-FROM-RAYCAST.md)** — on macOS, preview Raycast snippet and Quicklink exports or Alfred snippet collections. The guide also covers scripts, aliases and hotkeys.
- **[Syncing Settings as Dotfiles](docs/SYNC.md)** — which files in `~/.config/switchblade` belong in dotfiles and which private `0600` files in `~/.local/share/switchblade` must never be synced.

## Features

- **Translate**: Type or paste on the left. When Translate opens with selected or copied text, press Return to translate it. Edits translate after a 350 ms pause. Use ⌘K → **Use OpenCode Only** to disable Google Translate fallback. ⇧Return adds a line. Return skips the pause or copies a finished translation; ⌘Return pastes the current result back. ⌘Z / ⌘⇧Z undo / redo edits. ⌘C copies selected source text or, with no selection, the translation. Use ⌘K for actions, ⌘L / ⌘⇧L for target / source and ⌘S to swap. Each pane scrolls separately and counts its own characters and words.
- **Root Search**: Apps, files, frecency suggestions, inline calculator, unit/currency converter, `:shortcode` emoji rows, System Settings panes, and system commands.
  Try `20% off 150` or `72 F to C` to see the calculation and result side by side. Return copies the answer, ⌘K shows actions, and ↓ moves to the next match. Find copied results in **Calculator History**.
  Type `$BTC`, `$eth` or another supported crypto ticker for one coin’s USD price and fetch time. Quotes are marked stale after five minutes. Return copies the number; ⌘R refreshes the price. Use `0.5 BTC in EUR` to convert an amount or `$BTC-USD` for the market chart.
- **Live Weather**: Enable it in **Widgets**. Open **Weather** to use your approximate location or type a city and press Return. Forecasts refresh when 15 minutes old on launch, summon, Mac wake and while Root or the Widgets preview is visible. A saved city works across launches. For automatic location, open Weather once per launch: background updates reuse that location in memory, never look up your IP or save coordinates. After travelling, use ⌘R in Weather to locate again. Offline, the last forecast stays visible; automatic attempts are at least two minutes apart.
  - Scroll sideways, drag across the eight hours, or press **← / →** (and **End**) to change the light and readings on the single-screen view alongside the five-day forecast. **Home** restores the current hour. Type a city and press **Return** to change locations. **⌘U** switches units. Reduce Motion keeps the sky still and changes readings immediately.
  - The Weather view sits on open glass over a single-pass, texture-free procedural ambient sky-wash shader rendered locally on both macOS (Metal) and Linux (WGSL).
- **Other widgets**: Next Meeting checks Calendar every five minutes on visible Root, summon or wake on Mac, without prompting. Loaded calendars also refresh every 15 minutes for reminders and the menu bar. Meeting badges and clip ages update locally each minute; new clips follow clipboard history. Now Playing checks the track every 30 seconds while visible and on wake, and shares the summon snapshot with Copy Current Track. Playback progress and timers tick locally each second. Ask OpenCode follows session and chat events, with a throttled session check on summon. Widget refreshes run on the next event-loop tick (up to a minute when idle).
- **Price widget**: Open **Widgets**, type a ticker like `AAPL` or `BTC`, then press Return. Or use ⌘K → **Follow AAPL on Root** on a `$TICKER` result. Toggle Price with Return or reorder it with ⌥↑/↓ in Widgets; only three widgets fit. Focus the quote with ↑ from the first Root row, then use Return to open it, ⌘K to change the symbol, or ⌘R to refresh. Age is time since fetch, not the last trade. Yahoo Finance quotes go stale after one minute and shared crypto rates after five. Offline, the last cached price stays visible.
- **Extensions & WebAssembly Plugins**: Declarative `switchblade.toml` command packs (`url` / `argv` / `applescript` / `prompt`) with 230 built-in icon names ([docs/EXTENSIONS.md](docs/EXTENSIONS.md)), plus sandboxed WebAssembly 2.0 plugins (`schema = 2`, inline Root search, and Root widgets) built with the Blood `plugin` SDK and `scripts/build-plugin.sh` ([docs/PLUGINS.md](docs/PLUGINS.md)). Manage both with `switchblade ext new|install|remove|validate|list|icons|logs`.
- **Actions (⌘K)**: Click Actions or press ⌘K to search the current view’s commands. Use ⌘N in Quicklinks or Snippets, ⌘S to capture a browser tab in Quicklinks, ⌘O for the external dictionary, and ⌘⇧⌫ to clear finished timers. In Camera, M toggles mirroring. App Icon offers the same controls in Actions as on the keyboard (Space, R, B).
- **Quicklinks & Web Fallbacks**: Built-in `{query}` links (`g`, `gh`, `yt`, `map`, `wiki`, `mdn`, `npm`, `rs`, `so`, `x`), inline editor, Save Active Browser Tab, and `~/.config/switchblade/quicklinks.tsv`. Click **Open With** or Tab to it and type to search installed apps. Use ↑/↓ and Return to choose, Escape to cancel, or **System Default** to reset. Save with ⌘Return. New choices use the app path in the optional fifth column; existing names, IDs and paths still work with `--app`.
- **Inline Color + WCAG Contrast & Eyedropper**: Live swatches for `#hex`, `rgb()`, `hsl()`, `oklch()`, WCAG 2.1 contrast, and native **Pick Color**.
- **World Clock & Natural Dates**: 100+ countries, cities, and zones (`now in italy`, `time in tokyo`, `3pm in italy`, `3pm pst in est`), date math, and Unix timestamps.
- **Clipboard History (`⌘⇧V`)**: Password-manager skips, `0600` persistence, split preview, rich link previews, PNG capture + Vision OCR search, Paste Deck, and `⌘1`–`⌘9` quick paste. Turn off **Settings → Clipboard → Show Clipboard Items in Search** to hide history matches in the command palette and `ctl search`. It’s on by default. The Latest Clip widget has its own setting.
- **Schedule (`⌘⇧S`)**: Search `calendar` to open the EventKit agenda, which expands from 90 days to four years. Use `⌘N` or `⌘K` → Create Event even when there are no events. Type `Lunch with Ana on 31 December 1pm for 1h` or start in Root with `cal Lunch with Ana December 31 13:00`. Dates without a year use the next occurrence; ambiguous numeric dates use day/month. Click a detail or press Tab to edit its words, then Return to save to the default calendar or Escape to return to your filter.
- **System Monitor** charts CPU, memory used and network traffic over the last minute, with disk space available and battery charge below. Open **Processes** with `⌘O` or `⌘K` → **Open Processes**. Use `Tab` to switch between CPU and memory order, type to filter by name, PID or `:port`, and press `Esc` to return to the summary.
- **Audio & Volume** — Click or drag the volume track, or use `←` / `→` to step by 5% (hold `⌘` while filtering). Press `↵` to switch devices. Open `⌘K` for Mute or Unmute (`⌘M`), Bluetooth Devices (`⌘B`), and Refresh Devices (`⌘R`).
- **GIF (Lab, off by default)**: Turn on **Settings › Labs › GIF Mode**, then search **GIF** in Root (bind it to its own shortcut with ⌘K → Configure Hotkey). Type to search your library, then ↵ copies the GIF as a file, ready to paste into Slack. Paste an X post, a direct `.mp4` link, any page yt-dlp supports, or a local video path and press ↵ to make a looping GIF under 2 MB (it steps frame rate, width and colors down until it fits), copy it and save it to the library. Add a range and a caption after the link: `https://x.com/user/status/123 2-8 when it builds`. Needs `ffmpeg` (and `yt-dlp` for sites other than X). The library is `~/.config/switchblade/gifs`; point `library` in `gif.tsv` (⌘K → Edit GIF Settings) at a folder of GIFs or a repo with `gifs/*.gif` and a `gifs.tsv` index of tags. `switchblade gif <link>` does the same from a terminal.
- **Emoji Picker (`⌘⇧E`)**, **OpenCode Quick Chat (`?`)**, **Processes & `:port` Killer (`⌘⇧P`)**, **Weather**, **Dictionary**, **Snippets & Script Commands**, **Browser Tabs**, **Timers**, **Quick Look (`⌘Y`)**, **Camera Mirror (`⌘⇧M`)**, and **Settings (`⌘,`)**.

## Blood Feedback

Hit a Blood refusal, compiler bug, or slowness? Check `./scripts/blood-feedback.sh audit` and open an issue labeled **`blood-feedback`**.

## License

MIT — see [LICENSE](LICENSE).
