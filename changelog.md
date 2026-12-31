# v0.1.87 (2027-01-01)
TimeWarp & Real Time pacing fixes, native 2.2 teleport camera handling during SKK playback, pixel-exact `CCSprite::updateColor` fast-path, runtime 2.2091 practice-checkpoint extras, and Frame Align Patch `Portal Phase Align` (now OFF by default).

## New Features
- **Frame Align Patch `Portal Phase Align`**: added speed-portal phase alignment inside the experimental `Frame Align Patch` (`GJBaseGameLayer::playerTouchedTrigger` + overshoot scaling in `PlayerObject::updateTimeMod`).

## Improvements
- **`CCSprite::updateColor` fast-path**: added a pixel-exact `CCSprite::updateColor` replacement for GD 2.2091 (`libcocos2d.dll`, ported from Feather, GPL-3.0) with strict RVA/signature/FNV-1a validation (`skk::offsets::rvaOf`).
- **Runtime 2.2091 practice-checkpoint extras (0 wire bytes)**: saves and restores `m_dualTouchTrigger`, `m_timePlayed`, `m_tickIndex`, `m_clickIndex`, `m_persistentTimerItemSet`, and `PlayerObject::m_collidingBetweenSteps` (P1/P2), and filters objects already re-enabled by reset triggers out of `brokenObjects` during checkpoint capture (inspired by `silicate-upstream`).
- **`Frame Align Patch` default changed to OFF**: switched default back to `OFF` with a one-time startup migration (`gui_frame_align_patch_reset_v1`) so existing users are reset to vanilla physics *(when enabled, Frame Align Patch alters speed-portal/cube-snap behavior and can break vanilla macros such as `.gdr2`)*.

## Fixes
- **Fixed `TimeWarp` slowdown/speedup & music desync (`0.1x–2.0x`)**: `applyCustomTickPlan` now tracks the planner accumulator, frozen-frame audit, backlog, and `CCScheduler::update` delta in unwarped `1/TPS` (`fixedSimulationDelta()`) while passing the warped `fixedPhysicsDelta(timeWarp)` quantum only into GD's physics update (fixes `0.5x` gameplay at `warp=2.0`, `2x` at `warp=0.5`, and `timeWarp²` scaling on non-layer scheduler selectors). Applies to both `SKC` and `SKK` in `Record` and `Play` (`Lock Delta` and `Real Time`).
- **Fixed `Real Time` ~1.5% slowdown**: restricted the one-sided wall clamp (`min(frameTime, wallGapNow)`) to non-Real-Time regimes so dual-clock jitter no longer trims ~1.5% of elapsed frame time (`dtRate` back to `100.0%`).
- **Fixed SKK playback player/camera going off-screen on 2.2 teleport triggers**: `prePhyPin` (`Ahead` window on consecutive ticks) and `reconcilePF` now defer to GD so native `teleportPlayer` runs (preserving camera movement, `m_instantCamera`, `m_snapGround`, force/dash redirects, and streak reset). Keeps `m_cameraPosition.x += snapDx` as a fallback on `Behind`/`reconcilePF` large-gap snaps.

---

# v0.1.86 (2026-12-31)
Major Show Trajectory upgrade (portals, pads, paired teleports, dynamic bounds, exact 1x step), Layout Mode hidden-player fix, MenuLayer auto-open, ReShade Compare/shader improvements, and GUI dropdown fixes.

## New Features
- **Show Trajectory portals, pads & paired teleports**: added safe dummy simulation for mode/gravity/size/speed portals (`200/201/202/203/1334`, including invisible portals with active hitboxes while skipping `m_isNoTouch`/disabled objects), all 5 jump/gravity/spider pads (`Yellow`, `Pink`, `Red`, `Spider`, `Gravity`), and paired teleport portals (`747 -> 749`, without mutating `tp->m_teleportYOffset`).
- **Show Trajectory dynamic portal bounds**: updates ceiling/floor bounds dynamically when the dummy crosses mode portals (`getGroundHeightForMode`, respecting `m_cameraIsFreeMode` and `m_cameraDisableGridSnap`) without mutating real level state, and preserves current frame bounds when the player is already inside them.
- **ReShade `Compare Before/After` & `Global Strength`**: added `Global Strength` and a `Compare Before/After` split view (`Line / Circle / Box / Diamond` shapes with rotation angle) in `RENDER -> RESHADE`.
- **`Open on Startup` (`Settings -> COSMETICS`)**: the bot menu now waits until Geometry Dash enters the main menu (`MenuLayer`) instead of opening during splash/loading, and can be disabled with `Open on Startup`.

## Improvements
- **Show Trajectory defaults & accuracy**: increased default trajectory length from `150` to `250` and removed the automatic `stepMultiplier = 2` cap so simulation always runs at exact `1x` step across `10..1200` *(may affect FPS at very high lengths, especially in dual mode)*.
- **Default settings**: enabled `Sync Music` and experimental `Frame Align Patch` by default *(note: `Frame Align Patch` alters cube snap behavior and may desync existing vanilla macros if toggled differently)*.
- **ReShade shader & preset calibration**: upgraded bloom to Karis average, added Neutral ColorGrade and IGN dithering, refined `VHS YIQ`, `Beer-Lambert`, `Aurora`, `IGN GodRays`, `Halation`, `Grain`, `Sunset`, `Rec.709`, and `CAS` pass ordering, rebalanced presets, and tuned `Showcase` / `Showcase 4K` to stay closer to the original level look.
- **Cleaner render codec probing**: suppressed verbose FFmpeg log callbacks while probing available video codecs.

## Fixes
- **Fixed Show Trajectory simulation bugs (BUG-225)**:
  - Fixed wave/ship/ball/UFO ground and ceiling clamping (preserved current portal bounds inside non-free modes so release branches no longer fall through the ground, while keeping stale-camera wave protection).
  - Fixed spider trajectory vertical ray on ground (`m_maybeReducedEffects = false` and real portal bounds inside `spiderTestJump`) and prevented premature rays in mid-air.
  - Synchronized `m_prevCollisionTop/Bottom` in `clearCollisionLogs` and aligned rotation/collision step order with GD 2.2091.
  - Isolated dummy simulation from the real player and level triggers (direct `player->flipGravity` in dual mode, removed `postCollisionCheck()` from `simulatePath`, and added sim-only guards for `checkCameraLimitAfterTeleport` and `gameEventTriggered`).
