# orbis-ounce

Reusable **PS4 (Orbis) → Switch 2 (Ounce)** static-recompilation runtime, Vulkan/PM4 renderer, live tuning menu, and build toolchain.

> **Disclaimer:** This repository contains **no** proprietary game files, firmware, SDK binaries, or cryptographic keys. You must provide your own legally dumped assets and toolchain inputs.

## Overview

`orbis-ounce` provides the game-agnostic foundation extracted for bringing statically recompiled PlayStation 4 (Orbis / x86-64 → AArch64) titles to Nintendo Switch 2 (Horizon OS / Ounce):

- **HLE Runtime (`runtime/switch/`)** — Horizon OS implementation of common Orbis libraries: threads, mutexes/condvars/semaphores, event queues, memory/heap management, audio, `sceVideoOut`, savedata, crash reporting, overlay hooks, and centralized SD path configuration (`runtime/switch/source/o2o_config.h`).
- **Bare / Host Shims (`runtime/bare/`)** — Minimal host-side shims and the GPL-3.0 `ooz` (Kraken) decompressor.
- **Live Tuning Menu (`runtime/tune_menu/`)** — Generic in-game overlay menu core and bridge. Each game registers its own settings table, presets, and persistence rules.
- **Vulkan / PM4 Renderer (`renderer/base133/`)** — PM4 command processor, Vulkan backend, shader recompiler integration, texture/buffer caches, Orbis micro-tiling, FPS/resolution HUD (`t8_fps_hud.h`), and tune menu overlay (`t4660_tune_overlay.h`).
- **Toolchain & Testing (`tools/`, `scripts/`)** — PS4 ELF/NID/import utilities, ISA auditing (`audit_isa.py`), NRO validation (`check_nro.py`, `gate_nro.py`), FTP deployment helper (`tools/sw2_ftp`), and automated test/benchmark harnesses (`tools/banco/`).
- **Build Composition (`build/noncorpus/`)** — Configuration, archive, verification, and link composition scripts.
- **Third-Party (`third_party/`)** — Vendored shader/Vulkan dependencies (each retains its original license).

## Repository Layout

```text
orbis-ounce/
├── build/noncorpus/      # Build configuration, archive checks, and composition
├── renderer/base133/     # Vulkan/PM4 backend, caches, HUD, and overlay
├── runtime/
│   ├── bare/             # Bare/host shims and ooz (Kraken) decompressor
│   ├── switch/           # Switch 2 (Horizon OS) Orbis HLE runtime & o2o_config.h
│   └── tune_menu/        # Generic live tuning menu core & bridge
├── scripts/              # Build, assembly, NRO check, and upload scripts
├── third_party/          # Third-party dependencies
└── tools/                # ELF/NID tools, ISA audit, FTP CLI, test harness
```

## Game Integration

Game-specific code is kept **out** of `orbis-ounce` and lives in separate per-game repositories (for example, `orbis-ounce-mele`), which consume `orbis-ounce` as a dependency (e.g. a Git submodule).

Typical game-repo contents:
- Weak-callback overrides (e.g. `o2o_replace_texture_in_place` for runtime texture swaps, system language hooks, game settings tables).
- Game-specific runtime wraps and engine patches.
- Per-game binary patches, manifests, icons, and NACP metadata.

### SD Path Configuration

All runtime SD paths are centralized in `runtime/switch/source/o2o_config.h` and can be overridden at compile time:
- `O2O_DATA_ROOT`
- `O2O_HOST_ROOT` / `O2O_HOST_ROOT_NO_SLASH`
- `O2O_RUNS_DIR` / `O2O_RUNS_PREFIX`
- `O2O_CACHE_DIR` / `O2O_CACHE_PREFIX`

## Environment Variables

Deployment and helper tools avoid hardcoded machine-specific addresses or paths. Configure them via environment variables or CLI flags:

| Variable | Used by | Purpose |
| --- | --- | --- |
| `SWITCH_IP` | `scripts/nxlink_run.sh` | Default target Switch IP for `nxlink` |
| `SW2_FTP_HOST` | `tools/sw2_ftp`, `tools/banco/ciclo.py` | Default Switch FTP host |
| `SW2_FTP_PORT` | `tools/sw2_ftp` | Default Switch FTP port (default: `5000`) |
| `SW2_FTP_TIMEOUT` | `tools/sw2_ftp` | FTP timeout in seconds (default: `15`) |
| `PYTHON` | `scripts/assemble-lift.ps1`, `scripts/build-runtime.ps1` | Optional Python executable override |
| `O2O_VERIFY_REPORT` | `tools/check_build_inputs.py` | Optional path to verification report file |
| `GIT_TOKEN_FILE` | `tools/git_push.py` | Optional path to Git token file (default: `token.txt`) |

## Status & Roadmap

- [x] Initial clean extraction of generic runtime, renderer, menu core, and tooling.
- [x] SD paths centralized behind `runtime/switch/source/o2o_config.h`.
- [x] Runtime texture replacement decoupled behind weak callback `o2o_replace_texture_in_place`.
- [x] Phase 3: decoupled `tune_menu_bridge.cpp` (`o2o_tune_get_game_hooks()`) and `liverpool.cpp` occlusion hook behind weak interfaces; removed unused UE3 trace files.
- [x] Phase 4: moved per-game ELF binary patches out of `build/noncorpus/compose.py` into declarative `--patches` manifests (`O2O_COMPOSE_PATCHES`).

## License

Licensed under **GPL-3.0** — see [LICENSE](LICENSE). Third-party components retain their respective original licenses.
