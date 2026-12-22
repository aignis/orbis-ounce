<div align="center">

# ⚡ orbis-ounce

**Reusable PS4 (Orbis) → Switch 2 (Ounce) static-recompilation runtime, Vulkan/PM4 renderer, live tuning menu & Game-to-NRO wizard.**

<p>
  <img src="https://img.shields.io/badge/Source-PS4%20(Orbis)-003791?style=for-the-badge&logo=playstation&logoColor=white" alt="PS4 Orbis">
  <img src="https://img.shields.io/badge/Target-Switch%202%20(Ounce)-E60012?style=for-the-badge&logo=nintendo-switch&logoColor=white" alt="Switch 2 Ounce">
  <img src="https://img.shields.io/badge/Renderer-Vulkan%20%2F%20PM4-AC162C?style=for-the-badge&logo=vulkan&logoColor=white" alt="Vulkan PM4">
  <img src="https://img.shields.io/badge/License-GPL--3.0-2EA043?style=for-the-badge" alt="GPL-3.0">
</p>

<p>
  <a href="#-supported-titles">Supported Titles</a> •
  <a href="#-architecture">Architecture</a> •
  <a href="#-generic-wizard">Wizard</a> •
  <a href="#-integrating-a-new-game">Integration</a> •
  <a href="#-reporting-bugs--logs">Bugs & Logs</a> •
  <a href="#-credits--open-source-attributions">Credits</a>
</p>

</div>

> [!IMPORTANT]
> **Legal Disclaimer:** This repository contains **no** proprietary game files, firmware, SDK binaries, game screenshots, or cryptographic keys. Users must supply their own legally dumped game assets and toolchain inputs.

---

## 🎮 Supported Titles