- **Fixed Layout Mode hiding the player (BUG-226)**: players remain visible even when `Hide Player` / `Options` triggers fire in `Layout Mode` (via `PlayerObject::toggleVisibility`), restoring original visibility when Layout Mode is turned off.
- **Fixed ReShade live `Exclude Player` Z-order**: switched live compositing to a diff-composite pass so excluded player/trail layers render in the right order.
- **Fixed GUI dropdowns & tooltips**: hid dropdown side scrollbars while keeping mouse-wheel scrolling, blocked `MouseWheel` pass-through under open dropdowns and on short macro lists, closed open dropdowns when leaving `KEYBINDS`/`RESHADE`, clipped dropdown rows strictly inside `innerMin..innerMax`, and scaled the `?` glyph inside tooltip badges (`0.72x`).

---

# v0.1.85 (2026-12-26)
D3D11 Zero-Copy render pipeline, ReShade post-processing with SMAA and 20 presets, async logging, opacity LUT optimization, and Geode v6.2.0 support.

## New Features
- **ReShade post-processing (`RENDER -> RESHADE`)**: added a post-processing sub-screen for both live gameplay and video rendering, with grouped shader effects, logical pass ordering, `?` tooltips, animated sub-option rows, and JSON preset import/export.
- **New shaders & SMAA**: added Dual Kawase Bloom, Matrix Rain, Cartoon, reworked CRT, **SMAA High / SMAA Ultra** (ported from BetterVisuals), subtle DepthFocus (in Cinema/RTX), standalone FakeHdr/Fog, and additional fun/post shaders.
- **20 calibrated presets**: added curated presets calibrated against reference shaders, including **Showcase** and **Showcase 4K**.
- **Exclude Player**: option to keep the player and wave trail outside the ReShade post-processing chain.

## Improvements
- **D3D11 Zero-Copy pipeline (`WGL_NV_DX_interop2 -> HLSL NV12 -> NVENC`)**: added a zero-copy GL-to-D3D11-to-NVENC path with automatic fallback to CUDA. Uses an 8-slot direct-to-shared RGBA8 pool (eliminating the intermediate `m_sceneFbo` copy), batched `wglDXLockObjectsNV`/`wglDXUnlockObjectsNV` (8× fewer GL↔D3D11 barriers), and HLSL R8/RG8 pixel shaders for GPU NV12 conversion (replacing `ID3D11VideoProcessor`). `batch=8` is enabled for both 2K and 4K with ring-overflow protection and tail-batch flush on stop.
- **NVENC & scheduler tuning**: increased NVENC surface headroom (`surfaces=32`), set `gop=4*fps`, raised thread priority to `ABOVE_NORMAL`, and disabled EcoQoS during rendering.
- **Asynchronous logging**: moved log file/console writes to a background writer thread with cached `localtime_s`, eliminating synchronous flush stalls during rendering.
- **`opacityModForGroup` flat LUT**: replaced repeated `std::unordered_map` lookups inside `PlayLayer::updateVisibility` with a bit-exact, per-frame `float[10000]` cache refreshed after `preUpdateVisibility` (dirty-entry reset only).
- **Live ReShade effect cache**: avoids visit-hook overhead when no live ReShade effects are active.
- **Geode v6.2.0 support**: updated target SDK in `mod.json` to `6.2.0` (`TulipHook 3.1.17`, `crashy 1.1.4`, `asp2 1.6.6`).

## Fixes
- **Fixed ReShade shader and OpenGL state issues**: fixed 8 shader bugs and `wallSeconds` float jitter; properly synchronized `blend equation`, per-node `projection`, `VAO`, and `ccGL` texture/program caches (fixing live ReShade, blur, and wave trail visibility with `Exclude Player`); removed broken `Render Scale`/`Upscale` controls; and protected aux render targets.
- **Fixed GUI dropdowns & RESHADE layout**: prevented dropdown lists from clipping outside the bot window, fixed dropdown click-through by suppressing `MouseDown`, centered `?` tooltip badges, and fixed animated hidden-row spacing in `RESHADE`.
- **Fixed obsolete `BUG-120` loader patch warnings on Geode 6.2.0**: cleanly skips the `userTriedToLoadDLLs` patch when `K32EnumProcessModules` is not imported (removed in Geode `6.2.0`).

---

# v0.1.84 (2026-12-25)
SKK end-level fix, logging default fix, and Eclipse speedhack compatibility guard.

## Fixes
- **Fixed SKK player getting stuck during level end animation**: playback no longer pins per-frame/anchor player state while GD's end animation is running (SKC was not affected).
- **Fixed recording start on level complete screen**: the Record action is now blocked when the level is already completed / end animation has started (unsafe case).
- **Fixed file logging being enabled on startup**: skkBot2 now respects saved logging settings (`File Logging` / `Log Level`, default OFF) instead of forcing logs on at launch.

## Compatibility
- **Eclipse Speedhack guard**: when Eclipse Menu is loaded, skkBot2 detects an enabled Eclipse speedhack toggle and disables it in Eclipse config, then shows a warning. Use skkBot2's own Speedhack (+ Sync Music). Note: this resets the config toggle, but may not instantly stop an already active in-memory Eclipse speedhack in the current session.

## Experimental
- **Frame Align Patch UI polish**: moved to `Settings -> Accuracy` and renamed/simplified (`Frame Align Patch (EXPERIMENT)`); logs remain in `Settings -> Logging`.

---

# v0.1.83 (2026-12-25)
Timing determinism fixes for Lock Delta / capture restore and a small physics/render optimization.

## Improvements
- **Faster zero-step frames (OdPose-style visFast)**: skips redundant `updateVisibility(0.0f)` work on 0-step frames when visibility inputs did not change (no physics/RNG/determinism impact).

## Fixes
- **Fixed Lock Delta slowdown/jitter on V-Sync (BUG-221)**: cadence learning now tolerates normal V-Sync timer jitter (IQR-based window), and Lock Delta warm-up no longer feeds a stale nominal interval before cadence is learned.
- **Fixed auto-jump after practice/checkpoint restore (SKC/SKK capture reconciliation)**: left mouse button is no longer treated as a physical jump hold during restore reconciliation, preventing false press/release injection.
- **Fixed 4K render GPU spikes**: limited effective batched render count on high resolutions (4K+ uses a smaller batch cap) to avoid expensive large `scene->visit()` spikes.

