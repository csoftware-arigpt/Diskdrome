# Diskdrome

**Navidrome (Subsonic) offline downloader for the FiiO Snowsky Disc.**

Diskdrome lets you browse your Navidrome / Subsonic server from the Disc and download music to the SD card in the stock music library layout, so the stock player can play it offline.

> **Firmware:** verified on **stock firmware 2.73**. All Diskdrome versions are tested to work on stock 2.73 and install through `app.json` as a regular third-party app. Other firmware versions are not supported.

- Community / updates: **[fiiomods.t.me](https://t.me/fiiomods)**
- Downloads: **[Releases](../../releases)** (installer ZIP attached to each release)

## Screenshot

<p align="center">
  <img src="screenshots/diskdrome.jpg" width="360" alt="Diskdrome home screen on FiiO Snowsky Disc (stock firmware 2.73)">
</p>

## Features

- Browse **Albums**, **Artists**, **Playlists**, **Starred** and **Search** on a Navidrome / Subsonic server.
- Download **tracks, albums, playlists and artists** to the SD card.
- Files are saved directly into the stock player library layout:
  `/tmp/sdcard/<Artist>/<Album>/<NN - Title>.<ext>`
- Download queue with progress; existing files are skipped.
- Settings: server URL (local / global / auto), username, password, themes.
- Long-press **Download** actions on album / artist / playlist rows.
- Downloader-only: Diskdrome does not play audio itself; use the stock player for playback.
- One-time cleanup of legacy streaming caches (`cache/`, old queue state) and settings migration from the old `NavidromeDisc` data folder.
- No external runtime dependencies on the Disc: static app package with bundled fonts and the SDK hardware library.

## Install (stock firmware 2.73)

1. Download the latest `Diskdrome-<version>-installer.zip` from **Releases**.
2. Unpack the ZIP into the **root of the TF/SD card**. You should get:
   `apps/diskdrome/app.json` (with `diskdrome`, `icon.png`, fonts and libraries next to it).
3. On the Disc open **Files → apps/diskdrome/ → tap `app.json` → Install**.
4. Go back to the home screen, swipe to **Diskdrome** and open it.
5. Open **Settings**, enter your Navidrome server URL and credentials, test the connection, then browse and download.

To exit the app use the in-app **Exit** row or `long_press_exit`.

## Controls

- Tap to open items; swipe to scroll lists.
- **Long press** an album / artist / playlist row to download it; long press a download row to cancel or delete it.
- **Back** button (top-left) returns to the previous screen.
- Top-right button: on Home = **EXIT**, on an album = **Download Album**, on an artist = **Download All Albums**.
- **POWER** goes back, or exits from the home screen; long-press **POWER** also exits.

## Server notes

- Works with Navidrome and Subsonic-compatible APIs (`/rest/...`).
- **Auto** server mode tries the local URL first and falls back to the global URL.
- Downloads are written into `/tmp/sdcard` using sanitized artist / album / track names.
- Credentials are stored encrypted in `/tmp/sdcard/Diskdrome/config.enc` (device-bound AES-256-GCM).

## Build from source

Requirements:

- Linux with the bundled Snowsky Disc SDK cross toolchain (used automatically), or
- macOS / Linux with `clang` and `ld.lld` (used automatically when the SDK gcc wrapper cannot run).

```sh
git clone --depth 1 https://github.com/GoldMinerFangFish/snowsky_disc_third_party_application sdk
make SDK=sdk package installer VERSION=1.0.0
```

Outputs:

- `build/diskdrome` — MIPS32r2 hard-float executable
- `dist/apps/diskdrome/` — ready-to-install app directory
- `dist/Diskdrome-1.0.0-installer.zip` — installer ZIP attached to releases

GitHub Actions builds the app on every push and publishes the installer ZIP on `v*` tags.

## Project layout

```
src/            app source (UI, Subsonic client, HTTP, config, theme, drawing)
third_party/    stb headers and DejaVu fonts (with their licenses)
assets/         app.json and icon for the packaged app
scripts/        icon generator and link-time library stubs
.github/        CI workflow (build + release installer ZIP)
```

## License

**CC BY-NC-SA 4.0** — open source, non-commercial, share-alike.

You may use, study, modify and redistribute this project, but **you may not sell it or use it commercially**, and derivative works must be distributed under the same license with attribution. See [LICENSE](LICENSE).

Third-party components (DejaVu fonts, stb headers, Snowsky Disc SDK runtime library) remain under their own licenses; see `third_party/licenses/DejaVu.txt` and the SDK repository.

## Keywords

FiiO Snowsky Disc, Snowsky Disc, Snowsky, FiiO, Navidrome, Subsonic, offline downloader, music downloader, SD card library, stock firmware 2.73, third-party app, installer ZIP, MIPS32.

## Links

- Telegram: **[fiiomods.t.me](https://t.me/fiiomods)**
- Snowsky Disc third-party SDK: [GoldMinerFangFish/snowsky_disc_third_party_application](https://github.com/GoldMinerFangFish/snowsky_disc_third_party_application)
