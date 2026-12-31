# skkBot2

An input-first macro bot for Geometry Dash (the skkBot rewrite). It records real
GD inputs and replays them through GD's native path, with a native ImGui menu
that replaces the cocos frontend of the old skkBot. Ships a built-in video
renderer using bundled FFmpeg — no extra downloads needed.

## Features
- **Input-first macro recording/playback** with per-substep (sub-tick) input dispatch
  through GD's native pipeline (`.skk`, SKK4 format, SKK3-compatible)
- **LockDelta**: physics-delta freeze (`warp*physicsDt` per substep, step-grid hooks) —
  verified playback at 1.00–1.13 plan/tick; **Lock Delta / Real Time timing modes**
  selectable in the UI
- **Macro auto-save**: recordings are saved automatically
- **Accuracy levels**: Vanilla and CBS (Click-Between-Steps) + COS helper — applied through
  vanilla GD mechanics; external accuracy mods (Superb Input Precision, Click-Between-Frames)
  are declared as incompatibilities
- **2.1 Physics (BETA)**: toggle in Settings -> Accuracy. Re-enables authentic GD 2.1 physics
  (upside-down ship gravity bug, 2D slerp ship rotation, 1.75x flip velocity boost, 11.18 ring jump height,
  robot pad jump reset, dual repell disable), preserved in SKK/SKC macros and automatically detected in foreign imports
- **Triple RNG lock** (shake + teleport + per-object), velocity fix (always on),
  gravity/up-down/dash state correction from player-visual bits
- **Per-frame persistence-attempt** recording + playback, practice-mode support (practice
  fix for broken objects), frame stepper (forward, keybinds)
- **Checkpoint system** with `PlayerStateBundle` (54 fields) and Rubber-Banding reconcile,
  hold-restore after checkpoint restore
- **Macro format `.skk` (SKK4, SKK3-compatible)**: zstd-22 compression, dense wire encoding
  (varint/zigzag/XOR + RLE), per-frame delta layout, checkpoints, persistence,
  triple-RNG boundaries, stored attempt seed, target display FPS; SKK4 saves by default with finer per-frame XY precision, SKK3 v7 macros load/play back
- **Ultra-compressed `.skc` format**: inputs-only (~1–2 bytes/action) adaptive
  range coding with LZ phrase prediction, stores the attempt seed for bit-exact
  RNG, supports playback from mid-level (Recording & Playback)
- **Built-in video renderer** (FFmpeg runtime): FBO + PBO ring, GPU NV12 output,
  **D3D11 Zero-Copy (`WGL_NV_DX_interop2 -> HLSL NV12 -> NVENC`)** with **CUDA Zero-Copy** fallback, **Fast Render mode**
  (xdNako-style present skip, uncapped FPS), optional **Shader Scale** (0.25x–1.00x),
  **ReShade post-processing** (live & render, grouped effects, **SMAA High/Ultra**, **20 presets**, **Exclude Player**, **Compare Before/After**, **Global Strength**),
  improved NVENC throughput, async logging, wall-clock stall diagnostics, and Silicate-style NRT audio sync/stability,
  the codec list shows every video encoder available in the build (NVENC, AMF, QSV, libx264,
  libx265, AV1, VP9/VP8, MPEG-4, ProRes, MJPEG, ...); resolution presets (720p–8K),
  1–240 FPS, bitrate 5–300 Mbps, fade in/out (video + audio), speedhack during render,
  and a **live render monitor** (hear the render mix in real time while it renders).
  *FFmpeg DLLs are not bloated inside the .geode file*; the mod can automatically benchmark
  mirror speeds (GitHub) and download/unpack them directly into `geode/mods/skiro1.skk-bot/ffmpeg/` on demand.
- **Audio recording**: AAC, MP3, Opus, Vorbis, FLAC, ALAC, AC3, E-AC3 (as available in the
  FFmpeg build); **level audio is captured from block 0**
- **Modern ImGui GUI**: intuitive modern interface enabled by default with tab
  navigation (Record, Assist, Video, Settings), Beta UI left-tabs layout (default on, can be disabled in Settings -> Cosmetics -> Beta UI), macro search, Solid background toggle,
  theme customization, `Open on Startup` toggle (`MenuLayer` auto-open), custom level art (Layout Mode with `<Default Art>`, RGB colors, regular BG, player always visible), custom panel background (image **or animated GIF** from the `backgrounds`
  folder, with Fill/Fit/Stretch/Center/Tile modes, alignment and rotation; active with
  Blur and Solid off), and classic window fallback