## Experimental
- **Frame-align diagnostics/patch (OFF by default)**: added `Frame Align Logs` (Settings -> Logging) and an experimental `Frame Align Patch` (Settings -> Accuracy) for investigating StartPos/speed-portal/cube-snap frame-alignment desyncs. The patch is risky and can cause desync; use only for testing.

---

# v0.1.82 (2026-12-21)
Major render performance/stability improvements, GD 2.2 audio trigger & StartPos fixes, and SKK/SKC Record RNG/camera determinism fixes.

## Improvements
- **Faster rendering & async CUDA GPU sync**: replaced blocking `cuStreamSynchronize` with non-blocking GPU events (`cuEventRecord` + `cuStreamWaitEvent`), expanded the CUDA texture-direct pool to 18 slots with per-slot busy tracking, and skipped redundant intermediate `updateVisibility` calls during per-step render loops (shake/warp) by accumulating their `dt` into the final step of the frame.
- **Faster variance seeding (`m_varianceIndex` cache)**: added a per-attempt O(1) cache for already-seeded Area/Follow effect groups in `processMoveActionsStep` (auto-reset on seed/layer change or level-time rewind), removing heavy CPU spikes across Record, Play, and Render (e.g. `seedGroup` dropped from 3.56 ms/f avg / 8.54 ms/f peak to ~0.004 ms/f on `SKRTSKRTSKRTSKRT`).
- **Optional Shader Scale (`RENDER -> VIDEO`)**: added a `Shader Scale` setting (`0.25x–1.00x`, default `1.00x`) to lower `ShaderLayer`'s internal buffer resolution during rendering on shader-heavy 2.2 levels (restored to `1.00x` after rendering).
- **Minor GPU capture optimizations**: `GL_NEAREST` filtering for the 1:1 Y pass (`GL_LINEAR` restored for half-res UV) and disabling `GL_MULTISAMPLE` around `scene->visit()` with full state restore.

## Fixes
- **Fixed GD 2.2 audio triggers (`queueStartMusic` / `Edit Song`) during render**: `unpauseRenderAudio()` no longer force-unpauses individual channels in `m_channelIDToChannel` (previously caused queued songs to jump ahead by 1.5–2.8s in `GRIEF`); `s_lastMusicId` is no longer overwritten by invalid `-1` IDs or secondary trigger channels.
- **Fixed StartPos render audio with GD 2.2 triggers**: `begin()` and `frameIndex == 0` preserve GD 2.2's live music channel state (offset/speed/pitch) instead of restarting from 0, and `anchorAt()` skips pre-roll on StartPos with a live channel.
- **Fixed Record-only camera/object shift at low speedhack (BUG-220)**: removed the extra `updateCamera(frameDt)` call on 0-step frames in `applyCustomTickPlan` (SKK & SKC).
- **Fixed checkpoint & RNG determinism**: preserved `unique_id_counter` and `variance_generator` around `PlayLayer::createCheckpoint()` (GD 2.2091), kept deterministic `m_varianceValues` and `m_persistentItemCountMap` (including when checkpoint variance is empty), included `m_fadeEffectInstances` / `m_tintEffectInstances` in `processMoveActionsStep`, preserved `m_randomSeed` under `preserveRestoredRng`, and used `advRandomReseedAt` in SKC.
- **Fixed renderer safety & thread lifecycle**: deleted/reset stalled `GLsync` fences on timeout, ensured safe teardown order (`CudaInterop::destroy()` before `buffer_unref(&m_hw*Ctx)` and deferred cleanup after detached encoder exit), guarded `g_lastFfLogMsg` with a mutex, stopped renders cleanly on fatal mux write errors, unblocked `m_muxQueue` on `stop()` timeout, and fixed `probeHwFrames` config enumeration and its non-Windows stub signature.
- **Fixed ASSIST GUI header**: restored the pinned `VISUAL` heading (`scale 1.0`, matching `VIDEO` in `RENDER`).

---

# v0.1.81 (2026-12-18)
SKK4 format (SKK3-compatible), SKK playback fixes, and macro import fixes.

## Improvements
- **SKK4 macro format (SKK3-compatible)**: new SKK4 container (saved by default) with finer per-frame XY precision and double-precision position fields for better playback precision; existing SKK3 v7 macros still load and play back.

## Fixes
- **Fixed ball rotation spinning the wrong way during SKK playback**: ball `rotationSpeed` is cleared before/after rotation pinning so GD doesn't apply a live spin during the tick before reconcile snaps to the recorded rotation (P1/P2).
- **Fixed SKK ground jump animations on playback**: post-collision repin no longer overwrites `m_isOnGround` on normal ticks, so robot fire/jump and other ground jump animations are no longer suppressed.
- **Fixed animation stomping on restore**: `updatePlayerArt()` refresh is gated to actual stale visual / gravity-upside-down changes.
- **Fixed foreign macro import 2.1 physics mode**: imported macros now apply the source macro's 2.1 physics flag (Echo v3+ read, accepts v5/v6).
- **Fixed .ast WASM import**: WASM import runs on the main thread with proper WAMR thread environment/init handling.
- **Wave Trail fix**: removed broken Drag Fix and kept Draw Fix only.

---

# v0.1.8 (2026-12-14)
Render speed/stability update, Layout Mode rework, and Seed/GUI fixes.

## Improvements
- **Improved render performance**: uncapped render frame interval during active render (`timeBeginPeriod(1)`), larger CUDA texture-direct Y/UV pool and ring headroom, fewer unnecessary window/view switches in batched capture, and faster child sorting for large node batches.
- **Improved Layout Mode**: reworked to follow GD hitbox/visibility behavior more closely (shows hidden objects with hitboxes, keeps portal backs, handles gradients/shaders/colors/particles more cleanly, and is stable on frequent ON/OFF toggles).
- **Seed workflow**: added a custom Seed value input next to `Save Seed` (SKK/SKC), and foreign macro imports now preserve the source seed when available (`.echo`, `.slc`, `.gbr`, `.gdr2`, `.ttrl`, `.ast`).

