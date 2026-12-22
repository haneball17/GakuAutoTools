# Setup, Build, and Deployment

[← Back to README](../README.md) | **English** | [简体中文](setup.zh-CN.md) | [日本語](setup.ja.md)

## 1. Requirements

- **OS**: Windows 10 or Windows 11 (x64)
- **Game Host**: `gakumas.exe` with `GakuLoader` (`version.dll`, ABI v1)
- **Python**: Python 3.10+ (standard library only; `numpy`, `Pillow`, and `cv2` are optional accelerators)
- **Build Toolchain** *(only needed when building `GakuAutoTools.dll` from source)*: Visual Studio 2022+ (`v143` or `v145` MSVC x64 toolset) + Windows 10/11 SDK

---

## 2. Build & Deploy Native DLL

```powershell
# Compile Release x64 DLL + run contract parity checks + run C++ host tests
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target All

# Deploy compiled GakuAutoTools.dll to your game's GakuLoader\plugins folder
# (auto-detects GAKU_LOADER_PLUGINS / GAKU_GAME_ROOT / standard paths, or pass -DeployDir explicitly)
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Runtime -Deploy
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Target Runtime -Deploy -DeployDir "<path-to-game>\GakuLoader\plugins"
```

When `-Target All` or `-Target Tests` runs standalone without sibling checkouts (`GakuLoader`, `GakuMotion`, `ScreenshotManager`), `tools/check_contract_headers.ps1` cleanly skips missing sibling directories while validating DLL exports (`GakuPlugin_Query`, `GakuPlugin_QueryMetadata`).

For acceptance, check out the three SDK repositories at the revisions in
[Windows validation](../.github/workflows/windows-validation.yml). The Loader
headers target version 1.2.0. Require all 15 headers and zero skipped groups.

```powershell
.\tools\check_contract_headers.ps1 -RequireAll `
    -LoaderIncludeRoot contracts/loader/include `
    -MotionIncludeRoot contracts/motion/include `
    -ScreenshotIncludeRoot contracts/screenshot/include
```

---

## 3. Native Plugin Configuration

Optional native config file: `<game>\GakuLoader\Configs\gaku.autotools\config.json`

```json
{
  "port": 17170,
  "token": "",
  "enableVirtualInput": true,
  "enableUiProbe": true,
  "keepBottomOnStartup": false,
  "muteOnStartup": false
}
```

- The HTTP server always enforces loopback binding (`127.0.0.1`).
- Environment variables `GAKU_AUTOTOOLS_PORT` and `GAKU_AUTOTOOLS_TOKEN` override `config.json`.

---

## 4. Python & MCP Client Environment Variables

| Variable | Purpose |
|---|---|
| `GAKU_AUTOTOOLS_URL` | Override full base URL (default `http://127.0.0.1:17170`) |
| `GAKU_AUTOTOOLS_PORT` | Override port used by both DLL and Python client |
| `GAKU_AUTOTOOLS_TOKEN` | Optional `X-Gaku-Token` auth header |
| `GAKU_AUTOTOOLS_KEEP_BOTTOM` | `1`/`true` keeps Unity, debug console, and F1 panel at `HWND_BOTTOM` on startup without stealing focus |
| `GAKU_AUTOTOOLS_MUTE` | `1`/`true` mutes `gakumas.exe` and child WASAPI audio sessions on startup |
| `GAKU_GAME_ROOT` | Explicit game folder containing `gakumas.exe` / `GakuLoader` |
| `GAKU_LOADER_ROOT` | Explicit `GakuLoader` folder |
| `GAKU_LOADER_PLUGINS` | Explicit `GakuLoader/plugins` folder for `-Deploy` |
| `GAKU_LOADER_INI` | Explicit path to `gakuloader.ini` |
| `GAKU_LOADER_LOG` | Explicit path to `gakuloader.log` |
| `GAKU_LAUNCHER_PATH` | Explicit path to game launcher shortcut (`.lnk`) or `gakumas.exe` |
| `GAKU_AUTOTOOLS_CAPTURES` | Override default capture output directory (`./captures`) |
| `GAKU_FLOWS_DIR` | Additional directory scanned for `*.flow.json` files |
| `GAKU_AGENTS_DIR` | Workspace `.agents` directory used for flow & skill discovery |
| `GAKU_AUTOTOOLS_PYTHON` | Override path to `GakuAutoTools/python` for standalone Skill wrappers |

