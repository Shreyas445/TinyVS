# Tiny VS

<p align="center">
  <img src="resources/tinyvs.svg" alt="Tiny VS logo, a retro CRT television" width="112" height="112">
</p>

Tiny VS is an ultra-lightweight, open-source native code editor for Windows, Linux, and Raspberry Pi. Written in pure C++17 with zero Electron or Chromium overhead, it delivers a familiar VS Code-style workbench at ~13–15 MB RAM and 0.00% idle CPU.

## Features

- **Workspace navigation & Git Source Control** with a file explorer, crisp SDF file/folder icons, recent folders, quick open, breadcrumbs, workspace search, and built-in Git status (`M`/`U`/`A`/`D` badges, staging/unstaging, commits, and branch switching).
- **Fast native code editing** backed by a memory-mapped Piece Tree buffer with syntax highlighting, multiple cursors, find and replace, code folding, independent split views, and horizontal scrolling for long lines.
- **OpenVSX Extensions & Themes (Safe Mode)** with a VS Code-style Extension Details/README tab, mandatory **I Trust This Publisher** confirmation, SHA-256 verification, and zero-RAM native color theme & snippet loading (no untrusted JavaScript runtime).
- **Customizable layout** with a minimap, built-in and Marketplace themes, icon tooltips, and independent **View → Tiny VS Size** workbench scaling.
- **Integrated tools** with a native ConPTY/POSIX terminal, compiler diagnostics, image viewer tabs, and Markdown preview.
- **AI Assistant & Native CLI Agent Prettier**:
  - Streaming BYOK API chat for Gemini, NVIDIA NIM, OpenAI, OpenRouter, xAI Grok, Groq, and local Ollama.
  - Built-in **Pretty CLI** view (`Pretty` button) for **Codex**, **Gemini CLI**, **Claude Code**, **Aider**, **OpenCode**, and custom CLIs with official OAuth sign-in, structured action cards, and live interactive TUI switching.
- **Security-hardened & on-demand updates (v1.2.0)**: hardened URL/process/VSIX/image/regex handling and zero-background **Help → Check for Updates...** against GitHub Releases.

## Build from source

```sh
git clone https://github.com/Shreyas445/TinyVS.git
cd TinyVS
```

### Windows

Use MinGW-w64 with a C++17-capable `g++` and `windres`. Build and launch from PowerShell:

```powershell
.\build.bat
.\dist\tinyvs.exe
```

The build generates the transparent Retro CRT TV icon (`resources/tinyvs.ico`), compiles `dist/tinyvs.exe`, and creates the `dist/tvs.cmd` CLI launcher. To open the current folder directly, run `dist\tvs.cmd .` or `tvs .` once on `PATH`.

### Linux & Raspberry Pi

Install the build tools and X11 headers on Debian/Ubuntu/Raspberry Pi OS, then build and launch Tiny VS:

```sh
sudo apt install g++ make libx11-dev
make
./dist/tinyvs .
```

Tiny VS uses X11 on Linux. Pass a file or directory path on the command line, or enter a directory path from **Open Folder**. HTTPS requests (OpenVSX, AI APIs, update checks) use `curl` on Linux. Run `make deb` to package a `.deb` installer via [installer/build_deb.sh](installer/build_deb.sh).

## Windows installer (Inno Setup 7)

After running `.\build.bat`, build the compressed Windows installer with:

```powershell
.\installer\build_installer.bat
```

Or open [installer/tinyvs_inno7.iss](installer/tinyvs_inno7.iss) directly in Inno Setup 7 Compiler and press `Ctrl+F9`.

The installer is written to `installer/Output/TinyVS-Setup-1.2.0.exe`. Running a newer setup automatically upgrades the existing installation in-place (preserving settings, extensions, recent folders, and saved file history) without creating duplicate entries in Windows Apps & Features. Silent upgrades are supported via:

```powershell
TinyVS-Setup-1.2.0.exe /SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS
```

Keep `MyAppGuid` (`8D4F92A1-6C3E-4B19-9E71-52F0A8C31D07`) and `ArchitecturesInstallIn64BitMode` unchanged across releases.

## Shortcuts

| Action | Shortcut |
| --- | --- |
| Command palette | `Ctrl+Shift+P` or `F1` |
| Quick open a file | `Ctrl+P` |
| Open a folder | `Ctrl+K`, then `Ctrl+O` |
| Open a recent folder | `Ctrl+Shift+O` |
| Find or replace in the editor | `Ctrl+F` or `Ctrl+H` |
| Search the workspace | `Ctrl+Shift+F` |
| Source Control (Git) | `Ctrl+Shift+G` |
| Extensions & Themes | `Ctrl+Shift+X` |
| Increase, decrease, or reset editor font size | `Ctrl++`, `Ctrl+-`, `Ctrl+0` |
| Scroll code horizontally | `Shift+wheel`, horizontal wheel, or the bottom scrollbar |
| Split the editor | `Ctrl+\` |
| Toggle the terminal panel | `Ctrl+J` |
| Toggle the AI Agent / CLI Prettier panel | `Ctrl+Alt+B` |
| Open a Markdown preview | `Ctrl+Shift+V` |

## Local data and privacy

Tiny VS stores settings, recent folders, extensions, and timeline snapshots in `%APPDATA%\TinyVS` on Windows and `~/.config/tinyvs` on Linux. If configured, AI API keys are stored in `agent_keys.cfg` in that directory (with `0600` permissions on Linux).

Tiny VS performs zero background telemetry or polling. Network requests happen only when you explicitly send an AI prompt, browse/install from OpenVSX, or click **Help → Check for Updates...**.

## Project structure

| Path | Purpose |
| --- | --- |
| [`src/piecetree.cpp`](src/piecetree.cpp) | Memory-mapped Piece Tree document storage, editing, and bounded regex search |
| [`src/renderer.cpp`](src/renderer.cpp) | Software rendering, glyph caching, and dirty-cell updates |
| [`src/icons.cpp`](src/icons.cpp) & [`src/tv_logo_render.h`](src/tv_logo_render.h) | Supersampled SDF file/folder icons and transparent Retro CRT TV logo |
| [`src/workbench.cpp`](src/workbench.cpp) | Editor layout, menus, commands, Source Control, and panels |
| [`src/extensions.cpp`](src/extensions.cpp) | Hardened OpenVSX client, SHA-256 verifier, ZIP/VSIX extractor, and native themes/snippets |
| [`src/agent.cpp`](src/agent.cpp) & [`src/cli_agent.cpp`](src/cli_agent.cpp) | Streaming BYOK AI chat and Codex/Gemini/Claude CLI Prettier |
| [`src/workspace.cpp`](src/workspace.cpp) & [`src/terminal.cpp`](src/terminal.cpp) | Workspace tree, Git status/actions, and native ConPTY/POSIX terminal |
| [`src/platform_win32.cpp`](src/platform_win32.cpp) & [`src/platform_linux.cpp`](src/platform_linux.cpp) | Native Win32 and X11 platform backends |
| [`resources/`](resources/) & [`tools/`](tools/) | Retro CRT TV SVG/ICO assets, Windows resources, and icon generator (`tools/gen_tv_icon.cpp`) |
| [`installer/`](installer/) | Windows Inno Setup 7 (`tinyvs_inno7.iss`, `build_installer.bat`) and Linux `.deb` (`build_deb.sh`) scripts |

## License

Tiny VS is released under the [MIT License](LICENSE).