## Fixes
- **Fixed render shake triggers** in batched render by keeping shake-active frames on the step-by-step path.
- **Fixed render black/solid-color frames** caused by a stale cached render view size during batched capture/preview.
- **Fixed missing/paused StartPos audio in renders**: audio pump is anchored to render start time, and FMOD music/SFX channel groups are unpaused correctly (including StartPos/music trigger cases).
- **Fixed render codec issues**: clamp `libsvtav1` bitrate to codec limits (max 100 Mbps), reject broken `hevc_mf` probe results, and use safer VP9 encoder settings.
- **Fixed render pause/resume stability**: prevent ShaderLayer zoom on pause/resume, avoid pending-PBO false availability, copy sync-readback frames correctly, make converted frames writable for threaded encoders, and keep the bot menu available while paused.
- **Fixed Layout Mode / No Shaders compatibility**: `No Shaders` no longer conflicts with Layout Mode shader handling.
- **Fixed GUI click bug**: `START RENDER` / `STOP RENDER` could be intercepted by a clipped `AUDIO` section header.

## Known issues
- **Latest render fixes need a live GD retest** (pause/resume, StartPos audio, shakes, and software codecs on different PCs, including Intel iGPU/QSV setups).

---
# v0.1.75 (2026-12-11)
Custom panel background (image + animated GIF) in Cosmetics and a background texture lifetime fix.

## Improvements
- **Custom background (Settings -> Cosmetics)**: the menu panel can now show a custom image from the `backgrounds` folder (the folder button next to the Background dropdown opens it). Modes **Fill / Fit / Stretch / Center / Tile**, alignment (C, T, B, L, R, TL, TR, BL, BR) and rotation in degrees; applied when **Blur and Solid are OFF**, in classic and Beta UI. The image is clipped to the panel's rounded corners in every mode, including rotation.
- **Animated GIF backgrounds**: `.gif` files appear in the same Background list and animate in place — own decoder (LZW, interlace, transparency, disposal 0..3, frame delays, NETSCAPE loop), full RGBA frames with lazy GPU texture upload under a VRAM budget, animation driven by ImGui time (no timers/sleeps), rotation and Tile re-baked per frame at half resolution. 0-delay GIFs use the browser 100 ms rule; finite loops hold the last frame.
- **Background dropdown width** now matches the Font dropdown (`Deg` / `Align` / `Mode` moved left with a label-overlap guard).
- **Core patching**: new raw byte-patch helper (`skk::mem::patchBytes`: VirtualProtect -> memcpy -> restore protect -> FlushInstructionCache); the TPS-bypass expected-ticks and collision-bounds patches were converted to it, and all runtime patches (Geode loader module-enum size, expected-ticks, collision bounds) are now restored on mod unload for a clean disable.

## Fixes
- **Fixed custom background texture leak (BUG-216)**: background textures were created with `new` and stored in `geode::Ref`, which retains on assignment — every drop (`= nullptr`, reassignment, cache clear) left one reference alive, so neither the CPU object nor its GL texture was ever freed. The issue existed for static images (switching backgrounds, rotation/Tile re-bakes) and grew fast with animated GIFs (per-frame re-bakes plus every uploaded frame texture). Creation references are now balanced and all releases go through a deferred queue flushed at the start of the next frame (the background is drawn before the Background list is handled in the same frame, so a texture referenced by the current draw list is never deleted mid-frame).
- **GIF frame cache eviction**: cache cleanup now runs only after a successful upload and never touches the current frame, so a failed upload can no longer leave the active texture pointing at freed memory.
- **Tile mode**: skipped the redundant rotation bake (Tile bakes rotation itself) — with animated GIFs it was wasted work on every frame.

## Known issues
- **Custom background (image + GIF) is new — bugs are possible**: edge cases in exotic GIFs (unusual disposal/interlace combos, very large frames), rendering glitches in specific mode/align/rotation combinations, and occasional artifacts when switching backgrounds or closing the menu. If you hit anything, report the image/GIF, the active mode and a screenshot — fixes are welcome.

---
# v0.1.74 (2026-12-11)
VISUAL assists toggles (Hide/No) and ASSIST layout fixes.

## Improvements
- **VISUAL section (ASSIST)**: added visual toggles above Wave Trail Fix: **Hide Attempts**, **Hide Playtest Text**, **Hide Complete**, **No Death Effect**, **No Mirror**, **No Respawn Flash**, **No Shaders** (all off by default).
- **GD settings sync**: **Hide Attempts** and **Hide Playtest Text** are synchronized with GD settings (HideAttemptsNormal / HidePlaytestText) both ways (changing in GD or in skkBot2 menu updates the other).

## Fixes
- **ASSIST layout**: fixed VISUAL row overlap/ordering and made the **VISUAL** heading pinned at the top while scrolling (same behavior as **VIDEO** in RENDER).

---
# v0.1.73 (2026-12-08)
GUI Beta UI layout and foreign-macro import timing fix.

## Improvements
- **Beta UI (left-side tabs)**: added a Beta UI menu layout with left-side navigation tabs (Record/Assist/Render/Settings), enabled by default. Can be disabled in **Settings -> Cosmetics -> Beta UI**. Includes layout/spacing/alignment refinements for the sidebar and content area.

## Fixes
- **Foreign macro import timing**: importing a foreign macro into SKC now automatically switches timing mode to **Lock Delta** (and logs the switch).

---
# v0.1.72 (2026-12-07)
Timing/RNG determinism parity for SKK/SKC, render throughput cleanup, and SKK ground-animation fix.

## Fixes
- **Fixed SKK ground jump animations**: `postCollisionPin` no longer overwrites `m_isOnGround` on normal ticks (when collision discard is not active), so robot fire/jump animation and other ground-mode jump animations are no longer suppressed during SKK record/play.
- **Fixed SKC single-seed self-test (BUG-138)**: SKC RNG self-test/save path updated for the single-seed model; save log now reports the actual active attempt seed.
- **Fixed timing determinism/parity**: unified Lock Delta / Real Time timing parity for SKK, SKC, and normal gameplay; replaced frame-count warp window with FPS-independent `0.5s levelTime`; synchronized `CCScheduler` with physics steps and reset `m_totalTime` at attempt start.
- **Fixed RNG determinism**: `m_varianceIndex` (`processMoveActionsStep`) and `m_varianceValues` are now deterministic from the attempt seed (SKK/SKC).
- **Fixed render start timing**: renderer resets next delta time when render starts.

