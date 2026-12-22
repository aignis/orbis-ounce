# orbis-ounce

Reusable **PS4 (Orbis) → Switch 2 (Ounce)** static-recompilation runtime, Vulkan/PM4 renderer, live tuning menu, build toolchain, and generic Game-to-NRO wizard.

> **Disclaimer:** This repository contains **no** proprietary game files, firmware, SDK binaries, game screenshots, or cryptographic keys. You must provide your own legally dumped game assets and toolchain inputs.

## Supported Titles

| Game | Repository | Title ID | Status |
| --- | --- | --- | --- |
| **Mass Effect 1** (Legendary Edition) | [orbis-ounce-mele](https://github.com/aignis/orbis-ounce-mele) | `CUSA19500` (v1.00) | Playable (60 FPS target, docked/handheld) |

Want to bring up another PS4 title? See [Integrating a New Game](#integrating-a-new-game).

## Architecture & Repository Layout

```text
orbis-ounce/
├── build/
│   ├── build_nro.py          # Parameterized NRO build & seal orchestrator
│   └── noncorpus/            # Config, archive verification & compose.py (--patches)
├── renderer/base133/         # Vulkan/PM4 backend, shader recompiler, caches, HUD & overlay
├── runtime/
│   ├── bare/                 # Bare/host shims and GPL-3.0 ooz (Kraken) decompressor
│   ├── switch/               # Switch 2 (Horizon OS) Orbis HLE runtime & o2o_config.h
│   └── tune_menu/            # Generic live tuning menu core, bridge & o2o_tune_hooks.h
├── scripts/                  # Build, assembly, libgcc patching & check_nro.py
├── third_party/              # Vendored shader/Vulkan dependencies (original licenses)
└── tools/
    ├── o2o_wizard.py         # Generic Draft B single-view Windows GUI & CLI wizard
    ├── sw2_ftp               # Switch 2 FTP upload/download helper (upload-only safety)
    └── banco/                # Automated test & benchmark harnesses
```

## Generic Game-to-NRO Wizard

[`tools/o2o_wizard.py`](tools/o2o_wizard.py) is a **100% game-agnostic** single-view Windows GUI (`tkinter`/`ttk`, zero mandatory third-party dependencies; optional `Pillow` for live logo preview) with headless `--cli` and `--check-only` modes.

Given any game's `build-config.json`, it runs a 5-step checklist:
1. Validate dump folder and locate the game's executable (`.elf` / `eboot.bin`).
2. Extract and preview the 256×256 game icon from the user's dump.
3. Detect toolchain (`devkitA64`, `elf2nro`, `nacptool`, `PS4Recomp` on Windows or WSL).
4. Generate `.nacp` metadata using the game repo's `title`, `author`, and `VERSION`.
5. Prepare the NRO packaging plan and print exact SD card copy instructions from the profile.

```bash
# GUI mode (Windows)
python tools/o2o_wizard.py --config path/to/games/<game>/build-config.json

# Headless validation
python tools/o2o_wizard.py --config path/to/games/<game>/build-config.json --dump /path/to/dump --check-only
```

## Integrating a New Game

Game-specific code lives in a separate repository that includes `orbis-ounce` as a Git submodule (`deps/orbis-ounce`). Only **four** integration points are needed:

1. **SD path configuration** — override compile-time macros in `runtime/switch/source/o2o_config.h` (`O2O_DATA_ROOT`, `O2O_HOST_ROOT`, `O2O_RUNS_DIR`, `O2O_CACHE_DIR`).
2. **Runtime texture hooks** — implement the weak callback `o2o_replace_texture_in_place(guest_px, w, h, mip0_bytes)` to swap UI/button textures in memory without modifying game files.
3. **Live Tune Menu hooks** — implement `o2o_tune_get_game_hooks()` from [`runtime/tune_menu/o2o_tune_hooks.h`](runtime/tune_menu/o2o_tune_hooks.h) to register game settings, presets, localization, and hot-write queues.
4. **Declarative ELF patches & profile** — provide `build-config.json` and a patch manifest JSON passed to `build/noncorpus/compose.py --patches <manifest.json>`.

## Environment Variables

Helper scripts avoid hardcoded LAN IPs and personal paths:

| Variable | Used by | Purpose |
| --- | --- | --- |
| `SWITCH_IP` | `scripts/nxlink_run.sh` | Default Switch IP for `nxlink` |
| `SW2_FTP_HOST` | `tools/sw2_ftp`, `tools/banco/ciclo.py` | Default Switch FTP host |
| `SW2_FTP_PORT` | `tools/sw2_ftp` | Default Switch FTP port (default: `5000`) |
| `SW2_FTP_TIMEOUT` | `tools/sw2_ftp` | FTP timeout in seconds (default: `15`) |
| `PYTHON` | `scripts/assemble-lift.ps1`, `scripts/build-runtime.ps1` | Optional Python executable override |
| `O2O_COMPOSE_PATCHES` | `build/noncorpus/compose.py` | Default path to per-game patch manifest JSON |
| `O2O_VERIFY_REPORT` | `tools/check_build_inputs.py` | Optional verification report path |
| `GIT_TOKEN_FILE` | `tools/git_push.py` | Optional Git token file path (default: `token.txt`) |

## Reporting Bugs & Logs

When opening an issue, please include:
- **Repository commit SHA** (`git rev-parse HEAD`) and submodule SHA (`git submodule status`).
- **Build & NRO validation output** from `scripts/check_nro.py`.
- **Console runtime logs** from the game's SD runs directory (e.g. `sdmc:/<game>/runs/<build_id>/<run_id>/`), especially telemetry logs and the last lines before any crash or hang.
- **Exact reproduction steps**, docked vs handheld mode, and any non-default settings or environment variables.

> **Never attach** game dumps, `eboot.bin` / `.elf` executables, lifted `corpus` `.o` files, save data, or cryptographic keys to issues or pull requests.

## Contributing

1. Keep `orbis-ounce` **100% game-agnostic** — game-specific wrappers, settings tables, icons, and binary patches belong in per-game repositories.
2. Never commit proprietary game assets, firmware, keys, LAN IPs (`192.168.x.x`), or personal filesystem paths.
3. Keep changes small and verifiable; run host syntax checks (`g++ -std=c++20 -Wall -Wextra -fsyntax-only`) or `py_compile` for touched files before opening a PR.
4. For engine-specific hooks inside shared code, use `__attribute__((weak))` callbacks with safe no-op fallbacks.

## Status & Roadmap

- [x] Initial clean extraction of generic runtime, renderer, menu core, and tooling.
- [x] SD paths centralized behind `runtime/switch/source/o2o_config.h`.
- [x] Runtime texture replacement decoupled behind weak callback `o2o_replace_texture_in_place`.
- [x] Phase 3: decoupled `tune_menu_bridge.cpp` (`o2o_tune_get_game_hooks()`) and `liverpool.cpp` occlusion hook behind weak interfaces; removed unused UE3 trace files.
- [x] Phase 4: moved per-game ELF binary patches out of `build/noncorpus/compose.py` into declarative `--patches` manifests.
- [x] Generic single-view Windows GUI & CLI wizard (`tools/o2o_wizard.py`).
- [ ] Direct end-to-end `corpus` + `build_nro.py` execution inside `o2o_wizard.py`.
- [ ] Optional English/Spanish UI toggle in `o2o_wizard.py`.

## License

Licensed under **GPL-3.0** — see [LICENSE](LICENSE). Third-party components retain their respective original licenses.