### MCP Client Snippets

See [mcp_config.example.json](../mcp_config.example.json). For Antigravity (`~/.gemini/config/mcp_config.json`) or Cursor (`~/.cursor/mcp.json`):

```json
{
  "mcpServers": {
    "gaku-autotools": {
      "command": "python",
      "args": ["<path-to-GakuAutoTools>/python/gaku_mcp_server.py"],
      "env": {
        "GAKU_AUTOTOOLS_PORT": "17170",
        "GAKU_GAME_ROOT": "<optional-path-to-gakumas>"
      }
    }
  }
}
```

### Installing Starter Agent Skills (Antigravity)

Copy [`skills/`](../skills/) (`gakumas-title-to-home` and `gakumas-dance-room-repro`) into your workspace `.agents/skills/` directory so Antigravity discovers them automatically.

### Optional Cold-Boot Launchers (Mod-Directory)

To let an agent start the game automatically from an offline state (`game_not_running`) through login/modals to task completion:

1. Install any optional third-party DMM-bypass launcher of your choice from [Gaku-Mod-Tools/Mod-Directory](https://github.com/Gaku-Mod-Tools/Mod-Directory) (for example [`Gakumas_Launcher`](https://github.com/a4nqi3n/Gakumas_Launcher) or [`gakumas-launcher`](https://github.com/i0rph/gakumas-launcher)). GakuAutoTools does not bundle or manage launcher credentials or binaries.
2. Point `GAKU_LAUNCHER_PATH` in your MCP `env` (or place a `gakumas (bypass DMM).lnk` shortcut inside `GAKU_GAME_ROOT`, or pass `target_path` directly to `gaku_launch_game`).
3. On `gaku_launch_game`, GakuAutoTools can optionally switch `gakuloader.ini` profiles (`debug` vs `hiro`), clears any corrupted Unity `Screenmanager` landscape registry dimensions before start, launches detached, and polls `/health` until online — ready to chain directly into `gaku_flow_run(flow="title_to_home")` and downstream workflows, followed by `gaku_stop_game` when done.

---

## 5. `hiro-gakumas-hero` Integration

```powershell
$env:HIRO_DEVICE = "gaku"
$env:HIRO_RUNTIME = "own"
# Keep original Japanese UI intact when running hiro:
python python\probe_m0.py profile hiro
```

To re-enable `GakuLocalify.dll` for local debugging later:

```powershell
python python\probe_m0.py profile debug
```

---

## 6. Verification & Troubleshooting

```powershell
# Offline & online environment check (never taps UI)
python python\doctor.py
python python\doctor.py --json

# Run full zero-dependency Python test suite
python -m unittest discover -s python -p "test_*.py" -v
```

Common issues:
- **`game_not_running` / connection refused on `127.0.0.1:17170`**: Confirm `version.dll` (`GakuLoader`), `GakuAutoTools.dll`, and `GakuAutoTools.dll = true` inside `[plugins]` of `gakuloader.ini`.
- **HTTP `503` on `/ui/snapshot` or `/call`**: Unity main thread was busy during scene loading. `ui_snapshot` and `wait_for` retry automatically; timed-out native main-thread tasks are atomically cancelled via `MainThreadTaskPhase`.
- **Corrupted Unity window orientation/size across crashes**: `GakuAutoToolsClient.launch_game` automatically cleans abnormal Unity `Screenmanager Resolution Width/Height` (`width > height`) registry keys before launch.