## Improvements
- **Single RNG Seed (SKK/SKC)**: moved to a single `uint64_t` seed (default `1`) for SKC/SKK RNG handling.
- **Render throughput**: audio encoding and mux/packet writing run in separate threads; Fast Render uses an internal batch loop and removes the `waitForRingSpace` OS-sleep regression; added wall-clock encoder stall handling diagnostics.
- **Physics/render performance**: inline CCRect getter patch for 2.2091 `collisionCheckObjects`; VSync/render-path cleanup for active render.
- **Hook/build cleanup**: merged duplicate `$modify` hooks, removed empty passthrough hooks, disabled inactive optional hooks (wave trail fix / safe mode toggles), moved UILayer offset to `version_offsets.hpp`, and avoided regenerating `ast_wasm_blob.cpp` on every build.

---


# v0.1.71 (2026-12-05)
Timing/render stability update: SKK LD/RT parity with SKC, timewarp/tick-plan fixes, and render safety check.

## Fixes
- **SKK timing (LD/RT parity with SKC)**: active SKK sessions (record/play/armed) now use the same forced deterministic-grid timing path as SKC, while respecting the GUI Lock Delta / Real Time choice. This makes SKK timing handling consistent with SKC instead of taking the old non-forced path.
- **Fixed timewarp/tick timing (BUG-215, follow-ups)**: fixed mid-batch `m_timeWarp` levelTime jumps, restored the per-step warp/tick loop to remove warp-trigger jerks, and corrected warp/planner handling for GD 2.2 timewarp range `0.1..2.0`.
- **Fixed TPS audit timing issues (p2/p3/p5)**: neutralize `m_extraDelta`/`m_resumeTimer` during forced per-step plans, consume `resumeTimer>0` naturally without breaking the plan, and enrich `[DRIFT]` diagnostics with timing context (`lt/warp/extraDelta/resumeTimer/...`).
- **Fixed render start on low disk space**: renderer now checks free space in the videos directory before starting (requires at least 256 MB) and shows a clear error instead of starting a render that may fail mid-way.
- **Render stop timing cleanup**: after render stop, reset `CCScheduler::setNextDeltaTimeZero` (Quartz/Silicate parity).

---

# v0.1.7 (2026-12-02)
SKK playback m_position/post-collision repin and SKC reset timing-carry diagnostics (live retest pending).

## Fixes
- **SKK playback (BUG-212, live retest pending)**: playback pins/restores now sync `PlayerObject::m_position` together with CCNode position (GD physics integrates `m_position`; CCNode-only pins could be overwritten on the next frame). Added post-`checkCollisions` repin in `MacroEngineBaseLayer` for SKK per-frame reconciliation targets (pos + `m_position` + vy/vyb/onGround), so collision resolution cannot silently undo a reconcile before the next tick. Extended `PIN-STAGE` diagnostics (frameIn/frameOut, updN, m_position in/out).
- **SKC reset timing carry (BUG-213, live retest pending)**: `resetLevel/fullReset/resetLevelFromStart` now call `resetSimulationTimingState()` before/after base reset, so `g_extraDelta` planner carry does not leak across attempts. Added `skkbot2::getExtraDelta()` and extended SKC diagnostics: digest includes `x/y/vy/lt/prog/p2926r/p2926y/carry/dt`, portal-move includes `lt/step/carry`. This is a defensive fix + diagnostics; the 4BET6I f=1945 death case needs live recordв†’play retest confirmation.

---
 
# v0.1.66 (2026-12-01)
SKC practice checkpoint restore fix for broken objects.

## Fixes
- **Fixed SKC practice checkpoint restore (broken objects)**: SKC `PracticeFix` now re-disables broken objects and syncs `BrokenObjectTracker` on checkpoint restore, matching SKK/Silicate/GucciBot behavior. `BrokenObjectTracker` is also cleared on SKC wipe/reset paths to avoid stale pointers across attempts. This reduces object-state desync risk on move-trigger-heavy levels during practice restore.

---

# v0.1.65 (2026-12-01)
Fast Render throughput improvements and render audio NRT fixes (thanks to Silicate by peony for the audio reference).

## Improvements
- **Improved Fast Render throughput**: xdNako-style `pollEvents` skip in `CCDirector::drawScene` during Fast Render (most frames skip preview/swap; periodic present keeps the window alive). Removed extra fast `mainLoop` iterations that caused high `driveHz` and mostly-empty drive batches.
- **Render stall detection fix**: ring-full encoder stall abort is now wall-clock based (30s real time) instead of hit-count based, preventing false first-render aborts at high driveHz.

## Fixes
- **Fixed render audio A/V stability (Silicate-style NRT)**: FMOD render pump is driven by video PTS; production uses `fmodTime - pumpedSeconds()` so encoder lag does not starve mixer output. Treats `musicID 0` as valid and narrows pre-first-frame GD music reset guards, fixing cases with missing/late/double-start audio and drift/stutter.

---

# v0.1.64 (2026-11-30)
Render audio stability fixes (musicID 0 kick, mixer over-production, music channel lag).

## Fixes
- **Fixed delayed/sharp-cut song start in render (musicID 0)**: render begin no longer treats musicID 0 as unknown, so it performs the immediate audio kick instead of arming a deferred restart that could start the song late. Also removed a duplicate `startMusic()` call in the `m_musicPrepared` render-begin path and fixed music-position lookup to resolve musicID 0.
- **Fixed render audio stutter/repeat/forward shift during encoder stalls**: FMOD render hook now rechecks `fmodTime - time()` each iteration and caps production to the initial pump gap, preventing mixer over-production past `fmodTime` when the encoder drains PCM concurrently. This fixes audible jumps/repeats seen as `mixer/track/encT` running ahead of `fmodT`.
- **Fixed render music channel lag**: render pump now forces `m_allAudioPaused=false` after `FMODAudioEngine::update`, preventing track position from lagging behind the mixer/DSP clock.

## Diagnostics
- Added `track/fmodT/encT` to `[RENDER] av-sync` and audio-block continuity warnings for faster render audio debugging.

---

# v0.1.63 (2026-11-29)
Practice checkpoint restore fix for SKC Record (Silicate parity).

## Fixes
- **Fixed object position after practice restore in SKC Record**: EMS persistent item count map (`m_persistentItemCountMap`) is now restored on practice checkpoint restore, matching Silicate's `applyCheckpoint`. Previously the map was captured in the snapshot but not applied, causing objects moved by triggers (especially Move + Random trigger combos) to end up in the wrong position after a practice restore during recording.
- Reverted `brokenObjects` restore in SKC (stale pointers were breaking Record); kept for SKK where pointers stay valid.

---