| Game | Companion Repo | Title ID | Status |
| :--- | :--- | :--- | :--- |
| **Mass Effect 1** *(Legendary Edition)* | [**orbis-ounce-mele**](https://github.com/aignis/orbis-ounce-mele) | `CUSA19500` (v1.00) | ![Playable](https://img.shields.io/badge/Status-Playable-2EA043?style=flat-square) 60 FPS target |

Want to bring up another PS4 title? Jump to [Integrating a New Game](#-integrating-a-new-game).

---

## 🧱 Architecture

`orbis-ounce` isolates every reusable layer of the Orbis → Ounce static-recompilation stack so each game only needs a thin companion repository:

| Layer | Path | Responsibility |
| :--- | :--- | :--- |
| **HLE Runtime** | `runtime/switch/` | Horizon OS implementations of Orbis libs (threads, sync, equeue, heap, audio, `sceVideoOut`, savedata, crash reporting, overlay, `o2o_config.h`). |
| **Bare / Host Shims** | `runtime/bare/` | Host shims and GPL-3.0 `ooz` (Kraken/Oodle) decompressor. |
| **Live Tuning Menu** | `runtime/tune_menu/` | Game-agnostic in-game overlay menu core, bridge & `o2o_tune_hooks.h`. |
| **Vulkan / PM4 Renderer** | `renderer/base133/` | PM4 command processor, Vulkan backend, shader recompiler, texture/buffer caches, tiling, HUD & overlay. |
| **Build & Composition** | `build/` | Parameterized `build_nro.py` orchestrator & `compose.py --patches <manifest.json>`. |
| **Toolchain & Wizard** | `tools/`, `scripts/` | `o2o_wizard.py`, `check_nro.py`, `patch_replay_libgcc.py`, `sw2_ftp`, ISA audit & benchmark harness. |

<details>
<summary><b>📂 Full Repository Layout</b></summary>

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
    ├── sw2_ftp               # Switch 2 FTP CLI (upload-only safety)
    └── banco/                # Automated test & benchmark harnesses
```

</details>

---

## 🪄 Generic Wizard

[`tools/o2o_wizard.py`](tools/o2o_wizard.py) is a **100% game-agnostic** single-view Windows GUI (`tkinter`/`ttk`, zero mandatory third-party deps; optional `Pillow` for live logo preview) with headless `--cli` and `--check-only` modes.

Given any game's `build-config.json`, it runs a 5-step checklist:

1. **Validate dump** — locates the game executable (`.elf` / `eboot.bin`) and required folders.
2. **Extract & preview icon** — runs the game's icon extractor and displays a live 256×256 preview.
3. **Check toolchain** — detects `devkitA64`, `elf2nro`, `nacptool`, and `PS4Recomp` (Windows or WSL).
4. **Generate NACP** — writes `.nacp` metadata using the game repo's `title`, `author`, and `VERSION`.
5. **Prepare NRO & SD guide** — outputs exact SD card copy instructions from the game profile.

```bash
# GUI mode (Windows)
python tools/o2o_wizard.py --config path/to/games/<game>/build-config.json

# Headless validation
python tools/o2o_wizard.py --config path/to/games/<game>/build-config.json --dump /path/to/dump --check-only
```

---

## 🔌 Integrating a New Game

Game-specific code lives in a separate repository that consumes `orbis-ounce` as a Git submodule (`deps/orbis-ounce`). Only **four** integration points are required:

1. **SD path config** — override compile-time macros in `runtime/switch/source/o2o_config.h` (`O2O_DATA_ROOT`, `O2O_HOST_ROOT`, `O2O_RUNS_DIR`, `O2O_CACHE_DIR`).
2. **Texture swap hook** — implement weak callback `o2o_replace_texture_in_place(guest_px, w, h, mip0_bytes)` to replace UI/button textures in memory without touching game files.
3. **Live Tune Menu hooks** — implement `o2o_tune_get_game_hooks()` from [`runtime/tune_menu/o2o_tune_hooks.h`](runtime/tune_menu/o2o_tune_hooks.h).
4. **Declarative patches & profile** — provide `build-config.json` and a patch manifest JSON passed to `build/noncorpus/compose.py --patches <manifest.json>`.

<details>
<summary><b>⚙️ Environment Variables</b></summary>

| Variable | Used by | Purpose |
| :--- | :--- | :--- |
| `SWITCH_IP` | `scripts/nxlink_run.sh` | Default Switch IP for `nxlink` |
| `SW2_FTP_HOST` | `tools/sw2_ftp`, `tools/banco/ciclo.py` | Default Switch FTP host |
| `SW2_FTP_PORT` | `tools/sw2_ftp` | Default Switch FTP port (default: `5000`) |
| `SW2_FTP_TIMEOUT` | `tools/sw2_ftp` | FTP timeout in seconds (default: `15`) |
| `PYTHON` | `scripts/assemble-lift.ps1`, `scripts/build-runtime.ps1` | Optional Python executable override |
| `O2O_COMPOSE_PATCHES` | `build/noncorpus/compose.py` | Default path to per-game patch manifest JSON |
| `O2O_VERIFY_REPORT` | `tools/check_build_inputs.py` | Optional verification report path |
| `GIT_TOKEN_FILE` | `tools/git_push.py` | Optional Git token file path (default: `token.txt`) |

</details>

---

## 🐛 Reporting Bugs & Logs

When opening an issue, please attach:

- **Commit SHAs:** `git rev-parse HEAD` and `git submodule status`.
- **NRO validation output** from `scripts/check_nro.py`.
- **Runtime logs** from the game's SD runs directory (`sdmc:/<game>/runs/<build_id>/<run_id>/`), especially telemetry logs and the final lines before any crash or hang.
- **Repro details:** docked vs handheld mode, active preset/settings, and exact steps.

> [!WARNING]
> **Never attach** game dumps, `eboot.bin` / `.elf` executables, lifted `corpus` `.o` files, save data, or cryptographic keys.

---

## 🤝 Contributing

1. Keep `orbis-ounce` **100% game-agnostic** — game-specific wrappers, settings tables, icons, and binary patches belong in per-game repos.
2. Never commit proprietary game assets, firmware, keys, LAN IPs, or personal filesystem paths.
3. Prefer `__attribute__((weak))` callbacks with safe no-op fallbacks for any engine-specific hook in shared code.
4. Run host syntax checks (`g++ -std=c++20 -Wall -Wextra -fsyntax-only` / `python -m py_compile`) on touched files before opening a PR.

---

## 🗺️ Status & Roadmap

- [x] Initial clean extraction of generic runtime, renderer, menu core, and tooling.
- [x] SD paths centralized behind `runtime/switch/source/o2o_config.h`.
- [x] Runtime texture replacement decoupled behind weak callback `o2o_replace_texture_in_place`.
- [x] Phase 3: decoupled `tune_menu_bridge.cpp` (`o2o_tune_get_game_hooks()`) and `liverpool.cpp` occlusion hook behind weak interfaces; removed unused UE3 trace files.
- [x] Phase 4: moved per-game ELF binary patches out of `build/noncorpus/compose.py` into declarative `--patches` manifests.
- [x] Generic single-view Windows GUI & CLI wizard (`tools/o2o_wizard.py`).
- [x] Direct end-to-end `corpus` (`--run-corpus` / `PS4Recomp`) + `build_nro.py` (`--build-dir`) execution inside `o2o_wizard.py`.
- [x] Default English UI with live `EN / ES` toggle in `o2o_wizard.py`.

---

## 🙏 Credits & Open-Source Attributions

This project builds on the incredible work of the open-source emulation, recompilation, and homebrew communities:

| Project | Role in `orbis-ounce` | License |
| :--- | :--- | :--- |
| [**shadPS4**](https://github.com/shadps4-emu/shadPS4) | Shader recompiler & `video_core` renderer foundation (`third_party/shadps4_shader/`, `renderer/base133/`). | GPL-2.0+ |
| **PS4Recomp** | x86-64 → AArch64 static recompiler used to lift PS4 executables into `corpus/`. | Upstream |
| [**ooz**](https://github.com/powzix/ooz) | Kraken / Oodle decompression decoder (`runtime/bare/ooz/`). | GPL-3.0 |
| [**devkitPro / devkitA64 / libnx**](https://devkitpro.org/) | Switch AArch64 compiler toolchain, `elf2nro`, `nacptool`, and Horizon OS libraries. | GPL / ISC |
| [**libounce**](https://github.com/devkitPro) | Switch 2 (Ounce) platform support library. | Upstream |
| [**glslang**](https://github.com/KhronosGroup/glslang) | Shader compilation tooling (`third_party/noncorpus/glslang/`). | BSD-3 / Apache-2.0 |
| [**sirit**](https://github.com/ReinUsesLisp/sirit) | SPIR-V assembler (`third_party/noncorpus/sirit/`). | BSD-3-Clause |
| [**fmt**](https://github.com/fmtlib/fmt) | C++ formatting library (`third_party/noncorpus/fmt/`). | MIT |
| [**spdlog**](https://github.com/gabime/spdlog) | Fast C++ logging library (`third_party/noncorpus/spdlog/`). | MIT |
| [**miniz**](https://github.com/richgel999/miniz) | Deflate/zlib compression (`third_party/noncorpus/miniz/`). | MIT |
| **Vulkan ecosystem** | Vulkan-Headers, VMA, `robin-map`, `magic_enum`, `xxHash`, `half`. | Apache-2.0 / MIT / BSD |

---

## 📄 License

Licensed under **GPL-3.0** — see [LICENSE](LICENSE). Third-party components retain their respective original licenses.
