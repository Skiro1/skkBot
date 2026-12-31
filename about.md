# skkBot2
skkBot2 is an input-first macro bot for Geometry Dash (the skkBot rewrite). It records
real GD inputs and replays them through GD's native path, with a native ImGui menu
that replaces the cocos frontend of the old skkBot.

## Features
- **Input-first macro recording/playback** with per-substep (sub-tick) input dispatch
  through GD's native pipeline (`.skk`, SKK4 format, SKK3-compatible)
- **LockDelta**: physics-delta freeze (`warp*physicsDt` per substep, step-grid hooks) —
  verified playback at 1.00–1.13 plan/tick; Lock Delta / Real Time selectable in the UI
- **Accuracy levels**: Vanilla and CBS (Click-Between-Steps) + COS helper (vanilla GD
  mechanics, applied natively). External accuracy mods (SIP, Click-Between-Frames) are
  declared as incompatibilities
- **2.1 Physics (BETA)**: toggle in Settings -> Accuracy. Re-enables authentic GD 2.1 physics
  (ship gravity bug, 2D slerp ship rotation, 1.75x flip velocity boost, 11.18 ring jump height,
  robot pad jump reset, dual repell disable), with macro preservation and automatic detection on foreign imports
- **Triple RNG lock** (shake + teleport + per-object 2068), velocity fix (always on),
  gravity/up-down/dash state correction from player-visual bits
- **Per-frame persistence-attempt** recording + playback, practice-mode support,
  frame stepper (forward, keybinds), dead-cell hold-sync on checkpoints
- **Checkpoint system** with `PlayerStateBundle` (54 fields) and Rubber-Banding reconcile
- **Supported Macro Formats**:
  - **.skk (SKK4, SKK3-compatible)**: native state-verified binary format with physics snapshots, checkpoints,
    persistence attempts, triple-RNG boundaries, stored attempt seed, and target display FPS (Recording & Playback). SKK4 is saved by default with finer per-frame XY precision; SKK3 v7 macros load/play back.
  - **.skc (SKC)**: ultra-compressed inputs-only format (~1–2 bytes/action) using adaptive
    range coding without heavy physics snapshots (Recording & Playback, including playback
    from mid-level; stores the attempt seed for bit-exact RNG; v5 compression).
- **Built-in video renderer** (FFmpeg runtime): FBO + PBO ring, GPU NV12 output,
  **D3D11 Zero-Copy (`WGL_NV_DX_interop2 -> HLSL NV12 -> NVENC`)** with **CUDA Zero-Copy** fallback, **Fast Render mode**
  (xdNako-style present skip, uncapped FPS), optional **Shader Scale** (0.25x–1.00x),
  **ReShade post-processing** (live & render, grouped effects, **SMAA High/Ultra**, **20 presets**, **Exclude Player**, **Compare Before/After**, **Global Strength**),
  improved NVENC throughput, async logging, wall-clock stall diagnostics, and Silicate-style NRT audio sync/stability,
  full encoder list (libx264, libx265, NVENC, AMF, QSV, AV1, VP9/VP8, MPEG-4, ProRes,
  MJPEG, ...), presets 144p–8K, 1–240 FPS, bitrate 5–300 Mbps, video + audio fade in/out,
  speedhack during render, live render monitor; audio AAC/MP3/Opus/Vorbis/
  FLAC/ALAC/AC3/E-AC3; **level audio is captured from block 0**.
  FFmpeg DLLs are kept outside the .geode file to minimize size. The bot can automatically test
  mirror download speed (GitHub), download and install the required DLLs to
  `geode/mods/skiro1.skk-bot/ffmpeg/` on the fly.
  Manual link: [GitHub dll.zip](https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.zip).
- **Modern ImGui GUI**: intuitive modern interface with tab navigation (Record,
  Assist, Video, Settings), Beta UI left-tabs layout (default on, can be disabled in Settings -> Cosmetics -> Beta UI), macro search, Solid background toggle, theme customization,
  custom level art (Layout Mode with `<Default Art>`, RGB colors, regular BG, player always visible), `Open on Startup` toggle (`MenuLayer` auto-open),
  custom panel background (image **or animated GIF** from the `backgrounds` folder,
  with Fill/Fit/Stretch/Center/Tile modes, alignment and rotation; active with Blur and
  Solid off), and classic window fallback
- **Assist & Visuals**: Hitbox overlay (isolated from shaders), real-time trajectory simulation (portals, pads, paired `747 -> 749` teleports, dynamic portal bounds, exact `1x` step),
  Wave Trail Fix (draw fix), Hide/No visual toggles (Hide Attempts/Playtest Text synced with GD settings, Hide Complete, No Death Effect/Mirror/Respawn Flash/Shaders),
  and **Frame Window Counter** (subframe/NaN GD & default bands,
  in-world jump markers, dynamic ms/Hz timing HUD with auto-fade, and per-frame SFX 0f–6f
  with independent volume and video render audio capture)
- **Logging system** (None/Error/Warn/Info/All): Geode console + optional file logging,
  split Record/Play log files

## Changelog
See [changelog.md](changelog.md)

## Compatibility
Won't load together with: `chizz.superb-input-precision`, `syzzi.click_between_frames`

---

Thanks to everyone who helped test and improve skkBot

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
- **[GDH](https://gitlab.com/tobyadd/GDH/-/releases)** — replay format compatibility and dynamic portal bounds insights for Show Trajectory
- **[GucciBot](https://github.com/Nigelx1/GucciBot)** — GBR format, practice range & tooling concepts
- **[NaN GD](https://www.youtube.com/@nandl)** — original inspiration for the visual Frame Window Counter UI, subframe counting methodology (240Hz CBF frame windows), and live ms & Hz readout styling
- **[Neverhook](https://github.com/DeMaxi1337/Neverhook)** — replay format compatibility
- **[Silicate](https://geode-sdk.org/mods/peony.silicate)** — recording & rendering techniques (FBO capture, audio pumping) and 2.2091 practice-checkpoint scalar/set fields (`silicate-upstream`)
- **[ToastyReplay](https://toastyreplay.xyz/#pricing)** / **[ToastyReplay Lite](https://geode-sdk.org/mods/toastexgd.toastyreplay-lite)** — replay format compatibility
- **[Vbot](https://github.com/Vbot-Macro/Vbot)** — TPS bypass approach, step patching, frame-window tooling
- **[Xenon](https://xenon.baleszka.dev/)** — CBF handling, NOP patches, queue sanitization practices
- **[XeniaHack](https://github.com/noxoraid/XeniaHack/tree/testdriver/setup-tests)** — half-tick macro support insights

**Research & reverse-engineering projects:**
- **[GD-2.2081-Decompiled](https://github.com/iArtie/GD-2.2081-Decompiled)** — full readable decompilation of Geometry Dash 2.2081
- **[open-source-gd-project](https://github.com/StarryDawn72/open-source-gd-project)** — verified reconstructions of GD functions and bindings