# v0.1.62 (2026-11-29)
Render throughput and stability update: faster CUDA/NVENC capture path, render stall diagnostics, and trajectory-sim safety hardening.

## Improvements
- **Improved render throughput (CUDA/NVENC)**: CUDA texture-direct NV12 capture path (skip PBO readback when available), VSync disabled during active render, batch/pool headroom tuning, and Fast Render present throttling/message pumping.
- **Improved NVENC throughput settings**: NVENC first attempt uses `p1` + CBR with explicit low-overhead flags (`rc-lookahead=0`, `bf=0`, `multipass=disabled`, AQ off); unsafe `tune=ll/zerolatency` umbrella removed after stall testing. A/B tests kept `p1+CBR` as best on measured 4K60 case.
- **Render diagnostics**: batch stop-reason breakdown, encoder heartbeat/stall diagnostics, and capture-stall warnings for easier log-based A/B and freeze analysis.

## Fixes
- **Fixed render encoder stall handling**: render aborts faster with clearer diagnostics when encoder stops making progress while capture ring is full.
- **Hardened trajectory simulation safety**: trajectory sim runs on real PlayLayer with GDH-style collision pass only over safe object classes; trigger/pickup/activation side effects are suppressed during simulation.

---

# v0.1.61 (2026-11-29)
Hotfix: practice checkpoint RNG restore for random-trigger levels (SKK/SKC).

## Fixes
- **Fixed random trigger layout after practice checkpoint (SKK/SKC)**: per-object RNG states (`2068/1912/3607`) are now captured and restored with practice checkpoints/boundaries (Silicate-style `advRandStates`), instead of formula-only reseed. Fixes random-trigger/Move-group layout drift reported on SKK and SKC recordings; legacy macros/boundaries without saved states keep formula fallback.
- **SKK3 compatibility**: practice-fix/RNG boundary sections now carry an `advRandStates` tail; older readers still read the fixed part.

---

# v0.1.6 (2026-11-29)
2.1 Physics improvements, SKK seed/RNG determinism fixes, SKK import fix, and Geode v6.1.0 update.

## Improvements
- **Improved 2.1 Physics (BETA)**: further 2.1 Physics refinements and stability improvements.
- **Improved Seed in SKK**: SKK per-object RNG (2068/1912/3607) is now reseeded with the same `advRandomBase` formula on record and playback, including practice-checkpoint boundaries, preventing random-section desync.

## Fixes
- **Fixed SKK import**: fixed SKK3 RLE/import handling for affected macros.

## Compatibility
- **Updated to Geode v6.1.0**: built and packaged against Geode 6.1.0 (GD 2.2091).

---

# v0.1.5 (2026-11-21)
2.1 Physics support (Beta), renderer speedup (CUDA Zero-Copy & Fast Render), Record & Play enhancements for SKK/SKC, GUI fixes, and Geode v6.0.0-beta.1 update.

## New
- **2.1 Physics (BETA)**: toggle in Settings -> Accuracy. Restores authentic GD 2.1 physics: upside-down ship gravity bug, 2D slerp ship rotation, 1.75x vertical velocity flip impulse (gravity portals/orbs/pads), exact 11.18 ring jump height, robot pad high-jump reset, dual repell disable, and isolated clean wave rotation. *Note: this feature is in beta and may occasionally break on specific complex layouts.*
- **Physics 2.1 in Macros**: 2.1 Physics state is serialized and preserved in both SKK (.skk3) and SKC (.skc) macros; foreign imports (RE4, TTRL, legacy Echo, GDR2) automatically recognize and enable 2.1 physics.
- **Fast Render**: renders at maximum uncapped speed (up to 1.28x realtime on 4K 130 Mbps HEVC) by bypassing monitor VSync and window blit while keeping pause menu accessible.
- **CUDA Zero-Copy Interop for Render**: direct VRAM -> NVENC hardware frame transfer without CPU memcpy bottlenecks (`copy = 0.000 ms`).
- **Updated to Geode v6.0.0-beta.1**: full compatibility with the latest Geode beta release.

## Improvements
- **Improved Renderer**: asynchronous audio encoding moved off the main thread, thread priority rebalancing (encoder elevated, mover threads relaxed), movable objects memory reallocation eliminated.
- **Improved SKC and SKK Record & Play**: robust practice checkpoint store/restore synchronization, boundary deduplication, exact header mode reconstruction.

## Fixes
- **Fixed bot menu (GUI)**: dropdown lists (Resolution, Codecs, Fonts) no longer detach or float away when scrolling with mouse wheel or scrollbar; auto-close when scrolling out of bounds or switching tabs.
- **Fixed SKC playback 2.1 physics restoration**: macro header decoder now properly decodes and applies the 2.1 physics flag on playback.

---

# v0.1.41 (2026-11-16)
Record & Play accuracy update for SKK and SKC: checkpoint capture/restore seams, boundary-input deduplication, and full diagnostics.

## Improvements
- **Improved SKK Record & Play (practice seams)**: checkpoint capture/restore now reconciles holds with exactly one boundary input вЂ” no duplicates, no losses; immediate presses apply physics on the same tick, active P2 reseals carry velocity/rotation/dash-ring state, and genuine releases pass through the restore window (verified live: 5/5 seam edges clean, 528/528 inputs dispatched, 0 drift, completion)
- **Improved SKC Record & Play**: input order/prefix stitching across practice checkpoints is preserved; every boundary action is recorded exactly once; provenance of late captures is now logged
- **Improved SKK state tail**: boundary state is resealed after reconciliation, and the per-frame writer (P2/dash-ring) is shared with the ordinary path
- **Full step trace for SKK/SKC**: the record sample is captured even when the step is not batched (batch 0), with a separate capture-phase tick so repeated substeps no longer overwrite the reference state

## Fixes
- **Fixed double-recorded boundary input in SKK** (re-entry): a qualified reconciliation handleButton no longer re-enters the capture hook and duplicates the action
- **Fixed same defect for SKC** (re-entry guard), including death/reset branches and same-tick genuine input
- **Fixed SKSJ sample loss at batch 0** and time-phase mixing in the step trace

---

# v0.1.4 (2026-11-15)
SKC seed & mid-level playback, hitbox/checkpoint fixes, live render monitor, Geode 6.0.0-alpha.2 port (GD 2.2091), menu customization.