- **Assist & Visuals**: Hitbox overlay (isolated from shaders), real-time trajectory simulation (portals, pads, paired `747 -> 749` teleports, dynamic portal bounds, exact `1x` step),
  Wave Trail Fix (draw fix), Hide/No visual toggles (Hide Attempts/Playtest Text synced with GD settings, Hide Complete, No Death Effect/Mirror/Respawn Flash/Shaders),
  and **Frame Window Counter** (subframe/NaN GD & default bands,
  in-world jump markers, dynamic ms/Hz timing HUD with auto-fade, and per-frame SFX 0f–6f
  with independent volume and video render audio capture)
- **Logging system** (None/Error/Warn/Info/All): Geode console + optional file logging,
  split Record/Play log files; off by default

## Installation
1. Install [Geode](https://geode-sdk.org)
2. Download `skiro1.skk-bot2.geode` from [Releases](https://github.com/Skiro1/skkBot/releases)
3. Place it in `GeometryDash\geode\mods`
4. Launch Geometry Dash
5. **Video Rendering (FFmpeg)**:
   - When opening the **Render** tab for the first time, click **DOWNLOAD FFMPEG**. The mod automatically compares download speeds between mirrors (GitHub), selects the faster one, and unpacks the 7 required DLLs into:
     `%localappdata%\GeometryDash\geode\mods\skiro1.skk-bot\ffmpeg\`
   - If automatic download fails, you can download `dll.zip` or `dll.rar` manually from:
     - [GitHub Release (dll.zip)](https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.zip)
     - [GitHub Release (dll.zip)](https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.zip)
     - [GitHub Release (dll.rar)](https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.rar)
     - [GitHub Release (dll.rar)](https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.rar)
     and extract the 7 DLL files directly into the `ffmpeg` folder, then click **RELOAD FFMPEG**.

## Usage
- Open the bot menu with the menu keybind (configurable in **Settings → Menu Keybind**;
  default Right Alt)
- **Record:** click **Record** in the skkBot2 window, play the level, click **Stop**
- **Playback:** type the macro name (or pick it in **Macro List**) and click **Play**
- **Save / Load / Clear / List:** manage the active macro; the macro list has an **Open
  Macro Folder** button and per-file **Delete**
- **Render:** open **Video Render**, pick codec/resolution/bitrate and click **Start**
  (load and play a macro first, then start a render while playing)
- Save / Load / Clear are locked while a record or play session is active

## Compatibility
This mod won't load together with:
- `chizz.superb-input-precision`
- `syzzi.click_between_frames`

## Formats
- **.skk** (SKK4, SKK3-compatible) — native binary format: input events with per-substep click phases, per-frame physics + camera data, checkpoints, persistence attempts, RNG boundaries, and target display FPS. SKK4 is saved by default (finer per-frame XY precision); SKK3 v7 macros are supported for loading/playback.
- **.skc** (SKC) — ultra-compressed inputs-only format: range-coded compact macro stream
  (~1–2 bytes per action) without heavy physics snapshots. Supports both recording and
  playback, including playback starting from mid-level; stores the attempt seed for
  bit-exact RNG (advanced v5 compression: shake quantized to 31 bits — a saved seed can
  increase the file size considerably).
- **Third-Party Replay Formats (Playback only)** — full playback support for macros exported from other bots:
  - Echo (`.echo`)
  - Astral (`.ast`)
  - GucciBot (`.gbr`)
  - GDR2 (MegaHack, EclipseMenu) (`.gdr2`)
  - Neverhook (`.nhm`)
  - Silicate (`.slc`)
  - ToastyReplay Lite (`.ttrl`)
  - Xenon (`.xe`)
  *(Note: for external formats that store physics coordinates, third-party physics injection is ignored and inputs are processed purely through GD's native engine to prevent physics conflicts).*

## Building
Requires [Geode CLI](https://docs.geode-sdk.org/getting-started) (Windows build with the
Geode SDK). `CMakeLists.txt` is included; a release `.geode` package is produced by the
Geode build setup.

## Links
- [GitHub](https://github.com/Skiro1/skkBot)
- [Issues](https://github.com/Skiro1/skkBot/issues)

## Acknowledgements

skkBot2 was built standing on the shoulders of the GD botting & modding community.
Heartfelt thanks to the authors of these projects — their ideas, formats, reverse-engineering
work and open code shaped many parts of this bot (inspiration, techniques and format
compatibility):

**Bots, mods & creators:**
- **[Antic's Counter](https://geode-sdk.org/mods/anticroom.antics-counter)** by anticroom — frame window sound effects (0f–6f SFX by Exiled_Shade), dynamic ms/Hz timing HUD fade logic, and subframe band styling concepts
- **[Echo](https://echogd.com/)** — replay codec ideas, drift detection, step tracing, timing insights
- **[EclipseMenu](https://eclipse.menu/)** — GDR2 macro format compatibility
- **[Feather](https://github.com/nebula17329/Feather)** by nebula17329 — pixel-exact `CCSprite::updateColor` fast-path (GPL-3.0 port)
- **[frame-window-counter](https://github.com/C0nscious/frame-window-counter)** by C0nscious — frame window analysis and visual counter insights
- **[GDH](https://gitlab.com/tobyadd/GDH/-/releases)** — replay format compatibility
- **[GucciBot](https://github.com/Nigelx1/GucciBot)** — GBR format, practice range & tooling concepts
- **[NaN GD](https://www.youtube.com/@nandl)** — original inspiration for the visual Frame Window Counter UI, subframe counting methodology (240Hz CBF frame windows), and live ms & Hz readout styling
- **[Neverhook](https://github.com/DeMaxi1337/Neverhook)** — replay format compatibility
- **[Silicate](https://geode-sdk.org/mods/peony.silicate)** — recording & rendering techniques (FBO capture, audio pumping) and 2.2091 practice-checkpoint scalar/set fields (`silicate-upstream`)
- **[ToastyReplay](https://toastyreplay.xyz/#pricing)** / **[ToastyReplay Lite](https://geode-sdk.org/mods/toastexgd.toastyreplay-lite)** — replay format compatibility
- **[Vbot](https://github.com/Vbot-Macro/Vbot)** — TPS bypass approach, step patching, frame-window tooling
- **xdNako** — Fast Render present-skip ideas
- **[Xenon](https://xenon.baleszka.dev/)** — CBF handling, NOP patches, queue sanitization practices
- **[XeniaHack](https://github.com/noxoraid/XeniaHack/tree/testdriver/setup-tests)** — half-tick macro support insights

**Shaders & post-processing:**
- **BetterVisuals** by ItMe12s — ping-pong GLSL post-processing pipeline, `GlStateGuard`, live visit hooks, FXAA, CAS, and MIT-licensed SMAA 1x High/Ultra port
- **RickGDPS-menu-mod** by ItzApril28 — extended procedural GLSL shaders and effect preset concepts (color grading, lighting, atmosphere, film & retro)
- **[ReShade](https://github.com/crosire/reshade)** & **[reshade-shaders](https://github.com/crosire/reshade-shaders)** by crosire — post-processing architecture, preset concepts, and `Cartoon.fx` edge-outline reference
- **[Anagrama / reshade-shaders](https://github.com/nullfrctl/reshade-shaders)** by nullfrctl — Dual Kawase bloom (`Hyperblur`) inspiration
- **[libretro/glsl-shaders](https://github.com/libretro/glsl-shaders)** — CRT (`crt-easymode-halation`) phosphor mask and scanline reference
- **[shadertoy](https://github.com/reindernijhoff/shadertoy)** by Reinder Nijhoff — compact Matrix digital rain inspiration

**Research & reverse-engineering projects:**
- **[GD-2.2081-Decompiled](https://github.com/iArtie/GD-2.2081-Decompiled)** — full readable decompilation of Geometry Dash 2.2081
- **GD-Decompiled** — Geometry Dash 2.11 C++ decompilation reference (`PlayerObject`, `GJBaseGameLayer`, `OBB2D`)
- **OpenDash** / **open-dash** — frame timing and Geometry Dash reimplementation references
- **[open-source-gd-project](https://github.com/StarryDawn72/open-source-gd-project)** — verified reconstructions of GD functions and bindings

## License

This project is licensed under the **GNU General Public License v3.0 or later**
(`GPL-3.0-or-later`). The full text is in [LICENSE](LICENSE).

Copyright (C) 2026 Skiro1.
