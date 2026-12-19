<p align="center">
  <img src="docs/icon.png" width="112" alt="Discolator icon">
</p>

<h1 align="center">Discolator</h1>

<p align="center">
  <b>Fake game activity for Discord Quests.</b><br>
  Pick a game, press Start, and Discord believes you are playing it.
</p>

<p align="center">
  <a href="https://github.com/nc-gp/Discolator/releases/latest"><img src="https://img.shields.io/github/v/release/nc-gp/Discolator?style=flat-square" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011-0078D4?style=flat-square" alt="Windows 10 / 11">
  <a href="LICENSE.txt"><img src="https://img.shields.io/github/license/nc-gp/Discolator?style=flat-square" alt="MIT License"></a>
</p>

<p align="center">
  <a href="https://github.com/nc-gp/Discolator/releases/latest"><b>Download the latest release →</b></a>
</p>

## Screenshots

<p align="center">
  <img src="docs/screenshot.png" alt="Discolator main window" width="820">
</p>

| Settings | Add custom game |
| :---: | :---: |
| <img src="docs/screenshot-settings.png" alt="Settings dialog"> | <img src="docs/screenshot-custom-game.png" alt="Add custom game dialog"> |

## Features

- Game list pulled directly from Discord's detectable applications API
- Search and start any game in the list — no installation required
- Add **custom games** — any name and executable path, even if Discord doesn't list it; optionally the exe path can already include the game folder
- Optional **Steam AppID + manifest** support: places the fake exe in the right Steam library (all libraries listed in `libraryfolders.vdf` are searched) and writes an `appmanifest_<id>.acf` while the session runs
- Automatically deletes the fake game executables when a session stops, including Steam files it created
- Recognizes and cleans up leftovers from a crash or logoff on the next start
- Auto-stop after a preset duration (15 min to 8 hours) or a custom time
- Minimize to the system tray; optional **Start with Windows** (launches minimized)
- Optional hiding of the taskbar button (experimental)
- Portable — no installer, all data lives next to the executable
- Native Windows UI (Dear ImGui + Direct3D 11) with a two-column library/running layout, settings and custom-game dialogs, and tray integration

## Requirements

- Windows 10 or 11 (x64)
- The **Discord desktop app** running (the browser version cannot detect games)
- An internet connection to download or refresh the game list

## Usage

1. Download the latest [release](https://github.com/nc-gp/Discolator/releases/latest).
2. Put `Discolator.exe` in a writable folder (for example `Documents\Discolator`) and run it. No installer needed — do not use `Program Files`, because settings are stored next to the exe.
3. Wait for the game list to load (open Settings to press **Download fresh list** if needed), then search for a game.
4. If a game is missing, click the **+** button next to the search field and enter its name and exe path (plus the Steam AppID if the quest checks Steam). If the exe path must already start with the game folder (for example `GameFolder\game.exe`), enable **Exe path includes the game folder**.
5. Select a game and press **Start simulating selected** (or click its play button / double-click it). Keep Discord running; after a few seconds it should show the game as your activity.
6. Press **Stop all** or wait for the auto-stop timer when you are done.

**Auto-stop after** is available directly in the main window. The rest of the settings — **Delete fake exe when game stops**, **Clean folder**, **Hide taskbar button**, **Start with Windows**, **Reload list** and **Download fresh list** — are in the Settings dialog opened with the gear button.

## How it works

The game list comes from Discord's own endpoint
(`https://discord.com/api/v9/applications/detectable`) and is cached locally.
When you start a session, Discolator creates `games/<Game Name>/<game>.exe` — a
hardlink to a master copy of the app that runs in a tiny stub mode — and launches
it with the executable path Discord expects for that game. Discord detects the
process and reports the game as running. When the session ends, the stub is
terminated and (optionally) its folder is deleted.

Games with a Steam AppID use a Steam library instead: the stub is created under
`steamapps\common\<Game Name>` and a matching `appmanifest_<id>.acf` is written for
as long as the session runs. Every library listed in `libraryfolders.vdf` is
considered; Discolator prefers the library that already has its leftover or the
game's existing manifest (so it never creates a duplicate manifest in another
library), otherwise it uses the first library where the target path is free. Only
files created by Discolator are removed on stop, so a real installation is never
touched.

## Files and data

Discolator is portable: everything is stored next to `Discolator.exe`.

| Path | Purpose |
| --- | --- |
| `config.json` | UI settings (auto-stop, delete on stop, hide taskbar) |
| `custom_games.json` | Games you added with **Add custom game** (including optional Steam AppIDs/manifests and `exe_includes_folder`) |
| `detectable_cache.json` | Cached game list from Discord's API |
| `games/` | Generated game folders and stub executables (`_stub/` holds the master copy) |

**Start with Windows** is the only setting stored elsewhere: it writes a per-user
value to `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

## Building from source

Requirements: **Visual Studio 2022** with the *Desktop development with C++* workload.

```powershell
git clone https://github.com/nc-gp/Discolator.git
cd Discolator
msbuild Discolator.sln /p:Configuration=Release /p:Platform=x64
```

Run the command from a *Developer PowerShell for VS 2022* (so `msbuild` is on the
PATH). The output is `x64\Release\Discolator.exe`.

Dear ImGui and nlohmann/json are vendored under `libs/`, so there is nothing else
to install. A Direct3D 11 device is required; the app falls back to the WARP
software renderer when no GPU is available.

## FAQ

**The game doesn't appear on my Discord profile.**
Make sure the Discord *desktop* app is running (not the browser version), start the
game from Discolator, and give it 5–10 seconds. Auto-stop has a built-in
6-second grace period for exactly this reason.

**Why does auto-stop run slightly longer than the selected time?**
The session stops at the chosen duration plus 6 seconds, so Discord has time to
detect the game before the process disappears.

**I added a custom game, but the quest still doesn't complete.**
For Steam quests, make sure the Steam AppID is correct and Steam is installed, then
refresh Discord with <kbd>Ctrl</kbd>+<kbd>R</kbd>. The custom exe path must match the
name Discord expects for the game — enable **Exe path includes the game folder** if
the path already starts with the folder name.

**Does it work if I put Discolator in Program Files?**
No. The app writes `config.json`, the game list cache and the `games/` folder next
to the executable, so it needs a writable directory (for example `Documents` or
`Desktop`).

**SmartScreen or my antivirus warns about the executable.**
The app is an unsigned hobby build, and the fake game stubs are copies of the
executable, which can look suspicious to security software. If you prefer, build
from source using the instructions above.

**Is this against Discord's Terms of Service?**
Possibly. Discolator is not affiliated with or endorsed by Discord, and using it to
farm quest rewards may violate Discord's Terms of Service. Use at your own risk.

## Contributing

Issues and pull requests are welcome — see the [Issues](https://github.com/nc-gp/Discolator/issues)
page. Please keep changes consistent with the existing code style and test them on
Windows before opening a PR.

## License

[MIT](LICENSE.txt)