## New
- **Attempt seed for SKC**: the RNG seed is now stored in the macro and replayed, giving bit-exact RNG on playback
- **Attempt seed for SKK**: seed is saved in the macro and re-set before every playback attempt
- **Live render monitor**: hear the render mix in real time through the normal audio device while the render runs (new Monitor toggle in the AUDIO section)

## Improvements
- **Improved SKC compression**: further encoder tuning (v5, shake quantized to 31 bits) вЂ” a saved seed can make the file considerably larger, but click data stays minimal
- **Improved Play and Record for SKC and SKK**: checkpoint capture/restore reconciliation, hold-shadow sync, restore-window fixes
- **Improved menu**: theme customization, custom level art (Layout Mode with `<Default Art>`, RGB colors, regular BG) and bug fixes
- **Renderer**: bitrate raised to 300 Mbps, audio fade in/out, live render monitor, audio kick audit
- **Ported to Geode 6.0.0-alpha.2** (GD 2.2091): all 17 binary offset sites verified OK

## Fixes
- **Fixed hitboxes**: separate main/inner player boxes for accurate hitbox overlay
- **Fixed invisible checkpoints in SKK**: checkpoints restored correctly on playback
- **Fixed SKC playback from mid-level**: macros can now start playing not only from the beginning of the level
- **Fixed layout mode**
- **Fixed checkpoint seam physics (BUG-136)**: seam bridge carries prevCollision + collision log + Echo layer across checkpoint restores (with a safety meter)
- **Fixed release suppression window after checkpoint restore (BUG-104)**: genuine releases now pass through the restore window
- **Fixed music desync on render**: audio drift audit tightened

---

# v0.1.3 (2026-11-04)
Timing & accuracy update: Real Time mode, SKC precision overhaul, checkpoint fixes, macro auto-save.

## New
- **Real Time timing mode**: playback can now follow the honest wall-clock frame gap instead of a locked physics delta
- **Lock Delta / Real Time switch in UI**: timing mode is selectable per session from the GUI for both SKK and SKC playback
- **Macro auto-save**: recordings are saved automatically (also fixed: autosave silently did nothing after a game restart)
- **Foreign imports auto-select Real Time**: imported third-party macros automatically switch playback to Real Time
- **Speedhack during render**: speedhack can now be used while a video render is running

## Improvements
- **Improved SKC compression**: LZ phrase prediction + predictor mixing in the range coder (fewer bytes per action on repetitive click patterns)
- **Updated formats**: SKC and SKK format revisions
- **Improved keybinds**: keybinds can now be unbound (no forced defaults)
- **UI polish**: fixed cursor rendering in the UI, macro name/search field placement, menu text cleanup, Open Menu opens the tab view by default

## Fixes
- **Fixed Lock Delta and TPS handling**: deterministic step grid for SKC, honest wall-gap feeding in Real Time
- **Fixed checkpoints for SKK and SKC**: hold bits / jump-buffer mirrors restored correctly on checkpoint restore, lost click pairs after practice stitching fixed, release-suppression window narrowed to no-ops
- **Fixed SKC playback accuracy**: gravity portal flip determinism, dash-stop icon rotation, wall-clock jump timers no longer restored on checkpoints
- **Fixed .echo import** (Echo Bot)
- **Fixed .slc v3 import** (Silicate)
- **Fixed music desync during render**: audio is now bound to the video timeline (measured drift в‰¤ 40 ms)

## Removed
- **ToastyReplay `.ttr3` import support** (ToastyReplay Lite `.ttrl` is still supported)
- **CBS/COS accuracy modes for SKC**: SKC is now vanilla-only (the modes may return in a future update)

---

# v0.1.2 (2026-10-24)
Major feature update introducing the ultra-compressed SKC format, universal third-party replay import, high-performance rendering pipeline, FPS bypass, redesigned trajectory simulation, and extensive customization.

## New
- **Ultra-compressed SKC format (`.skc`)**:
  - New inputs-only macro format using adaptive range coding (~1вЂ“2 bytes per input event) without storing heavy physics states.
  - Supports both recording and playback.
  - *Note: currently in active development / beta; platformer mode may experience desyncs on deaths/checkpoints; CBS and COS accuracy modes are not yet supported for SKC.*
- **Universal Replay Import & Playback**:
  - Full playback support for popular third-party macro formats: Echo (`.echo`), Astral (`.ast`), GucciBot (`.gbr`), GDR2 (MegaHack, EclipseMenu) (`.gdr2`), GDH (`.re4`), Neverhook (`.nhm`), Silicate (`.slc`), ToastyReplay Lite (`.ttrl`), and Xenon (`.xe`).
  - Pure input dispatch: external physics state injections are safely bypassed, allowing GD's native physics engine to simulate the macro deterministically.
- **Custom FPS Bypass**:
  - Added configurable Display FPS target (e.g. 60, 144, 240, 360, up to 1000 FPS) with automatic integration into GD's native custom FPS and vertical sync management.
- **Frame Stepper (Beta)**:
  - Step through physics ticks frame-by-frame using on-screen buttons or dedicated hotkeys for precise frame inspection.
- **Layout Mode**:
  - Added Layout Mode toggle for enhanced visibility and level debugging.
- **Keybinds System**:
  - Dedicated Keybinds screen with fully customizable hotkeys for all primary bot actions (Menu, Record, Play, Clear, Frame Stepper, Trajectory, Hitboxes, Layout Mode, Safe Mode).
- **UI Typography & Font Customization**:
  - Added options to select custom UI fonts and adjust UI Font Scale directly from the Settings tab.
- **Safe Mode**:
  - Added Safe Mode toggle to guard against accidental inputs and unintended state mutations.
- **Dynamic FFmpeg Downloader**:
  - FFmpeg binaries are no longer packed inside the `.geode` file (slimming package size down from hundreds of MBs to ~3 MB).
  - Built-in mirror speed benchmark automatically tests and downloads the required libraries from GitHub on demand.
- **SKK Format Updated (SKK3)**:
  - Added target display FPS field to `.skk` metadata alongside TPS and physics state bundles.

## Improvements & Performance
- **High-Performance Video Render Pipeline**:
  - Hardware encoding optimizations for Intel QSV (`preset=veryfast`, `async_depth=4`), AMD AMF (`quality=speed`, `usage=lowlatency`), and NVIDIA NVENC.
  - Expanded PBO pool to 16 slots with 16-frame ring buffer and fast batch ramp-up (`m_batchLimit=3`, `kGrowStreak=2`).
  - Zero-overhead OpenGL pipeline: eliminated per-frame `glGetError` stalls and redundant synchronous `glGetIntegerv` driver queries.
  - Independent render clock ensuring uniform frame delivery without speed fluctuations.
