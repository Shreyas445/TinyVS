# Tiny VS

<p align="center">
  <img src="resources/tinyvs.svg" alt="Tiny VS logo, a dog wearing a banana peel" width="112" height="112">
</p>

Tiny VS is a lightweight native code editor for Windows and Linux. It is written in C++17 and brings a file explorer, split editors, workspace search, and an integrated terminal into one desktop app.

## Features

- **Workspace navigation** with a file explorer, recent folders, quick open, breadcrumbs, and search across files.
- **Code editing** with syntax highlighting, multiple cursors, find and replace, code folding, independent split views, and horizontal scrolling for long lines.
- **Customizable layout** with a minimap, light and dark themes, and icon tooltips. **View → Tiny VS Size** scales the workbench independently of the editor font setting.
- **Integrated tools** with a native terminal, compiler diagnostics, image tabs, and Markdown preview.
- **Optional AI assistant** with streaming responses from supported cloud providers and local Ollama. The assistant opens on demand from the workbench.

## Build from source

```sh
git clone https://github.com/Shreyas445/TinyVS.git
cd TinyVS
```

### Windows

Use MinGW-w64 with a C++17-capable `g++`. Install `windres` with the toolchain to embed the Windows icon and DPI manifest. Build and launch from PowerShell.

```powershell
.\build.bat
.\dist\tinyvs.exe
```

The build produces `dist/tinyvs.exe` and the `dist/tvs.cmd` launcher. To open the current folder directly, run `dist\tvs.cmd .` or `tvs .` if the launcher is on `PATH`.

### Linux

These commands install the build tools and X11 headers on Debian-based distributions, then build and launch Tiny VS.

```sh
sudo apt install g++ make libx11-dev
make
./dist/tinyvs .
```

Tiny VS uses X11 on Linux. Pass a file or directory path on the command line, or enter a directory path from **Open Folder**. The optional AI assistant uses `curl` on Linux. Run `make deb` to package a Debian installer.

## Windows installer

After running `build.bat`, compile [the installer script](installer/tinyvs_inno7.iss) in Inno Setup 7 or run:

```powershell
ISCC.exe installer\tinyvs_inno7.iss
```

The installer is written to `installer/Output/`. Running a newer setup updates the existing installation and preserves local settings, recent folders, and saved file history. For a new release, pass `/DMyAppVersion=1.0.1` to `ISCC.exe` or update the default version in the script. Keep `MyAppGuid` and the architecture install mode consistent across releases.

## Shortcuts

| Action | Shortcut |
| --- | --- |
| Command palette | `Ctrl+Shift+P` or `F1` |
| Quick open a file | `Ctrl+P` |
| Open a folder | `Ctrl+K`, then `Ctrl+O` |
| Open a recent folder | `Ctrl+Shift+O` |
| Find or replace in the editor | `Ctrl+F` or `Ctrl+H` |
| Search the workspace | `Ctrl+Shift+F` |
| Increase, decrease, or reset editor font size | `Ctrl++`, `Ctrl+-`, `Ctrl+0` |
| Scroll code horizontally | `Shift+wheel`, horizontal wheel, or the bottom scrollbar |
| Split the editor | `Ctrl+\` |
| Toggle the terminal panel | `Ctrl+J` |
| Open a Markdown preview | `Ctrl+Shift+V` |

## Local data and AI requests

Tiny VS stores settings, recent folders, and saved file history in `%APPDATA%\TinyVS` on Windows and `~/.config/tinyvs` on Linux. If configured, AI credentials are stored in `agent_keys.cfg` in the same directory as plain text.

Sending an AI message sends the prompt, recent conversation context, and an excerpt of the active file, when available, to the selected provider. Choose local Ollama to send those requests to the local Ollama endpoint.

## Project structure

| Path | Purpose |
| --- | --- |
| [`src/piecetree.cpp`](src/piecetree.cpp) | Document storage, editing, and memory mapping for large files |
| [`src/renderer.cpp`](src/renderer.cpp) | Software rendering, glyph caching, and dirty-region updates |
| [`src/workbench.cpp`](src/workbench.cpp) | Editor layout, menus, commands, and input handling |
| [`src/platform_win32.cpp`](src/platform_win32.cpp) and [`src/platform_linux.cpp`](src/platform_linux.cpp) | Native Windows and X11 backends |
| [`resources/`](resources/) | App icon, generated icon assets, and Windows resources |
| [`installer/`](installer/) | Windows and Debian packaging |

The vector icon source is [resources/tinyvs.svg](resources/tinyvs.svg). Run `python tools/gen_icon.py` with Pillow and PyQt6 only when regenerating the icon assets. Regular builds use the included assets.

## License

Tiny VS is released under the [MIT License](LICENSE).