- **Enhanced TPS Engine**:
  - Improved step-grid midhooks and unified micro-substep accumulator for stable, deterministic execution at any tickrate.
- **Reworked Trajectory Preview (Beta)**:
  - Re-engineered lightweight dual-hypothesis trajectory predictor (Hold / Release).
  - Computation moved from physics ticks to Cocos scene rendering (`TrajectoryDrawNode::visit`), completely eliminating in-game physics lag.
- **Project License**:
  - Official project license updated to **GNU General Public License v3.0 or later** (GPL-3.0-or-later).

## Fixes
- **Windows Cyrillic & Non-ASCII Path Crash**:
  - Replaced MSVC `path.string()` calls with exception-safe UTF-8 conversions (`skk::pathToUtf8`), resolving fatal game crashes on Windows when user profiles or level names contain Cyrillic or non-ASCII characters.
- **UI Visual Glitches & Contrast Polish**:
  - Fixed dark text on disabled action buttons (such as "START RENDER") by making disabled button labels crisp white.
  - Fixed `AUDIO_DEFERRED_WAIT` log spam when leaving levels or canceling renders.
  - Fixed hitboxes toggle triggering on text clicks.
  - Standardized accordion sections (`SPEED`, `NOCLIP`, `FRAME STEPPER`, etc.) with unified metrics, smooth animations, and click-gating.
- Checkpoint restore stability and memory leak prevention during rapid restarts.

---

# v0.1.1 (2026-10-04)
Minor update bringing redesigned modern UI, engine stability fixes and expanded customization.

## New
- **Modern Beta UI enabled by default**: sleek Liquid Glass interface with full
  tab navigation (Record, Assist, Video, Settings), macro library search & management
- **Solid background**: opaque panel mode for the beta UI (default on, configurable
  under Settings в†’ Cosmetics)
- **Assist tab & cosmetics**: wave trail fix section reorganized as Cosmetic
- **Expanded controls**: TPS limit extended up to 1,000,000; Speedhack lower limit
  extended down to 0.01x
- **Accuracy synchronization**: real-time two-way synchronization of CBS and COS
  settings directly with vanilla Geometry Dash options

## Fixes
- Crash on CCDrawNode creation and level exit in hitbox overlay
- Trajectory ghost robot visual glitch on dual mode
- Hitbox overlay affected by game shader effects
- FMOD stream thread crash during normal gameplay and level editing
- Out-of-bounds access on slope collision detection and section traversal
- Automatic Record stop when entering Level Editor

---

# v0.1.0 (2026-09-17)
Initial release of **skkBot2** вЂ” the input-first rewrite of skkBot (SKK3 `.skk` format,
native ImGui menu, bundled video renderer).

## New
- **Input-first macro engine**: records real GD inputs and replays them through GD's
  native path with per-substep (sub-tick) input dispatch
- **LockDelta**: physics-delta freeze (`warp*physicsDt` per substep) + step-grid
  midhooks вЂ” playback verified at 1.00вЂ“1.13 plan/tick, resume window в‰¤17 plans
- **Accuracy levels**: Vanilla / CBS (Click-Between-Steps) with COS helper вЂ” applied
  through vanilla GD mechanics; external accuracy mods (SIP, Click-Between-Frames)
  are blocked via mod.json incompatibilities
- **Triple RNG lock** (shake + teleport + per-object), velocity fix (always on),
  gravity/up-down/dash state correction from player visuals
- **Per-frame persistence-attempt** recording/playback; practice mode; frame stepper
- **Checkpoints**: `PlayerStateBundle` (54 fields) with Rubber-Banding reconcile,
  hold-restore after checkpoint restore
- **SKK3 format**: zstd-22 compression, dense wire v6 (varint/zigzag/XOR, RLE input
  repeats), per-frame delta layout + record RLE, flags for
  anchors/checkpoints/persistence/tpsEvents/perFrame/variance/practiceFix/rngBoundaries
- **Video renderer** (ported from skkBot v0.0.4): FBO + PBO ring, GPU NV12, FFmpeg
  loaded at runtime from the mod bundle, separate "Video Render" window with live
  preview, `.mp4` output
  - Black-screen fix: `dt=1/fps`, `m_started` gate in drawScene, binary TPS-bypass
    patch disabled during recording; tested 1080p@60 (1.52Г—) and 8K@60 (0.44Г—)
  - **Level audio from block 0** (v59.7): FMOD kick cycle
    `startMusic + startMusic(0) + pauseAllAudio/resumeAllAudio` restarts the stopped
    music channel вЂ” verified by two consecutive renders with near-identical audio
    (residual to AAC noise)
- **GUI**: native ImGui menu вЂ” main (Record/Play/Status), Features, Bot Settings,
  Macro List; Render window; menu keybind; accuracy dropdown (Vanilla/CBS); input
  counter with `[chain]` truncation labels
- **Logging**: None/Error/Warn/Info/All levels, console + file, split Record/Play logs

## TPS Bypass
- TPS bypass + anti-SSB, step-grid midhooks, practice-fix P1 (broken-object tracker),
  start-position policy, freeze/exhaustion fix

## Fixes
- Exhaustion freeze after playback pipeline shutdown (`6e9e4c8`)
- Hold buttons not restored after checkpoint restore (`13191a1`)
- T-pose / missing animation after checkpoint restore (`cc598bd`)
- Duplicate SKK3 section on save (OOB write) вЂ” `seenKnown[9]`
- PerFrame V2/V3 read-order mismatch (P2 dying in void) (`e3656c1`)
- Death loop at level restart (`e2d0322`)
- Press-suppression leftover вЂ” only release-suppression kept (`a9cdaa5`)
- Upside-down preview in the Render window (V-flip UVs in ImGui `AddImage`)
- Level audio silence in renders вЂ” FMOD paused-channel restart (v59.7)

## Known issues
- BUG-04: cosmetic spider visual gravity (`m_isUpsideDown`) вЂ” open, cosmetic
- BUG-06: rare teleport/pop on orb arcs during playback вЂ” source identified, realign
  from practice checkpoint still open
- Backward stepping, multi-act recording, autoclicker, trajectory вЂ” on the road-map

---

Thanks to everyone who helped test and improve skkBot
