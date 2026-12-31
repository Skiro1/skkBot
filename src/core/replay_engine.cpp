#include "skkBot.hpp"
#include "version_offsets.hpp"
#include "core/checkpoint_handler.hpp"
#include "core/editor_playback.hpp"
#include "core/gameplay_layer.hpp"
#include "core/hotpath.hpp"
#include "core/physical_keys.hpp"
#include "core/capture_reconciliation.hpp"
#include "core/replay_timing.hpp"
#include "core/step_trace.hpp"
#include "gui/skkbot_gui.hpp"
#include "hacks/autoclicker.hpp"
#include "hacks/dash_spin_fix.hpp"
#include "skc/skc_batch_probe.hpp"
#include "skc/skc_bot.hpp"
#include "hacks/physicsbypass.hpp"

#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/UILayer.hpp>
#include <Geode/cocos/robtop/keyboard_dispatcher/CCKeyboardDispatcher.h>
#include <safetyhook.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <sstream>

#ifdef GEODE_IS_WINDOWS
#include <windows.h>
#endif


namespace skkbot2 {
namespace {
struct PlayerInputTally {
    long long total = 0;
    long long duringPlayback = 0;
    long long duringRecording = 0;
    long long printed = 0;
    long long suppressed = 0;
    static constexpr long long kPrintCap = 40;
};

PlayerInputTally g_playerInput;
}

void notePlayerInput(char const* kind, int key) {
    auto& tally = g_playerInput;
    ++tally.total;

    auto* skkEngine = ReplayEngine::get();
    const bool skkPlaying = skkEngine && skkEngine->engineMode == MODE_EXECUTE;
    const bool skkRecording = skkEngine && skkEngine->engineMode == MODE_CAPTURE;
    auto& skc = skk::skc::Bot::get();
    const bool skcPlaying = skc.isPlaying();
    const bool skcRecording = skc.isRecording();
    const bool skcIgnoring = skc.getIgnoreInputs();

    if (skkPlaying || skcPlaying) {
        ++tally.duringPlayback;
    }
    if (skkRecording || skcRecording) {
        ++tally.duringRecording;
    }

    const bool active = skkPlaying || skcPlaying || skkRecording || skcRecording;
    const bool playing = skkPlaying || skcPlaying;

    const char* verdict =
        key == 27
            ? "GD pauses the game on Escape - playback is frozen in the pause menu"
            : playing
                ? (skcIgnoring
                       ? "during playback, swallowed by Ignore Inputs"
                       : "during playback, NOT ignored - it interleaves with the macro")
                : (active ? "while a run is open but not playing" : "outside a run");

    if (tally.printed < PlayerInputTally::kPrintCap) {
        ++tally.printed;
        skkbot2::log::info(
            "player-input: {} {} (code {}) - {}; press #{} this session "
            "[total {} / playback {} / recording {}]",
            kind, skkbot2::gui::Gui::keyName(key), key, verdict, tally.printed,
            tally.total, tally.duringPlayback, tally.duringRecording);
    } else {
        ++tally.suppressed;
        if (tally.suppressed == 1) {
            skkbot2::log::info(
                "player-input: further individual lines suppressed; the tally "
                "keeps counting and is printed with the session");
        }
    }
}

void dumpPlayerInputTally(char const* reason) {
    auto& tally = g_playerInput;
    if (tally.total == 0) {
        return;
    }
    skkbot2::log::info(
        "player-input tally ({}): {} presses, {} during playback, {} during "
        "recording, {} lines printed, {} suppressed",
        reason, tally.total, tally.duringPlayback, tally.duringRecording,
        tally.printed, tally.suppressed);
    tally = PlayerInputTally {};
}
}

namespace {
    CCArray* gPortalCacheArray = nullptr;
    size_t gPortalCacheCount = 0;
    std::vector<TeleportPortalObject*> gPortalCache;

    static int  gFrameLastTick      = -1;
    static float gFrameLastPx       = 0.f;
    static float gFrameLastPy       = 0.f;
    static float gFrameLastRot      = 0.f;
    static double gFrameLastVy      = 0.0;
    static int  gFrameCount         = 0;

    static int  gTraceWindowEnd     = -1;
    static constexpr int kTraceWindowLen = 40;
    static constexpr float kJumpThresholdPx = 10.0f;
    static constexpr int kRenderDriftReportEveryTicks = 180;

    static void logP1TraceLine(
        const char* tag, int tick,
        float liveX, float liveY, double liveVy, double liveVyb, float liveRot,
        float wantX, float wantY, double wantVy, double wantVyb, float wantRot,
        float dx, float dy, double dVy, double dVyb, float dRot,
        int gravNeg, int ud, int dash, int ringId)
    {
        skkbot2::log::info(
            "[TRC{}] t={} "
            "live=({:.2f},{:.2f}) vy={:.3f} vyb={:.3f} rot={:.1f} | "
            "rec=({:.2f},{:.2f}) vy={:.3f} vyb={:.3f} rot={:.1f} | "
            "Δ=({:.2f},{:.2f}) Δvy={:.3f} Δvyb={:.3f} Δrot={:.1f} | "
            "g={} u={} d={} r={}",
            tag, tick,
            liveX, liveY, liveVy, liveVyb, liveRot,
            wantX, wantY, wantVy, wantVyb, wantRot,
            dx, dy, dVy, dVyb, dRot,
            gravNeg, ud, dash, ringId);
    }
}

static void prePhyWarmPortalCache(GJBaseGameLayer* playLayer) {
    auto* objects = playLayer ? playLayer->m_objects : nullptr;
    if (!objects) {
        gPortalCacheArray = nullptr;
        gPortalCacheCount = 0;
        return;
    }
    if (gPortalCacheArray == objects &&
        gPortalCacheCount == static_cast<size_t>(objects->count())) {
        return;
    }
    gPortalCacheArray = objects;
    gPortalCacheCount = static_cast<size_t>(objects->count());
    gPortalCache.clear();
    gPortalCache.reserve(64);
    for (int i = 0; i < objects->count(); ++i) {
        auto* tp = dynamic_cast<TeleportPortalObject*>(objects->objectAtIndex(i));
        if (tp) {
            gPortalCache.push_back(tp);
        }
    }
    skkbot2::log::info("prePhyPin portal cache rebuilt: objects={} portals={}", objects->count(), gPortalCache.size());
}

void refreshRngState(bool isRestart = false);

namespace {
    bool g_perFrameReleaseSync = false;
    bool g_perFramePressSync = false;

    bool g_diagInVanillaHandleButton = false;

    cocos2d::CCPoint g_substepP1Position = { 0.f, 0.f };
    cocos2d::CCPoint g_substepP2Position = { 0.f, 0.f };
    float g_substepRotationDelta = 0.0f;
    bool g_substepP1Split = false;
    bool g_substepP2Split = false;

    namespace tick_util {
        int current(GJBaseGameLayer* layer, ReplayEngine* engine) {
            auto* playLayer = PlayLayer::get();
            GJBaseGameLayer* active = playLayer ? static_cast<GJBaseGameLayer*>(playLayer) : layer;
            if (!active) return 0;
            if (engine && engine->stepClock) {
                return std::max(0, engine->stepPairCount + 1);
            }
            int tick = static_cast<int>(active->m_gameState.m_levelTime * engine->runtimeTickRate());
            return std::max(0, tick + 1);
        }
    }

    static void logFirstPlaybackInput(ReplayEngine* engine, int inputTick,
                                      int referenceTick, double levelTime,
                                      size_t index, size_t total) {
        if (engine->playbackFirstInputReported) {
            return;
        }
        engine->playbackFirstInputReported = true;
        skkbot2::log::info(
            "[PLAY-START] first macro input dispatched: input.tick={} refTick={} "
            "levelTime={:.4f}s idx={}/{} - positive (inputTick - refTick) is the "
            "macro's lede; compare with [START-WIN] for the attempt-start freeze",
            inputTick, referenceTick, levelTime, index, total);
    }

    static bool resolveFlipState() {
        auto* playLayer = PlayLayer::get();
        if (!playLayer) return GameManager::get()->getGameVariable("0010");
        if (playLayer->m_levelSettings->m_platformerMode) return false;
        return GameManager::get()->getGameVariable("0010");
    }

    class DeferredDispatcher {
        GJBaseGameLayer* layer;
        ReplayEngine* engine;
        int currentTick;
        bool twoPlayers;
    public:
        DeferredDispatcher(GJBaseGameLayer* l, ReplayEngine* e, int tick)
            : layer(l), engine(e), currentTick(tick),
              twoPlayers(l->m_levelSettings->m_twoPlayerMode) {}

        bool tryFireMain(int playerSlot) {
            if (engine->deferredInputTick[playerSlot] != currentTick) return false;
            engine->deferredInputTick[playerSlot] = -1;
            bool player2 = twoPlayers ? (playerSlot == 0) : false;
            bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            layer->GJBaseGameLayer::handleButton(true, 1, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            return true;
        }

        bool tryFireMainRelease(int playerSlot) {
            if (engine->deferredReleaseA[playerSlot] != currentTick) return false;
            engine->deferredReleaseA[playerSlot] = -1;
            bool player2 = twoPlayers ? (playerSlot == 0) : false;
            bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            layer->GJBaseGameLayer::handleButton(false, 1, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            return true;
        }

        bool tryFireLateralRelease(int playerSlot, int buttonSlot) {
            if (engine->deferredReleaseB[playerSlot][buttonSlot] != currentTick) return false;
            engine->deferredReleaseB[playerSlot][buttonSlot] = -1;
            bool player2 = twoPlayers ? (playerSlot == 0) : false;
            bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            layer->GJBaseGameLayer::handleButton(false, buttonSlot == 0 ? 2 : 3, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            return true;
        }
    };

    static bool hasDualPlaybackContext(GJBaseGameLayer* playLayer) {
        return playLayer && (playLayer->m_gameState.m_isDualMode || playLayer->m_levelSettings->m_twoPlayerMode);
    }

    static int deferredSlotForPlayer(bool twoPlayerMode, bool player2) {
        return twoPlayerMode ? static_cast<int>(!player2) : 0;
    }

    static bool keepSecondPlayerSlot(GJBaseGameLayer* layer) {
        return layer && (layer->m_levelSettings->m_twoPlayerMode || layer->m_gameState.m_isDualMode);
    }

    static bool isTrackedHoldButton(int button) {
        return button >= 1 && button <= 3;
    }

    static float clampSubstepOffset(float offset) {
        if (!std::isfinite(offset)) {
            return 0.0f;
        }
        return std::clamp(offset, 0.0f, 1.0f);
    }

    static void clearCollisionLog(PlayerObject* player) {
        if (!player) {
            return;
        }

        player->m_collisionLogTop->removeAllObjects();
        player->m_collisionLogBottom->removeAllObjects();
        player->m_collisionLogLeft->removeAllObjects();
        player->m_collisionLogRight->removeAllObjects();
        player->m_lastCollisionLeft = -1;
        player->m_lastCollisionRight = -1;
        player->m_lastCollisionBottom = -1;
        player->m_lastCollisionTop = -1;
    }

    static bool shouldSplitQueuedSubsteps(PlayerObject* player) {
        if (!player) {
            return false;
        }

        return player->m_isOnGround
            || player->m_touchingRings->count() > 0
            || player->m_isDashing
            || player->m_isDart
            || player->m_isBird
            || player->m_isShip
            || player->m_isSwing;
    }

    static bool shouldBlockDeferredCapture(
        GJBaseGameLayer* layer,
        ReplayEngine* engine,
        int button,
        bool hold,
        bool player2,
        int tick
    ) {
        if (engine->skipTickIndex != -1 && hold) {
            return true;
        }

        if (button != 1) {
            return false;
        }

        int playerIndex = deferredSlotForPlayer(layer->m_levelSettings->m_twoPlayerMode, player2);
        bool delayedInputQueued = engine->deferredInputTick[playerIndex] != -1;
        bool delayedReleaseQueued = engine->deferredReleaseA[playerIndex] != -1;

        if (!delayedInputQueued && engine->skipActionTick != tick && !delayedReleaseQueued) {
            return false;
        }

        bool resumedPlayer2 = keepSecondPlayerSlot(layer) ? player2 : false;
        int resumedSlot = resumedPlayer2 ? 1 : 0;

        if (hold && engine->isCheckpointHoldResumed(resumedSlot, button)) {
            return true;
        }
        if (engine->skipActionTick >= tick) {
            engine->deferredInputTick[playerIndex] = engine->skipActionTick + 1;
        }
        return true;
    }

    static void resetQueuedSubstepVisualState() {
        g_substepP1Split = false;
        g_substepP2Split = false;
        g_substepRotationDelta = 0.0f;
    }
}

void ReplayEngine::dispatchQueuedSubstepInput(PlayLayer* playLayer, QueuedSubstepInput const& input) {
    if (!playLayer) {
        return;
    }

    bool player2 = input.player2;
    if (input.macroInput && resolveFlipState()) {
        player2 = !player2;
    }

    if (input.macroInput) {
        bool previousSubstepMacroDispatch = substepMacroDispatch;
        substepMacroDispatch = true;
        playLayer->GJBaseGameLayer::handleButton(input.pressed, input.button, player2);
        substepMacroDispatch = previousSubstepMacroDispatch;
        if (!simulatingPath) {
            triggerAudio(player2, input.button, input.pressed);
        }
        return;
    }

    auto* ac = Autoclicker::get();
    bool previousAutoclickerInput = ac->isAutoclickerInput;
    float previousCaptureOffset = substepCaptureOffset;
    ac->isAutoclickerInput = true;
    substepCaptureOffset = input.offset;
    playLayer->handleButton(input.pressed, input.button, player2);
    substepCaptureOffset = previousCaptureOffset;
    ac->isAutoclickerInput = previousAutoclickerInput;
}

void ReplayEngine::simulateQueuedSubstepTick(
    PlayLayer* playLayer,
    PlayerObject* player1,
    PlayerObject* player2,
    float stepDelta,
    std::deque<QueuedSubstepSegment>& segments,
    std::function<void(QueuedSubstepInput const&)> dispatchOverride
) {
    if (!playLayer || !player1 || segments.empty()) {
        return;
    }

    bool isDual = player2 && (playLayer->m_gameState.m_isDualMode || playLayer->m_levelSettings->m_twoPlayerMode);

    g_substepP1Position = player1->getPosition();
    g_substepP2Position = player2 ? player2->getPosition() : cocos2d::CCPoint { 0.f, 0.f };
    g_substepP1Split = shouldSplitQueuedSubsteps(player1);
    g_substepP2Split = isDual && shouldSplitQueuedSubsteps(player2);

    substepMidStep = true;

    while (!segments.empty()) {
        auto segment = segments.front();
        segments.pop_front();

        if (segment.hasActionAfter && !segment.endStep && segment.deltaFactor <= 0.0f) {
            if (dispatchOverride) {
                dispatchOverride(segment.actionAfter);
            } else {
                dispatchQueuedSubstepInput(playLayer, segment.actionAfter);
            }
            continue;
        }

        float substepDelta = stepDelta * std::max(0.0f, segment.deltaFactor);
        g_substepRotationDelta = substepDelta;

        if (g_substepP1Split) {
            player1->PlayerObject::update(substepDelta);
            if (!segment.endStep) {
                if (!player1->m_isOnSlope || player1->m_isDart) {
                    playLayer->checkCollisions(player1, 0.0f, true);
                } else {
                    playLayer->checkCollisions(player1, stepDelta, true);
                }
                player1->PlayerObject::updateRotation(substepDelta);
                clearCollisionLog(player1);
            }
        } else if (segment.endStep) {
            player1->PlayerObject::update(stepDelta);
        }

        if (isDual && player2) {
            if (g_substepP2Split) {
                player2->PlayerObject::update(substepDelta);
                if (!segment.endStep) {
                    if (!player2->m_isOnSlope || player2->m_isDart) {
                        playLayer->checkCollisions(player2, 0.0f, true);
                    } else {
                        playLayer->checkCollisions(player2, stepDelta, true);
                    }
                    player2->PlayerObject::updateRotation(substepDelta);
                    clearCollisionLog(player2);
                }
            } else if (segment.endStep) {
                player2->PlayerObject::update(stepDelta);
            }
        }

        if (segment.hasActionAfter) {
            if (dispatchOverride) {
                dispatchOverride(segment.actionAfter);
            } else {
                dispatchQueuedSubstepInput(playLayer, segment.actionAfter);
            }
        }

        if (segment.endStep) {
            break;
        }
    }

    substepMidStep = false;
    substepCaptureOffset = -1.0f;
}

namespace {
static int g_deferTeleportToGdTick = -1;

inline void pinPlayerPosition(PlayerObject* player, cocos2d::CCPoint const& pos) {
    if (!player) {
        return;
    }
    player->setPosition(pos);
    player->m_position = pos;
}


struct PinStageProbe {
    int tick = -1;
    float preY = 0.f;
    float preMPosY = 0.f;
    float pinY = 0.f;
    float postY = 0.f;
    float postMPosY = 0.f;
    float frameInY = 0.f;
    float frameInMPosY = 0.f;
    float frameOutY = 0.f;
    float frameOutMPosY = 0.f;
    int updN = 0;
    float updInY[2] = {0.f, 0.f};
    float updInMPosY[2] = {0.f, 0.f};
    float updOutY[2] = {0.f, 0.f};
    float updOutMPosY[2] = {0.f, 0.f};
    bool pinSeen = false;
    int pfIdx = -1;
    int pfTick = -1;
};

PinStageProbe g_pinStage;
int g_pinStageForceLeft = 0;
}

namespace skk::trajectory { bool isSimulating(); }

class $modify(MacroEngineBaseLayer, GJBaseGameLayer) {
    struct Fields {
        bool macroInput = false;
        std::vector<PlayerButtonCommand> queueMirror;
        bool drainingQueue = false;
        std::vector<GameObject*> portalProbeInstances;
        bool portalProbeInit = false;
    };

    bool resolvePlaybackPlayer2(bool player2) {
        auto* engine = ReplayEngine::get();
        if (!engine || !engine->skMode) {
            if (resolveFlipState()) {
                player2 = !player2;
            }
        }

        return player2 && keepSecondPlayerSlot(this);
    }

    bool shouldUseInputOnlySkPlayback() {
        return false;
    }

    bool shouldUseInputOnlyGDRPlayback() {
        auto* engine = ReplayEngine::get();
        return engine &&
            engine->engineMode == MODE_EXECUTE &&
            !engine->skMode &&
            engine->activeMacro &&
            !engine->activeMacro->inputs.empty() &&
            engine->activeMacro->anchors.empty() &&
            ReplayEngine::runtimeAccuracyModeFor(engine->activeMacro->accuracyMode) != AccuracyMode::CBS;
    }

    void processInputOnly(bool shouldUse, std::function<void(int)> dispatch) {
        if (!shouldUse) return;
        int progress = static_cast<int>(m_gameState.m_currentProgress / 2);
        bool prev = m_fields->macroInput;
        m_fields->macroInput = true;
        dispatch(progress);
        m_fields->macroInput = prev;
    }

    void dispatchImmediatePlaybackAction(int tick, int button, bool down, bool player2,
                                         float stepOffset = 0.0f) {
        auto* engine = ReplayEngine::get();
        if (tick == engine->respawnTickIndex) {
            return;
        }

        const bool rawPlayer2 = player2;
        player2 = resolvePlaybackPlayer2(player2);

        AccuracyMode accMode = engine->skMode
            ? (engine->activeSk ? engine->activeSk->accuracyMode : engine->selectedAccuracyMode)
            : (engine->activeMacro ? engine->activeMacro->accuracyMode : engine->selectedAccuracyMode);

        if (static_cast<int>(tick) < gTraceWindowEnd) {
            auto* trcPlayLayer = PlayLayer::get();
            skkbot2::log::info("[TRC IN ] t={} button={} pressed={} p2param={} p2resolved={} posBefore=({:.1f},{:.1f})",
                tick, button, down ? 1 : 0, rawPlayer2 ? 1 : 0, player2 ? 1 : 0,
                trcPlayLayer && trcPlayLayer->m_player1 ? trcPlayLayer->m_player1->getPositionX() : 0.f,
                trcPlayLayer && trcPlayLayer->m_player1 ? trcPlayLayer->m_player1->getPositionY() : 0.f);
        } else {
            skkbot2::log::debug("play input: tick={} button={} pressed={} p2param={} p2resolved={}",
                tick, button, down ? 1 : 0, rawPlayer2 ? 1 : 0, player2 ? 1 : 0);
        }
        m_fields->macroInput = true;
        GJBaseGameLayer::handleButton(down, button, player2);
        m_fields->macroInput = false;
        engine->triggerAudio(player2, button, down);
        if (button >= 1 && button <= 3 && !m_fields->drainingQueue) {
            PlayerButtonCommand command = {};
            command.m_button = static_cast<PlayerButton>(button);
            command.m_isPush = down;
            command.m_isPlayer2 = player2;
            command.m_timestamp = m_timestamp;
            m_fields->queueMirror.push_back(command);
        }
    }

    void dispatchQueuedSubstepInput(QueuedSubstepInput const& input) {
        auto* engine = ReplayEngine::get();
        auto* playLayer = PlayLayer::get();
        if (!engine || !playLayer) {
            return;
        }
        engine->dispatchQueuedSubstepInput(playLayer, input);
    }

    void queueAutoclickerInputs() {
        auto* engine = ReplayEngine::get();
        auto* ac = Autoclicker::get();
        if (!engine || !ac->enabled || engine->engineMode == MODE_EXECUTE) {
            return;
        }

        std::vector<QueuedSubstepInput> queued;
        if (ac->isTimedMode()) {
            if (engine->engineMode == MODE_CAPTURE) {
                return;
            }

            auto actions = ac->buildTimedTickActions(engine->runtimeTickRate());
            queued.reserve(actions.size());
            for (auto const& action : actions) {
                queued.push_back({
                    clampSubstepOffset(action.offset),
                    1,
                    action.player2,
                    action.pressed,
                    false
                });
            }
        } else {
            auto actions = ac->processTick();
            if (actions.p1Fire) {
                queued.push_back({ 0.0f, 1, false, actions.p1Press, false });
            }
            if (actions.p2Fire) {
                queued.push_back({ 0.0f, 1, true, actions.p2Press, false });
            }
        }

        engine->armQueuedSubstepTick(std::move(queued));
    }

    int checkCollisions(PlayerObject* object, float dt, bool ignoreDamage) {
        int const result = GJBaseGameLayer::checkCollisions(object, dt, ignoreDamage);
        if (skk::trajectory::isSimulating()) {
            return result;
        }
        auto* engine = ReplayEngine::get();
        if (!engine || engine->engineMode != MODE_EXECUTE || !engine->skMode
            || !engine->perFrameReconciliation || engine->substepMidStep
            || engine->simulatingPath) {
            return result;
        }
        auto* pl = PlayLayer::get();
        if (!pl || static_cast<GJBaseGameLayer*>(this) != static_cast<GJBaseGameLayer*>(pl) || !object) {
            return result;
        }
        int const effectiveTick = tick_util::current(this, engine) + engine->tickOffset;
        if (engine->postCollisionPinTick != effectiveTick) {
            return result;
        }
        auto repin = [&](PlayerObject* p, float x, float y, double vy, double vyb, bool onG, char const* who) {
            float const dx = p->getPositionX() - x;
            float const dy = p->getPositionY() - y;
            float const d2 = dx * dx + dy * dy;
            if (d2 <= 0.25f) {
                return;
            }
            constexpr float kClampDist2 = 20.0f * 20.0f;
            bool const clampDisturbed = d2 > kClampDist2;
            if (clampDisturbed) {
                skkbot2::log::info("postCollision repin {} (clamp): tick={} cur=({:.1f},{:.1f})->pin({:.1f},{:.1f}) dist={:.1f}",
                    who, effectiveTick, p->getPositionX(), p->getPositionY(), x, y, std::sqrt(d2));
                p->m_isOnGround = onG;
            }
            pinPlayerPosition(p, { x, y });
            p->m_yVelocity = vy;
            p->m_yVelocityBeforeSlope = vyb;
        };
        if (engine->postCollisionPinP1 && object == m_player1) {
            repin(object, engine->postCollisionPinP1x, engine->postCollisionPinP1y,
                engine->postCollisionPinP1vy, engine->postCollisionPinP1vyb, engine->postCollisionPinP1onG, "P1");
        } else if (engine->postCollisionPinP2 && object == m_player2) {
            repin(object, engine->postCollisionPinP2x, engine->postCollisionPinP2y,
                engine->postCollisionPinP2vy, engine->postCollisionPinP2vyb, engine->postCollisionPinP2onG, "P2");
        }
        return result;
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto* engine = ReplayEngine::get();
        auto* playLayer = PlayLayer::get();

        if (!playLayer && !skk::gameplay::isEditorPlaytest()) {
            skkbot2::step_trace::finish();
            return GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        }

        if (engine->stepClock) {
            if (skk::gameplay::isEditorPlaytest()) {
                engine->stepPairFrac += static_cast<double>(dt) * engine->runtimeTickRate();
                int whole = static_cast<int>(engine->stepPairFrac);
                engine->stepPairFrac -= static_cast<double>(whole);
                engine->stepPairCount += whole;
            } else {
                ++engine->stepPairCount;
            }
        }

        if (skk::gameplay::isEditorPlaytest() &&
            engine->engineMode == MODE_EXECUTE && !engine->startPosActive) {
            skk::editor::attemptPlaytestArm(this, engine);
        }

        if (skk::gameplay::isEditorPlaytest()) {
            static double sLast = 0.0;
            static int sCalls = 0;
            static float sAccumDt = 0.0f;
            static double sAccumLt = 0.0;
            static int sLastTick = 0;
            if (sCalls == 0) {
                sLast = ReplayEngine::wallClockSeconds();
                sLastTick = engine->stepPairCount;
            }
            ++sCalls;
            sAccumDt += dt;
            sAccumLt += m_gameState.m_levelTime;
            if (sCalls >= 240) {
                const double now = ReplayEngine::wallClockSeconds();
                const double wall = now - sLast;
                const double pps = wall > 0.0 ? static_cast<double>(sCalls) / wall : 0.0;
                const int tickDelta = engine->stepPairCount - sLastTick;
                skkbot2::log::info(
                    "EDITOR cadence: {} calls in {:.3f}s = {:.1f} processCommands/s | "
                    "sum(dt)={:.4f}s avgDt={:.7f} | tickDelta={} ({} ticks/s) lt={:.4f}",
                    sCalls, wall, pps, sAccumDt,
                    sAccumDt / static_cast<float>(sCalls),
                    tickDelta, wall > 0.0 ? static_cast<double>(tickDelta) / wall : 0.0,
                    sAccumLt);
                sCalls = 0;
                sAccumDt = 0.0f;
                sAccumLt = 0.0;
            }
        }

        const bool activeMode = engine->engineMode == MODE_CAPTURE ||
                                engine->engineMode == MODE_EXECUTE;
        const bool skcActive = skk::skc::Bot::get().isRecording() ||
                               skk::skc::Bot::get().isPlaying();
        const bool anyActive = activeMode || skcActive;
        if (anyActive) {
            static int sHbCounter = 0;
            if ((++sHbCounter % 480) == 0) {
                skkbot2::log::info(
                    "[HB] tick={} levelTime={:.4f} skkMode={} skc={} dead={} pl={}",
                    engine->stepPairCount, m_gameState.m_levelTime,
                    static_cast<int>(engine->engineMode),
                    skk::skc::Bot::get().isRecording() ? 1
                        : skk::skc::Bot::get().isPlaying() ? 2 : 0,
                    playLayer ? (playLayer->m_playerDied ? 1 : 0) : -1,
                    playLayer ? 1 : 0);
                skkbot2::Logger::get().flush();
            }
        }
        {
            static int sHbLastProgress = -1;
            static int sHbDense = 0;
            const int progress = static_cast<int>(m_gameState.m_currentProgress / 2);
            if (anyActive && progress < sHbLastProgress) sHbDense = 900;
            sHbLastProgress = progress;
            if (anyActive && sHbDense > 0) {
                --sHbDense;
                skkbot2::log::info("[HBd] tick={} prog={} dead={} half={} last={} dt={:.6f}",
                    engine->stepPairCount, progress,
                    playLayer ? (playLayer->m_playerDied ? 1 : 0) : -1,
                    isHalfTick ? 1 : 0, isLastTick ? 1 : 0, (double)dt);
                skkbot2::Logger::get().flush();
            }
        }
        const bool budgetProbe = engine->substepProbe > 0 && activeMode;
        if (engine->probeAroundTick < 0 && engine->probeAroundTicks.empty() && anyActive) {
            static bool sProbeTickRead = false;
            if (!sProbeTickRead) {
                sProbeTickRead = true;
                const std::string list = geode::Mod::get()->getSavedValue<std::string>(
                    "skc-probe-ticks", "");
                std::string cur;
                for (size_t i = 0; i <= list.size(); ++i) {
                    if (i == list.size() || list[i] == ',' || list[i] == ';') {
                        if (!cur.empty()) {
                            try {
                                engine->probeAroundTicks.push_back(std::stoi(cur));
                            } catch (...) {}
                            cur.clear();
                        }
                    } else if (list[i] >= '0' && list[i] <= '9') {
                        cur.push_back(list[i]);
                    }
                }
                const int64_t saved = geode::Mod::get()->getSavedValue<int64_t>(
                    "skc-probe-tick", -1);
                if (saved >= 0) {
                    engine->probeAroundTick = static_cast<int>(saved);
                    engine->probeAroundTicks.push_back(static_cast<int>(saved));
                }
                if (!engine->probeAroundTicks.empty()) {
                    std::string joined;
                    for (int t : engine->probeAroundTicks) {
                        if (!joined.empty()) joined += ",";
                        joined += std::to_string(t);
                    }
                    skkbot2::log::info(
                        "[SKC] window probe armed at ticks [{}] (skc-probe-ticks/skc-probe-tick)",
                        joined);
                }
            }
        }
        bool windowProbe = false;
        int probeTick = 0;
        if ((!engine->probeAroundTicks.empty() || engine->probeAroundTick >= 0) && anyActive) {
            probeTick = tick_util::current(this, engine);
            for (int center : engine->probeAroundTicks) {
                if (std::abs(probeTick - center) <= 24) {
                    windowProbe = true;
                    break;
                }
            }
        }
        if (budgetProbe) {
            --engine->substepProbe;
        }
        skkbot2::skcprobe::noteStep();
        if (budgetProbe || windowProbe) {
            const char* modeLabel =
                skcActive ? (skk::skc::Bot::get().isRecording() ? "rec-skc"
                                                               : "play-skc")
                          : (engine->engineMode == MODE_CAPTURE ? "rec-skk"
                                                                : "play-skk");
            if (!m_fields->portalProbeInit) {
                m_fields->portalProbeInit = true;
                if (m_objects) {
                    for (int i = 0; i < m_objects->count(); ++i) {
                        auto* obj = static_cast<GameObject*>(m_objects->objectAtIndex(i));
                        if (obj && obj->m_objectID == 2926)
                            m_fields->portalProbeInstances.push_back(obj);
                    }
                }
                skkbot2::log::info("[SKC] portal-2926 instances collected: n={}",
                                   m_fields->portalProbeInstances.size());
            }
            GameObject* probePortal = nullptr;
            {
                const float px = m_player1 ? m_player1->getPositionX() : 0.0f;
                float bestDist = 1e9f;
                for (auto* inst : m_fields->portalProbeInstances) {
                    if (!inst) continue;
                    const float d = std::fabs(inst->getPositionX() - px);
                    if (d < bestDist) { bestDist = d; probePortal = inst; }
                }
            }
            skkbot2::log::info(
                "substep probe{}: mode={} half={} last={} dt={:.7f} lt={:.7f} "
                "ltTicks={:.4f} step={} tick={} batch={} fdt={:.7f} "
                "vy={:.4f} nx={:.3f} ny={:.3f} mx={:.3f} my={:.3f} "
                "gx={:.3f} gy={:.3f} rminy={:.3f} rmaxy={:.3f} "
                "sfg={} shh={} upy={:.3f} pY={:.3f} maxPY={:.3f} minPY={:.3f} "
                "portal={}:px={:.3f} py={:.3f} ps={:.4f} pr={:.4f}",
                windowProbe ? "[win]" : "",
                modeLabel,
                isHalfTick, isLastTick, dt, m_gameState.m_levelTime,
                m_gameState.m_levelTime * engine->runtimeTickRate(), m_currentStep, probeTick,
                skkbot2::skcprobe::g_batchStep, skkbot2::skcprobe::g_frameDt,
                m_player1 ? static_cast<double>(m_player1->m_yVelocity) : -1.0,
                m_player1 ? m_player1->getPosition().x : -1.0,
                m_player1 ? m_player1->getPosition().y : -1.0,
                m_player1 ? m_player1->m_position.x : -1.0,
                m_player1 ? m_player1->m_position.y : -1.0,
                m_player1 ? m_player1->m_positionX : -1.0,
                m_player1 ? m_player1->m_positionY : -1.0,
                m_player1 ? m_player1->getObjectRect().getMinY() : -1.0,
                m_player1 ? m_player1->getObjectRect().getMaxY() : -1.0,
                m_player1 ? m_player1->m_stateFlipGravity : -1,
                m_player1 ? m_player1->m_stateHitHead : -1,
                static_cast<double>(m_gameState.m_unkUint17),
                static_cast<double>(m_gameState.m_portalY),
                static_cast<double>(getMaxPortalY()),
                static_cast<double>(getMinPortalY()),
                probePortal ? probePortal->m_objectID : 0,
                probePortal ? static_cast<double>(probePortal->getPositionX()) : -1.0,
                probePortal ? static_cast<double>(probePortal->getPositionY()) : -1.0,
                probePortal ? static_cast<double>(probePortal->getScale()) : -1.0,
                probePortal ? static_cast<double>(probePortal->getRotation()) : -1.0);
            if (auto* movers = m_objectsToMove) {
                uint64_t moversHash = movers->count();
                long long firstId = -1;
                double fx = 0.0, fy = 0.0;
                for (int i = 0; i < movers->count() && i < 96; ++i) {
                    auto* obj = static_cast<GameObject*>(movers->objectAtIndex(i));
                    if (!obj) continue;
                    const long long id = obj->m_objectID;
                    if (i == 0) {
                        firstId = id;
                        fx = obj->getPositionX();
                        fy = obj->getPositionY();
                    }
                    uint64_t mix = static_cast<uint64_t>(id) ^
                        (static_cast<uint64_t>(std::llround(obj->getPositionX() * 4.0)) << 20) ^
                        (static_cast<uint64_t>(std::llround(obj->getPositionY() * 4.0)) << 40) ^
                        (static_cast<uint64_t>(std::llround(obj->getRotation() * 4.0)) << 56);
                    moversHash = moversHash * 1000003ULL + mix;
                }
                skkbot2::log::info(
                    "movers probe{}: tick={} n={} h={:016X} first={}@({:.2f},{:.2f})",
                    windowProbe ? "[win]" : "", probeTick, movers->count(), moversHash,
                    firstId, fx, fy);
            }
        }

        refreshRngState();

        int tick = tick_util::current(this, engine);
        double processSliceTimestamp = m_timestamp + static_cast<double>(std::max(0.0f, dt));

        if (engine->engineMode == MODE_EXECUTE && engine->activeSk) {
            auto const& boundaries = engine->activeSk->rngBoundaries;
            while (engine->nextBoundaryIndex < boundaries.size()) {
                auto const& boundary = boundaries[engine->nextBoundaryIndex];
                if (boundary.tick > tick) {
                    break;
                }
                uint32_t seedSalt = (engine->activeSk && engine->activeSk->rngSeed != 0)
                    ? engine->activeSk->rngSeed : engine->rngSeedVal;
                skk::applyRngBoundaryReseed(boundary.primary, boundary.teleport,
                                           seedSalt, boundary.progress,
                                           boundary.advRandStates);
                skk::shakeStateSet(boundary.shake);
                skkbot2::log::info("rng boundary applied: tick={} progress={} live(0x{:X},0x{:X}) shake=0x{:X} advStates={} advBase={}",
                    boundary.tick, boundary.progress,
                    boundary.primary, boundary.teleport, boundary.shake,
                    boundary.advRandStates.size(),
                    skk::advRandomBase(seedSalt, boundary.progress));
                ++engine->nextBoundaryIndex;
            }
        }
        if (engine->shouldResetAfterPersistencePlaybackDeath(playLayer)) {
            if (m_levelSettings->m_platformerMode) {
                return playLayer->resetLevelFromStart();
            }
            return playLayer->resetLevel();
        }

        AccuracyMode playbackAccuracy = ReplayEngine::runtimeAccuracyModeFor(engine->activeMacroAccuracyMode());
        bool timedPlayback = engine->engineMode == MODE_EXECUTE && usesTimedAccuracy(playbackAccuracy);
        bool newTick = tick != engine->lastTickIndex;

        if (newTick) {
            engine->prevTickStartTimestamp = engine->tickStartTimestamp;
            engine->prevTickStartWallTime = engine->tickStartWallTime;
            engine->tickStartStep = m_currentStep;
            engine->tickStartTimestamp = m_timestamp;
            engine->tickStartWallTime = ReplayEngine::wallClockSeconds();
            engine->clearQueuedSubstepState();
            queueAutoclickerInputs();
        }

        int stepDelta = std::max(0, m_currentStep - engine->tickStartStep);

        if (newTick && tick <= 1) {
            gFrameLastTick = -1;
            gTraceWindowEnd = -1;
        }

        auto computeAndGuard = [&]() -> std::optional<int> {
            if (engine->engineMode != MODE_DISABLED) {
                if (tick > 2 && engine->initialRun && engine->hasMacro()) {
                    engine->initialRun = false;
                    engine->suppressInitialRunReset = false;
                }

                if (skk::replay_timing::shouldSkipRepeatedProcessSlice(
                    timedPlayback,
                    engine->lastTickIndex,
                    tick,
                    engine->hasMacro(),
                    engine->lastStepDelta,
                    stepDelta,
                    engine->lastProcessSliceTimestamp,
                    processSliceTimestamp
                )) {
                    if (++engine->processSliceSkips % 240 == 1) {
                        skkbot2::log::info("process-slice skip #{}: tick={} stepDelta={} ts={:.6f} lastTs={:.6f}",
                            engine->processSliceSkips, tick, stepDelta,
                            processSliceTimestamp, engine->lastProcessSliceTimestamp);
                    }
                    return std::nullopt;
                }
            }
            return tick;
        };

        auto handleRecordingPhase = [&](int t) {
            if (!newTick) return;
            if (engine->hasMacro() && engine->levelRestarting && !m_levelEndAnimationStarted) {
                return;
            }
            captureTick(t);
        };

        auto handlePlaybackPhase = [&](int t) {
            if (newTick && engine->hasMacro() && engine->levelRestarting && !m_levelEndAnimationStarted) {
                return;
            }
            executeTick(t, stepDelta);
        };

        auto tickOpt = computeAndGuard();
        if (!tickOpt) {
            auto syncPhysicalHolds = [&, layer = static_cast<GJBaseGameLayer*>(playLayer)](PlayerObject* player) {
                if (!player) return;
#ifdef GEODE_IS_WINDOWS
                auto& hb = player->m_holdingButtons;

                bool isP2 = (player == m_player2);
                bool blocked = player->m_controlsDisabled;
                auto mode = currentPhysicalHoldMode(layer);

                bool jumpHeld = physicalHoldActive(mode, 1, isP2, blocked);
                bool jumpMap = hb.count(1) && hb[1];
                if (jumpHeld && !jumpMap) {
                    player->pushButton(PlayerButton::Jump);
                } else if (!jumpHeld && jumpMap) {
                    player->releaseButton(PlayerButton::Jump);
                }

                bool leftHeld = physicalHoldActive(mode, 2, isP2, blocked);
                bool leftMap = hb.count(2) && hb[2];
                if (leftHeld && !leftMap) {
                    player->pushButton(PlayerButton::Left);
                } else if (!leftHeld && leftMap) {
                    player->releaseButton(PlayerButton::Left);
                }

                bool rightHeld = physicalHoldActive(mode, 3, isP2, blocked);
                bool rightMap = hb.count(3) && hb[3];
                if (rightHeld && !rightMap) {
                    player->pushButton(PlayerButton::Right);
                } else if (!rightHeld && rightMap) {
                    player->releaseButton(PlayerButton::Right);
                }

                if (engine->engineMode == MODE_CAPTURE && engine->hasMacro()) {
                    bool p2 = handleButtonPlayer2Param(isP2, controlFlipActive(this));
                    if (jumpHeld && !jumpMap) {
                        g_perFramePressSync = true;
                        layer->handleButton(true, 1, p2);
                        g_perFramePressSync = false;
                    } else if (!jumpHeld && jumpMap) {
                        g_perFrameReleaseSync = true;
                        layer->handleButton(false, 1, p2);
                        g_perFrameReleaseSync = false;
                    }
                    if (leftHeld && !leftMap) {
                        g_perFramePressSync = true;
                        layer->handleButton(true, 2, p2);
                        g_perFramePressSync = false;
                    } else if (!leftHeld && leftMap) {
                        g_perFrameReleaseSync = true;
                        layer->handleButton(false, 2, p2);
                        g_perFrameReleaseSync = false;
                    }
                    if (rightHeld && !rightMap) {
                        g_perFramePressSync = true;
                        layer->handleButton(true, 3, p2);
                        g_perFramePressSync = false;
                    } else if (!rightHeld && rightMap) {
                        g_perFrameReleaseSync = true;
                        layer->handleButton(false, 3, p2);
                        g_perFrameReleaseSync = false;
                    }
                }
#endif
            };
            syncPhysicalHolds(m_player1);
            if (m_player2) syncPhysicalHolds(m_player2);

            auto dbgMode = currentPhysicalHoldMode(this);
            const bool dbgP1J = isPhysicalKeyHeld(1, false, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            const bool dbgP1L = isPhysicalKeyHeld(2, false, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            const bool dbgP1R = isPhysicalKeyHeld(3, false, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            const bool dbgP2J = isPhysicalKeyHeld(1, true, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            const bool dbgP2L = isPhysicalKeyHeld(2, true, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            const bool dbgP2R = isPhysicalKeyHeld(3, true, dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual);
            if (dbgP1J || dbgP1L || dbgP1R || dbgP2J || dbgP2L || dbgP2R) {
                skkbot2::log::debug("holdSync MODE_DISABLED: twoPlayer={} platformer={} dual={} p1Jump={} p1Left={} p1Right={} p2Jump={} p2Left={} p2Right={}",
                    dbgMode.twoPlayer, dbgMode.platformer, dbgMode.dual,
                    dbgP1J, dbgP1L, dbgP1R, dbgP2J, dbgP2L, dbgP2R);
            }

            skkbot2::step_trace::finish();
            return GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        }

        std::chrono::steady_clock::time_point tInputsStart, tGdStart, tPostStart;
        int64_t hotInputsUs = 0, hotPinUs = 0, hotGdUs = 0, hotPostUs = 0;

        if (engine->engineMode == MODE_EXECUTE && newTick && tick >= 0) {
            if (tick <= 8) {
                prePhyWarmPortalCache(this);
            }
            tInputsStart = std::chrono::steady_clock::now();
            dispatchPlaybackInputsPre(tick, stepDelta);
            hotInputsUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - tInputsStart).count();
        }


        if (newTick && engine->engineMode == MODE_EXECUTE && engine->skMode && engine->perFrameReconciliation) {
            auto tPinStart = std::chrono::steady_clock::now();
            prePhyPositionPin(tick + engine->tickOffset);
            hotPinUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - tPinStart).count();
            if (m_player1) {
                g_pinStage.pinSeen = true;
                g_pinStage.pinY = m_player1->getPositionY();
            }
        }

        if (engine->engineMode == MODE_EXECUTE && newTick) {
            tGdStart = std::chrono::steady_clock::now();
        }
        skk::dashspin::preStep();
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        skk::dashspin::postStep(isHalfTick);

        if (g_pinStage.tick >= 0 && engine->engineMode == MODE_EXECUTE && m_player1) {
            g_pinStage.postY = m_player1->getPositionY();
            g_pinStage.postMPosY = m_player1->m_position.y;
        }

        if (skkbot2::step_trace::enabled()) {
            skkbot2::step_trace::checkDrift(
                this, tick + engine->tickOffset,
                engine->engineMode == MODE_CAPTURE,
                engine->engineMode == MODE_EXECUTE, false);
        }

        engine->lastTickIndex = tick;
        engine->lastStepDelta = stepDelta;
        engine->lastProcessSliceTimestamp = processSliceTimestamp;

        if (engine->engineMode == MODE_DISABLED) {
            if (newTick) {
                engine->tryLivePlaybackTakeover(this);
            }
            return;
        }

        if (engine->engineMode == MODE_EXECUTE && newTick) {
            hotGdUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - tGdStart).count();
        }

        if (engine->engineMode == MODE_CAPTURE) {
            handleRecordingPhase(*tickOpt);
        } else if (engine->engineMode == MODE_EXECUTE) {
            if (newTick) {
                tPostStart = std::chrono::steady_clock::now();
            }
            handlePlaybackPhase(*tickOpt);
            if (newTick) {
                hotPostUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - tPostStart).count();
                auto tEnd = std::chrono::steady_clock::now();
                int64_t totalUs = std::chrono::duration_cast<std::chrono::microseconds>(tEnd - tInputsStart).count();
                if (totalUs > 5000) {
                    skkbot2::log::info(
                        "PLAY_HOT tick={} inputs={}us pin={}us gd={}us post={}us total={}us",
                        tick, hotInputsUs, hotPinUs, hotGdUs, hotPostUs, totalUs);
                }
            }
        }

        skkbot2::step_trace::record(this, tick + engine->tickOffset,
                                    newTick ? static_cast<unsigned>(std::max(stepDelta, 0)) : 0u,
                                    newTick);

        if (isLastTick && engine->engineMode == MODE_EXECUTE && m_player1) {
            auto* p = m_player1;
            const float px = p->getPositionX();
            const float py = p->getPositionY();
            const float rot = p->getRotation();
            const double vy = p->m_yVelocity;
            const int effTick = tick + engine->tickOffset;
            if (gFrameLastTick >= 0) {
                const float fdx = px - gFrameLastPx;
                const float fdy = py - gFrameLastPy;
                const float fdist = std::sqrt(fdx * fdx + fdy * fdy);
                ++gFrameCount;
                if (fdist > kJumpThresholdPx) {
                    float recX = 0.f, recY = 0.f;
                    bool haveRec = false;
                    if (auto* pf = engine->activePerFrames()) {
                        for (size_t i = 0; i < pf->size(); ++i) {
                            if (pf->at(i).tick <= effTick) { recX = pf->at(i).p1x; recY = pf->at(i).p1y; haveRec = true; }
                            else break;
                        }
                    }
                    const float fdxPrev = gFrameLastPx - recX;
                    const float fdyPrev = gFrameLastPy - recY;
                    skkbot2::log::warn(
                        "[FRAME-JUMP] frame#{} effTick={} dist={:.1f}px "
                        "prevFrame=({:.1f},{:.1f}) thisFrame=({:.1f},{:.1f}) | "
                        "rec=({:.1f},{:.1f}) recGapBefore=({:.1f},{:.1f}) | "
                        "rot {:.1f}->{:.1f} vy {:.2f}->{:.2f} "
                        "(opening {} tick trace window)",
                        gFrameCount, effTick, fdist,
                        gFrameLastPx, gFrameLastPy, px, py,
                        recX, recY, fdxPrev, fdyPrev,
                        gFrameLastRot, rot, gFrameLastVy, vy,
                        kTraceWindowLen);
                    gTraceWindowEnd = effTick + kTraceWindowLen;
                }
            }
            gFrameLastTick = effTick;
            gFrameLastPx = px;
            gFrameLastPy = py;
            gFrameLastRot = rot;
            gFrameLastVy = vy;
        }
        auto* rdriftFrames = engine->activePerFrames();
        if (isLastTick && rdriftFrames && !rdriftFrames->empty() && m_player1) {
            const float rpx = m_player1->getPositionX();
            const float rpy = m_player1->getPositionY();
            const size_t ri = engine->perFramePlaybackIndex;
            if (ri > 0) {
                const auto& rpf = rdriftFrames->at(ri - 1);
                const float rdx = rpx - rpf.p1x;
                const float rdy = rpy - rpf.p1y;
                const float rD = std::max(std::abs(rdx), std::abs(rdy));
                if (rD > engine->renderDriftMax) {
                    engine->renderDriftMax = rD;
                    engine->renderDriftMaxTick = rpf.tick;
                }
                if (rpf.tick - engine->renderDriftLastLogTick >= kRenderDriftReportEveryTicks) {
                    engine->renderDriftLastLogTick = rpf.tick;
                    const double rvy = m_player1->m_yVelocity;
                    const float rrot = m_player1->getRotation();
                    const float rdrot = std::abs(rrot - rpf.p1rot);
                    if (rdrot > engine->renderDriftMaxRot) {
                        engine->renderDriftMaxRot = rdrot;
                        engine->renderDriftMaxRotTick = rpf.tick;
                    }
                    skkbot2::log::info(
                        "RENDER-drift: tick={} pfIdx={}/{} live=({:.1f},{:.1f}) pf=({:.1f},{:.1f}) dx={:.3f} dy={:.3f} "
                        "dvy={:.3f} drot={:.1f} rot={:.1f}->{:.1f} (max {:.3f}@{} maxDrot {:.1f}@{})",
                        rpf.tick, ri - 1, rdriftFrames->size(),
                        rpx, rpy, rpf.p1x, rpf.p1y,
                        rdx, rdy, rvy - rpf.p1vy, rrot - rpf.p1rot,
                        rpf.p1rot, rrot, engine->renderDriftMax, engine->renderDriftMaxTick,
                        engine->renderDriftMaxRot, engine->renderDriftMaxRotTick);
                }
            }
        }
    }

#ifdef GEODE_IS_MACOS
    void update(float dt) {
        auto* engine = ReplayEngine::get();
        auto* playLayer = PlayLayer::get();
        if (!playLayer || !engine) {
            return GJBaseGameLayer::update(dt);
        }
        if (engine->engineMode == MODE_DISABLED) {
            engine->tryLivePlaybackTakeover(playLayer);
            return GJBaseGameLayer::update(dt);
        }

        refreshRngState();
        int tick = tick_util::current(this, engine);
        bool newTick = tick != engine->lastTickIndex;

        if (engine->shouldResetAfterPersistencePlaybackDeath(playLayer)) {
            if (m_levelSettings->m_platformerMode) return playLayer->resetLevelFromStart();
            return playLayer->resetLevel();
        }

        if (tick > 2 && engine->initialRun && engine->hasMacro() && !m_levelEndAnimationStarted) {
            engine->initialRun = false;
            engine->suppressInitialRunReset = false;
        }

            if (newTick) {
                engine->prevTickStartTimestamp = engine->tickStartTimestamp;
                engine->prevTickStartWallTime = engine->tickStartWallTime;
                engine->tickStartStep = m_currentStep;
                engine->tickStartTimestamp = m_timestamp;
                engine->tickStartWallTime = ReplayEngine::wallClockSeconds();
                engine->clearQueuedSubstepState();
                queueAutoclickerInputs();
                if (engine->hasMacro() && engine->levelRestarting && !m_levelEndAnimationStarted) {
                    return GJBaseGameLayer::update(dt);
                }
            }

        if (g_pinStage.tick >= 0 && engine->engineMode == MODE_EXECUTE && m_player1) {
            g_pinStage.frameInY = m_player1->getPositionY();
            g_pinStage.frameInMPosY = m_player1->m_position.y;
        }

        GJBaseGameLayer::update(dt);

        if (g_pinStage.tick >= 0 && engine->engineMode == MODE_EXECUTE && m_player1) {
            g_pinStage.frameOutY = m_player1->getPositionY();
            g_pinStage.frameOutMPosY = m_player1->m_position.y;
            float const refY = g_pinStage.pinSeen ? g_pinStage.pinY : g_pinStage.preY;
            float const pinJump = std::abs(g_pinStage.pinY - g_pinStage.preY);
            float const frameJump = std::abs(g_pinStage.frameOutY - g_pinStage.pinY);
            float const mposJump = std::abs(g_pinStage.frameOutMPosY - g_pinStage.frameInMPosY);
            bool const forced = g_pinStageForceLeft > 0;
            if (forced) {
                --g_pinStageForceLeft;
            }
            if (frameJump > 60.f || pinJump > 60.f || mposJump > 60.f || forced) {
                auto* pp = m_player1;
                skkbot2::log::info(
                    "PIN-STAGE tick={} preY={:.1f} preMPos={:.1f} pinY={:.1f} pinJump={:.1f} "
                    "postY={:.1f} postMPos={:.1f} frameIn=({:.1f},{:.1f}) frameOut=({:.1f},{:.1f}) "
                    "jump={:.1f} mpJump={:.1f} updN={} "
                    "upd0=({:.1f},{:.1f})->({:.1f},{:.1f}) upd1=({:.1f},{:.1f})->({:.1f},{:.1f}) "
                    "pfIdx={} pfTick={} mode(ball={} rob={} ud={} onG={} vy={:.1f} mpY={:.1f})",
                    g_pinStage.tick, g_pinStage.preY, g_pinStage.preMPosY,
                    g_pinStage.pinY, pinJump,
                    g_pinStage.postY, g_pinStage.postMPosY,
                    g_pinStage.frameInY, g_pinStage.frameInMPosY,
                    g_pinStage.frameOutY, g_pinStage.frameOutMPosY,
                    frameJump, mposJump, g_pinStage.updN,
                    g_pinStage.updInY[0], g_pinStage.updInMPosY[0],
                    g_pinStage.updOutY[0], g_pinStage.updOutMPosY[0],
                    g_pinStage.updInY[1], g_pinStage.updInMPosY[1],
                    g_pinStage.updOutY[1], g_pinStage.updOutMPosY[1],
                    g_pinStage.pfIdx, g_pinStage.pfTick,
                    pp->m_isBall ? 1 : 0, pp->m_isRobot ? 1 : 0,
                    pp->m_isUpsideDown ? 1 : 0, pp->m_isOnGround ? 1 : 0,
                    pp->m_yVelocity, pp->m_position.y);
            }
            g_pinStage.tick = -1;
        }

        engine->lastTickIndex = tick;
        engine->lastStepDelta = std::max(0, m_currentStep - engine->tickStartStep);
    }
#endif

    void dispatchDeferredActions(int tick) {
        auto* engine = ReplayEngine::get();

        if (engine->skipTickIndex != -1 && engine->skipTickIndex < tick) {
            engine->skipTickIndex = -1;
        }

        if (engine->skipActionTick != -1 && tick > engine->skipActionTick) {
            engine->skipActionTick = -1;
        }

        DeferredDispatcher dispatcher(this, engine, tick);
        for (int slot = 0; slot < 2; ++slot) {
            dispatcher.tryFireMain(slot);
            dispatcher.tryFireMainRelease(slot);
            if (m_levelSettings->m_platformerMode) {
                dispatcher.tryFireLateralRelease(slot, 0);
                dispatcher.tryFireLateralRelease(slot, 1);
            }
        }
    }

    void captureTick(int tick) {
        auto* engine = ReplayEngine::get();
        auto* playLayer = PlayLayer::get();
        if (!engine->hasMacro() || !playLayer) {
            return;
        }

        if (engine->captureDeathPending ||
            (m_player1 && m_player1->m_isDead) || (m_player2 && m_player2->m_isDead)) {
            return;
        }

        dispatchDeferredActions(tick);

        if (engine->skMode) {
            if (!engine->activeSk) {
                return;
            }

            engine->recordSkAnchor(
                tick,
                m_player1,
                m_player2,
                m_levelSettings->m_platformerMode,
                hasDualPlaybackContext(playLayer)
            );
            return;
        }

        if (!engine->anchorReconciliation || !engine->activeMacro || engine->activeMacro->inputs.empty()) {
            return;
        }

        engine->activeMacro->recordAnchor(
            AnchorReconciler::captureAnchor(
                tick,
                playLayer,
                m_player1,
                m_player2,
                engine->captureRngState()
            )
        );
    }

    void dispatchSkInputs(int tick, int effectiveTick, int stepDelta) {
        auto* engine = ReplayEngine::get();
        auto* inputListPtr = engine->activeSkInputs();
        if (!inputListPtr) {
            return;
        }
        auto& inputList = *inputListPtr;
        AccuracyMode accuracyMode = engine->activeSk->accuracyMode;

        static int diagCount = 0;
        ++diagCount;

        uint32_t dispatched = 0;
        int oldestDispatchedTick = effectiveTick;

        while (engine->executeIndex < inputList.size()) {
            auto const& input = inputList[engine->executeIndex];

            if (diagCount <= 30 || diagCount % 240 == 0) {
                skkbot2::log::debug("dispatchSk: effectiveTick={} idx={}/{} input.tick={} input.stepOffset={:.4f} input.flags=0x{:02X} acc={} stepDelta={}",
                    effectiveTick, engine->executeIndex, inputList.size(),
                    input.tick, input.stepOffset, input.flags,
                    static_cast<int>(accuracyMode), stepDelta);
            }

            if (input.tick > effectiveTick) {
                break;
            }

            if (accuracyMode == AccuracyMode::CBS &&
                input.tick == effectiveTick &&
                static_cast<int>(input.stepOffset) > stepDelta) {
                break;
            }

            bool player2 = input.isPlayer2();
            logFirstPlaybackInput(engine, input.tick, effectiveTick,
                                  m_gameState.m_levelTime,
                                  static_cast<size_t>(engine->executeIndex),
                                  inputList.size());
            dispatchImmediatePlaybackAction(tick, input.actionType, input.isPressed(), player2, input.stepOffset);
            ++engine->executeIndex;
            ++dispatched;
            if (input.tick < oldestDispatchedTick) {
                oldestDispatchedTick = input.tick;
            }
        }

        if (dispatched > 1) {
            static uint32_t sMultiTicks = 0;
            if (++sMultiTicks <= 64) {
                skkbot2::log::info(
                    "[SKK] dispatch: tick={} applies {} command(s) at once "
                    "(multi-command tick #{}, oldest tick={})",
                    effectiveTick, dispatched, sMultiTicks,
                    oldestDispatchedTick);
            } else if (sMultiTicks == 65) {
                skkbot2::log::info(
                    "[SKK] dispatch: further multi-command ticks suppressed");
            }
        }
        if (dispatched > 1 && oldestDispatchedTick < effectiveTick) {
            static uint32_t sBacklogTicks = 0;
            if (++sBacklogTicks <= 32) {
                skkbot2::log::warn(
                    "[SKK] dispatch backlog: tick={} swallowed tick(s) {}-{} "
                    "in one go ({} command(s)) - cadence lost recorded steps",
                    effectiveTick, oldestDispatchedTick, effectiveTick - 1,
                    dispatched);
            }
        }
    }

    void dispatchInputOnlySkInputs(int progress) {
        auto* engine = ReplayEngine::get();
        auto* inputListPtr = engine->activeSkInputs();
        if (!inputListPtr) {
            return;
        }

        auto& inputList = *inputListPtr;

        while (engine->executeIndex < inputList.size()) {
            auto const& input = inputList[engine->executeIndex];
            if (input.tick > progress) {
                break;
            }

            bool player2 = input.isPlayer2();
            logFirstPlaybackInput(engine, input.tick, progress,
                                  m_gameState.m_levelTime,
                                  static_cast<size_t>(engine->executeIndex),
                                  inputList.size());
            dispatchImmediatePlaybackAction(input.tick, input.actionType, input.isPressed(), player2, input.stepOffset);
            ++engine->executeIndex;
        }
    }

    void dispatchGDRInputsOnly(int progress) {
        auto* engine = ReplayEngine::get();
        auto& inputList = engine->activeMacro->inputs;

        while (engine->executeIndex < inputList.size()) {
            auto const& input = inputList[engine->executeIndex];
            int inputTick = static_cast<int>(input.frame);
            if (inputTick > progress) break;
            logFirstPlaybackInput(engine, inputTick, progress,
                                  m_gameState.m_levelTime,
                                  static_cast<size_t>(engine->executeIndex),
                                  inputList.size());
            dispatchImmediatePlaybackAction(inputTick, input.button, input.down, input.player2, input.stepOffset);
            ++engine->executeIndex;
        }
    }

    void dispatchGDRInputs(int tick, int effectiveTick, int stepDelta) {
        auto* engine = ReplayEngine::get();
        auto& inputList = engine->activeMacro->inputs;
        AccuracyMode accuracyMode = engine->activeMacro->accuracyMode;

        while (engine->executeIndex < inputList.size()) {
            auto const& input = inputList[engine->executeIndex];
            int inputTick = static_cast<int>(input.frame);
            if (inputTick > effectiveTick) {
                break;
            }

            if (accuracyMode == AccuracyMode::CBS &&
                inputTick == effectiveTick &&
                static_cast<int>(input.stepOffset) > stepDelta) {
                break;
            }

            logFirstPlaybackInput(engine, inputTick, effectiveTick,
                                  m_gameState.m_levelTime,
                                  static_cast<size_t>(engine->executeIndex),
                                  inputList.size());
            dispatchImmediatePlaybackAction(tick, input.button, input.down, input.player2, input.stepOffset);
            ++engine->executeIndex;
        }
    }

    void reconcileAnchors(int effectiveTick) {
        auto* engine = ReplayEngine::get();
        GJBaseGameLayer* playLayer = this;
        auto* anchors = engine->activeAnchors();
        if (!engine->anchorReconciliation || !playLayer || !anchors) {
            return;
        }
        if (m_levelEndAnimationStarted) {
            return;
        }

        const bool modeOnlySync = [&] {
            if (!engine->perFrameReconciliation || !engine->skMode) {
                return false;
            }
            if (auto* pf = engine->activePerFrames(); pf) {
                return !pf->empty();
            }
            return false;
        }();

        static int anchorDiagCount = 0;

        while (engine->playbackAnchorIndex < anchors->size()) {
            auto const& anchor = anchors->at(engine->playbackAnchorIndex);
            if (anchor.tick > effectiveTick) {
                break;
            }

            bool isFirstAnchor = (engine->playbackAnchorIndex == 0);
            bool useForce = isFirstAnchor;

            if (anchorDiagCount < 10 || effectiveTick < 260 || anchorDiagCount % 240 == 0) {
                ++anchorDiagCount;
                skkbot2::log::debug("reconcileAnchor: tick={} anchorIdx={}/{} anchor.tick={} modeOnly={} force={} p2ud={}",
                    effectiveTick, engine->playbackAnchorIndex, anchors->size(),
                    anchor.tick, modeOnlySync, useForce,
                    anchor.hasPlayer2);
            }

            AnchorReconciler::reconcile(playLayer, m_player1, m_player2, anchor, useForce, useForce ? false : modeOnlySync);
            ++engine->playbackAnchorIndex;
            if (!useForce) {
                g_pinStageForceLeft = 6;
            }
        }
    }

    static void reattachDashRing(GJBaseGameLayer* playLayer, PlayerObject* player, int32_t ringId,
                                 int tick, int& lastAttemptTick, float recVy, float recVyb) {
        static_cast<void>(lastAttemptTick);
        if (!playLayer || !player || ringId == 0) {
            return;
        }
        if (player->m_dashRing) {
            return;
        }
        static int s_lastAttachedRingId[2] = { 0, 0 };
        int slot = (player == playLayer->m_player2) ? 1 : 0;
        bool risingEdge = (ringId != 0 && s_lastAttachedRingId[slot] != ringId);
        s_lastAttachedRingId[slot] = ringId;

        auto attachRing = [&](DashRingObject* obj, const char* via) {
            if (risingEdge) {
                player->startDashing(obj);
                player->m_yVelocity = recVy;
                player->m_yVelocityBeforeSlope = recVyb;
            } else {
                player->m_dashRing = obj;
                player->m_isDashing = true;
            }
            skkbot2::log::debug("DASH_RING attached: id={} tick={} via={} edge={} player_pos=({:.1f},{:.1f}) ring_pos=({:.1f},{:.1f})",
                ringId, tick, via, risingEdge ? 1 : 0, player->getPositionX(), player->getPositionY(),
                obj->getPositionX(), obj->getPositionY());
        };
        static int cacheRingId = 0;
        static DashRingObject* cacheObj = nullptr;
        static void* cacheWorld = nullptr;
        static int cacheWorldCount = -1;
        auto* objects = playLayer->m_objects;
        if (!objects) {
            return;
        }
        const float ppx = player->getPositionX();
        const float ppy = player->getPositionY();
        auto distanceOf = [&](DashRingObject* obj) {
            const float dx = obj->getPositionX() - ppx;
            const float dy = obj->getPositionY() - ppy;
            return std::sqrt(dx * dx + dy * dy);
        };
        if (cacheObj && (cacheRingId != ringId || cacheWorld != static_cast<void*>(objects) ||
                         cacheWorldCount != objects->count() || distanceOf(cacheObj) > 2000.0f)) {
            cacheObj = nullptr;
        }
        if (!cacheObj) {
            cacheRingId = ringId;
            cacheWorld = static_cast<void*>(objects);
            cacheWorldCount = objects->count();
            float bestDist = 1e30f;
            for (int i = 0; i < objects->count(); ++i) {
                auto* node = objects->objectAtIndex(i);
                auto* obj = dynamic_cast<DashRingObject*>(node);
                if (obj && obj->m_objectID == ringId) {
                    const float d = distanceOf(obj);
                    if (d < bestDist) {
                        bestDist = d;
                        cacheObj = obj;
                    }
                }
            }
            if (cacheObj) {
                skkbot2::log::debug("DASH_RING: found ring id={} at tick={} dist={:.1f}",
                    ringId, tick, bestDist);
            } else {
                static int missLogged = 0;
                if (missLogged < 8) {
                    ++missLogged;
                    int dashes = 0;
                    int firstAny = -1;
                    for (int i = 0; i < objects->count(); ++i) {
                        auto* node = objects->objectAtIndex(i);
                        if (firstAny < 0) {
                            if (auto* go = dynamic_cast<GameObject*>(node)) {
                                firstAny = go->m_objectID;
                            }
                        }
                        if (dynamic_cast<DashRingObject*>(node)) {
                            ++dashes;
                        }
                    }
                    skkbot2::log::warn("DASH_RING NOT found: id={} tick={} (world_objects={}, dash_rings_present={}, firstId={})",
                        ringId, tick, objects->count(), dashes, firstAny);
                }
                return;
            }
        }

        if (cacheObj && player) {
            attachRing(cacheObj, "scan");
        }
    }

    static TeleportPortalObject* findTeleportEntryPortal(
        GJBaseGameLayer* playLayer, float ex, float ey, float tx, float ty) {
        prePhyWarmPortalCache(playLayer);
        auto* objects = playLayer->m_objects;
        auto const& sPortalCache = gPortalCache;
        TeleportPortalObject* nearest = nullptr;
        float nearestEntDist = 1e30f;
        TeleportPortalObject* bestOrange = nullptr;
        float bestExitDist = 1e30f;
        TeleportPortalObject* bestDestStand = nullptr;
        float bestDestStandDist = 1e30f;
        int portalCount = static_cast<int>(sPortalCache.size());
        for (auto* tp : sPortalCache) {
            float const mx = tp->getPositionX() - ex;
            float const my = tp->getPositionY() - ey;
            float const dEnt = mx * mx + my * my;
            if (dEnt < nearestEntDist) {
                nearestEntDist = dEnt;
                nearest = tp;
            }
            if (tp->m_orangePortal) {
                float const dx = tp->m_orangePortal->getPositionX() - tx;
                float const dy = tp->m_orangePortal->getPositionY() - ty;
                float const dExit = dx * dx + dy * dy;
                if (dExit < bestExitDist) {
                    bestExitDist = dExit;
                    bestOrange = tp;
                }
            } else {
                float const dx = tp->getPositionX() - tx;
                float const dy = tp->getPositionY() - ty;
                float const dExit = dx * dx + dy * dy;
                if (dExit < bestDestStandDist) {
                    bestDestStandDist = dExit;
                    bestDestStand = tp;
                }
            }
        }
        if (!nearest) {
            skkbot2::log::info(
                "prePhyPin no TeleportPortalObject in level: count={}",
                objects->count());
            return nullptr;
        }
        float const nearestDist = std::sqrt(nearestEntDist);
        float const exitDist = std::sqrt(bestExitDist);
        if (nearestDist <= 300.0f) {
            skkbot2::log::info(
                "prePhyPin findEntryPortal: obj=({:.1f},{:.1f}) orange={} dEnt={:.1f}px bestExit={:.1f}px (entry match)",
                nearest->getPositionX(), nearest->getPositionY(),
                nearest->m_orangePortal ? "yes" : "no", nearestDist,
                exitDist);
            return nearest;
        }
        if (bestOrange && exitDist <= 600.0f) {
            skkbot2::log::info(
                "prePhyPin findEntryPortal: obj=({:.1f},{:.1f}) orange=({:.1f},{:.1f}) dEnt={:.1f}px exit={:.1f}px (exit match)",
                bestOrange->getPositionX(), bestOrange->getPositionY(),
                bestOrange->m_orangePortal->getPositionX(), bestOrange->m_orangePortal->getPositionY(),
                nearestDist, exitDist);
            return bestOrange;
        }
        float const destStandDist = std::sqrt(bestDestStandDist);
        if (bestDestStand && destStandDist <= 600.0f) {
            skkbot2::log::info(
                "prePhyPin findEntryPortal: obj=({:.1f},{:.1f}) orange=no dEnt={:.1f}px destStand={:.1f}px (destination-stand exit match)",
                bestDestStand->getPositionX(), bestDestStand->getPositionY(),
                nearestDist, destStandDist);
            return bestDestStand;
        }
        {
            static bool sObjectsNearLogged = false;
            if (!sObjectsNearLogged) {
                sObjectsNearLogged = true;
                struct ObjProbe { float d2; int id; float px; float py; };
                std::vector<ObjProbe> nearby;
                nearby.reserve(64);
                for (int i = 0; i < objects->count(); ++i) {
                    auto* go = dynamic_cast<GameObject*>(objects->objectAtIndex(i));
                    if (!go) continue;
                    float const mx = go->getPositionX() - ex;
                    float const my = go->getPositionY() - ey;
                    float const d2 = mx * mx + my * my;
                    if (d2 > 2000.0f * 2000.0f) continue;
                    nearby.push_back({ d2, go->m_objectID, go->getPositionX(), go->getPositionY() });
                }
                std::sort(nearby.begin(), nearby.end(), [](ObjProbe const& a, ObjProbe const& b) {
                    return a.d2 < b.d2;
                });
                if (nearby.size() > 25) nearby.resize(25);
                std::ostringstream oss;
                oss << "prePhyPin objectsNear entry=(" << std::fixed << std::setprecision(1)
                    << ex << "," << ey << ") exit=(" << tx << "," << ty << ") count=" << nearby.size()
                    << " portalCount=" << portalCount;
                for (auto const& o : nearby) {
                    oss << " | id=" << o.id << " @" << std::setprecision(1) << o.px << "," << o.py
                        << " d=" << std::setprecision(0) << std::sqrt(o.d2);
                }
                skkbot2::log::info("{}", oss.str());
            }
        }
        skkbot2::log::info(
            "prePhyPin NOT a portal (no matching object): jump=({:.1f},{:.1f})->({:.1f},{:.1f}) portalCount={} nearest portal dEnt={:.1f}px at ({:.1f},{:.1f}) dExit={:.1f}px via ({:.1f},{:.1f}) destStand dExit={:.1f}px via ({:.1f},{:.1f})",
            ex, ey, tx, ty, portalCount,
            nearestDist, nearest->getPositionX(), nearest->getPositionY(),
            exitDist,
            bestOrange ? bestOrange->m_orangePortal->getPositionX() : tx,
            bestOrange ? bestOrange->m_orangePortal->getPositionY() : ty,
            destStandDist,
            bestDestStand ? bestDestStand->getPositionX() : tx,
            bestDestStand ? bestDestStand->getPositionY() : ty);
        return nullptr;
    }

    void prePhyPositionPin(int effectiveTick) {
        auto* engine = ReplayEngine::get();
        GJBaseGameLayer* playLayer = this;
        auto* perFrames = engine->activePerFrames();
        if (!engine->perFrameReconciliation || !playLayer || !perFrames || !engine->skMode) {
            return;
        }
        if (m_levelEndAnimationStarted) {
            return;
        }
        if (perFrames->empty()) return;
        if (effectiveTick <= 0) return;

        {
            auto* probeP1 = playLayer->m_player1;
            g_pinStage = PinStageProbe{};
            g_pinStage.tick = effectiveTick;
            g_pinStage.preY = probeP1 ? probeP1->getPositionY() : 0.f;
            g_pinStage.preMPosY = probeP1 ? probeP1->m_position.y : 0.f;
            g_pinStage.pfIdx = static_cast<int>(engine->perFramePlaybackIndex);
            g_pinStage.pfTick = (engine->perFramePlaybackIndex < perFrames->size())
                ? perFrames->at(engine->perFramePlaybackIndex).tick
                : -1;
        }

        int prevTick = effectiveTick - 1;
        const SkPerFrame* pfPrev = nullptr;
        if (engine->perFramePlaybackIndex > 0 && engine->perFramePlaybackIndex <= perFrames->size()) {
            auto const& c = perFrames->at(engine->perFramePlaybackIndex - 1);
            if (c.tick == prevTick) pfPrev = &c;
        }
        if (!pfPrev) {
            for (size_t i = (engine->perFramePlaybackIndex > 0 ? engine->perFramePlaybackIndex - 1 : 0); ; --i) {
                auto const& e = perFrames->at(i);
                if (e.tick <= prevTick) { pfPrev = &e; break; }
                if (i == 0) break;
            }
        }
        if (!pfPrev) {
            for (size_t i = 0; i < perFrames->size(); ++i) {
                auto const& e = perFrames->at(i);
                if (e.tick <= effectiveTick) { pfPrev = &e; }
                else break;
            }
        }
        if (!pfPrev) {
            return;
        }

        {
            constexpr float kPortalJumpPx = 30.0f;
            enum class PortalKind { None, Ahead, Behind, LiveGap };
            PortalKind portalKind = PortalKind::None;
            size_t const n = perFrames->size();
            size_t const idx = engine->perFramePlaybackIndex;
            const SkPerFrame* pEntry = nullptr;
            const SkPerFrame* pExit = nullptr;
            if (idx < n) {
                auto const& pfNext = perFrames->at(idx);
                if (pfNext.tick > pfPrev->tick) {
                    float const jx = pfNext.p1x - pfPrev->p1x;
                    float const jy = pfNext.p1y - pfPrev->p1y;
                    if (jx * jx + jy * jy > kPortalJumpPx * kPortalJumpPx) {
                        portalKind = PortalKind::Ahead;
                        pEntry = pfPrev;
                        pExit = &pfNext;
                        skkbot2::log::info(
                            "prePhyPin portal window (ahead): effTick={} jump {:.1f}px pfPrev=({:.1f},{:.1f})@{} pfNext=({:.1f},{:.1f})@{}",
                            effectiveTick, std::sqrt(jx * jx + jy * jy),
                            pfPrev->p1x, pfPrev->p1y, pfPrev->tick,
                            pfNext.p1x, pfNext.p1y, pfNext.tick);
                    }
                }
            }
            if (portalKind == PortalKind::None && idx >= 2) {
                auto const& pfPrev2 = perFrames->at(idx - 2);
                float const jx = pfPrev->p1x - pfPrev2.p1x;
                float const jy = pfPrev->p1y - pfPrev2.p1y;
                if (jx * jx + jy * jy > kPortalJumpPx * kPortalJumpPx) {
                    portalKind = PortalKind::Behind;
                    pEntry = &pfPrev2;
                    pExit = pfPrev;
                    skkbot2::log::info(
                        "prePhyPin portal window (behind): effTick={} jump {:.1f}px pfPrev2=({:.1f},{:.1f})@{} pfPrev=({:.1f},{:.1f})@{}",
                        effectiveTick, std::sqrt(jx * jx + jy * jy),
                        pfPrev2.p1x, pfPrev2.p1y, pfPrev2.tick,
                        pfPrev->p1x, pfPrev->p1y, pfPrev->tick);
                }
            }
            if (portalKind == PortalKind::None && playLayer->m_player1) {
                float const dx = playLayer->m_player1->getPositionX() - pfPrev->p1x;
                float const dy = playLayer->m_player1->getPositionY() - pfPrev->p1y;
                if (dx * dx + dy * dy > kPortalJumpPx * kPortalJumpPx) {
                    portalKind = PortalKind::LiveGap;
                    skkbot2::log::info(
                        "prePhyPin portal window (live-player-gap): effTick={} dist {:.1f}px cur=({:.1f},{:.1f}) pin=({:.1f},{:.1f})",
                        effectiveTick, std::sqrt(dx * dx + dy * dy),
                        playLayer->m_player1->getPositionX(), playLayer->m_player1->getPositionY(),
                        pfPrev->p1x, pfPrev->p1y);
                }
            }
            if (portalKind != PortalKind::None && pEntry && pExit) {
                if (!findTeleportEntryPortal(
                        playLayer, pEntry->p1x, pEntry->p1y, pExit->p1x, pExit->p1y)) {
                    if (playLayer->m_player1) {
                        float const sx = playLayer->m_player1->getPositionX();
                        float const sy = playLayer->m_player1->getPositionY();
                        float const jx = pExit->p1x - sx;
                        float const jy = pExit->p1y - sy;
                        float const jumpLen = std::sqrt(jx * jx + jy * jy);
                        auto seamVisual = [&](const char* tag) {
                            auto* p = playLayer->m_player1;
                            if (!p) return;
                            float srot = -999.0f, ssx = 0.0f, ssy = 0.0f;
                            if (p->m_spiderSprite) {
                                srot = p->m_spiderSprite->getRotation();
                                ssx = p->m_spiderSprite->getScaleX();
                                ssy = p->m_spiderSprite->getScaleY();
                            }
                            skkbot2::log::info(
                                "seamVisual[{}]: effTick={} pos=({:.1f},{:.1f}) rot={:.1f} vy={:.1f} "
                                "spiderRot={:.1f} spiderScale=({:.2f},{:.2f}) upDown={} dashing={} onGr={}",
                                tag, effectiveTick, p->getPositionX(), p->getPositionY(),
                                p->getRotation(), p->m_yVelocity, srot, ssx, ssy,
                                p->m_isUpsideDown ? 1 : 0, p->m_isDashing ? 1 : 0,
                                p->m_isOnGround ? 1 : 0);
                        };
                        float const din  = (sx - pEntry->p1x) * (sx - pEntry->p1x) +
                                           (sy - pEntry->p1y) * (sy - pEntry->p1y);
                        float const dout = (sx - pExit->p1x)  * (sx - pExit->p1x) +
                                           (sy - pExit->p1y)  * (sy - pExit->p1y);
                        if (dout < din) {
                            engine->seamGlideUntilTick = -1;
                            seamVisual("skip_past_exit");
                            skkbot2::log::info(
                                "prePhyPin seam (live past exit, skip): effTick={} cur=({:.1f},{:.1f}) exit=({:.1f},{:.1f})@{}",
                                effectiveTick, sx, sy, pExit->p1x, pExit->p1y, pExit->tick);
                            portalKind = PortalKind::None;
                            return;
                        }
                        if (pExit->p1x < pEntry->p1x - 40.0f) {
                            engine->seamGlideUntilTick = -1;
                            seamVisual("skip_backward");
                            skkbot2::log::info(
                                "prePhyPin seam (backward rewind, skip): effTick={} cur=({:.1f},{:.1f}) exit=({:.1f},{:.1f})@{}",
                                effectiveTick, sx, sy, pExit->p1x, pExit->p1y, pExit->tick);
                            portalKind = PortalKind::None;
                            return;
                        }
                        engine->seamGlideUntilTick = -1;
                        if (auto* inputs = engine->activeSkInputs()) {
                            bool pressDriven = false;
                            int const lo = std::min(pEntry->tick, pExit->tick) - 1;
                            int const hi = std::max(pEntry->tick, pExit->tick) + 1;
                            for (auto const& in : *inputs) {
                                if (!in.isPressed()) continue;
                                if (in.tick >= lo && in.tick <= hi) {
                                    pressDriven = true;
                                    break;
                                }
                            }
                            if (pressDriven) {
                                seamVisual("native_relocation_skip");
                                skkbot2::log::info(
                                    "prePhyPin input-driven relocation (skip, GD fires): effTick={} jump={:.1f}px entry=({:.1f},{:.1f})@{} exit=({:.1f},{:.1f})@{}",
                                    effectiveTick, jumpLen,
                                    pEntry->p1x, pEntry->p1y, pEntry->tick,
                                    pExit->p1x, pExit->p1y, pExit->tick);
                                portalKind = PortalKind::None;
                                return;
                            }
                        }
                        if (portalKind == PortalKind::Ahead && pExit->tick - pEntry->tick <= 1) {
                            g_deferTeleportToGdTick = effectiveTick;
                            seamVisual("ahead_defer_to_gd");
                            skkbot2::log::info(
                                "prePhyPin objectless jump (ahead, defer to GD): effTick={} jump={:.1f}px entry=({:.1f},{:.1f})@{} exit=({:.1f},{:.1f})@{}",
                                effectiveTick, jumpLen,
                                pEntry->p1x, pEntry->p1y, pEntry->tick,
                                pExit->p1x, pExit->p1y, pExit->tick);
                            portalKind = PortalKind::None;
                            return;
                        }
                        const float snapDx = pExit->p1x - sx;
                        pinPlayerPosition(playLayer->m_player1, { pExit->p1x, pExit->p1y });
                        playLayer->m_player1->m_yVelocity = pExit->p1vy;
                        playLayer->m_player1->m_yVelocityBeforeSlope = pExit->p1vyb;
                        playLayer->m_player1->setRotation(pExit->p1rot);
                        playLayer->m_player1->m_wasTeleported = true;
                        if (std::abs(snapDx) > 60.0f) {
                            playLayer->m_gameState.m_cameraPosition.x += snapDx;
                        }
                        seamVisual("snap");
                        skkbot2::log::info(
                            "prePhyPin instant seam snap: effTick={} cur=({:.1f},{:.1f})->exit=({:.1f},{:.1f})@{} jump={:.1f}px camDx={:.1f} (reproduced as recorded)",
                            effectiveTick, sx, sy, pExit->p1x, pExit->p1y, pExit->tick, jumpLen, snapDx);
                        portalKind = PortalKind::None;
                        return;
                    }
                    portalKind = PortalKind::None;
                }
            }
            if (portalKind != PortalKind::None) {
                bool skipPin = true;
                if (playLayer->m_player1 && pEntry && pExit) {
                    float const cx = playLayer->m_player1->getPositionX();
                    float const cy = playLayer->m_player1->getPositionY();
                    float const dIn  = (cx - pEntry->p1x) * (cx - pEntry->p1x) +
                                       (cy - pEntry->p1y) * (cy - pEntry->p1y);
                    float const dOut = (cx - pExit->p1x)  * (cx - pExit->p1x) +
                                       (cy - pExit->p1y)  * (cy - pExit->p1y);
                    skipPin = (dOut < dIn);
                }
                if (skipPin) {
                    if (portalKind == PortalKind::LiveGap && playLayer->m_player1) {
                        float const dx = playLayer->m_player1->getPositionX() - pfPrev->p1x;
                        float const dy = playLayer->m_player1->getPositionY() - pfPrev->p1y;
                        float const gapDist = std::sqrt(dx * dx + dy * dy);
                        constexpr float kLiveGapPinPx = 120.0f;
                        if (gapDist >= kLiveGapPinPx) {
                            if (playLayer->m_gameState.m_isFreeMode) {
                                auto* p = playLayer->m_player1;
                                bool const flyingMode = p->m_isBall || p->m_isShip || p->m_isBird
                                    || p->m_isDart || p->m_isSpider || p->m_isSwing;
                                if (flyingMode && (pfPrev->p1y - p->getPositionY()) > 120.f) {
                                    skkbot2::log::info(
                                        "prePhyPin free-mode clear: effTick={} curY={:.1f} recY={:.1f} mode=ball{} ship{} bird{} dart{} spider{} swing{}",
                                        effectiveTick, p->getPositionY(), pfPrev->p1y,
                                        p->m_isBall, p->m_isShip, p->m_isBird,
                                        p->m_isDart, p->m_isSpider, p->m_isSwing);
                                    playLayer->m_gameState.m_isFreeMode = false;
                                }
                            }
                            pinPlayerPosition(playLayer->m_player1, { pfPrev->p1x, pfPrev->p1y });
                            playLayer->m_player1->m_yVelocity = pfPrev->p1vy;
                            playLayer->m_player1->m_yVelocityBeforeSlope = pfPrev->p1vyb;
                            if (pfPrev->hasPlayer2 && playLayer->m_player2) {
                                pinPlayerPosition(playLayer->m_player2, { pfPrev->p2x, pfPrev->p2y });
                                playLayer->m_player2->m_yVelocity = pfPrev->p2vy;
                                playLayer->m_player2->m_yVelocityBeforeSlope = pfPrev->p2vyb;
                            }
                            skkbot2::log::info(
                                "prePhyPin live-gap pin: effTick={} cur=({:.1f},{:.1f})->pin({:.1f},{:.1f}) dist={:.1f}",
                                effectiveTick,
                                pfPrev->p1x + dx, pfPrev->p1y + dy,
                                pfPrev->p1x, pfPrev->p1y, gapDist);
                            return;
                        }
                    }
                    skkbot2::log::info("prePhyPin skip (portal window): effTick={} cur=({:.1f},{:.1f})",
                        effectiveTick,
                        playLayer->m_player1 ? playLayer->m_player1->getPositionX() : 0.0f,
                        playLayer->m_player1 ? playLayer->m_player1->getPositionY() : 0.0f);
                    return;
                }
                static const SkPerFrame* sFiredEntry = nullptr;
                static int sFiredTick = -1;
                bool const firedAlready =
                    (sFiredEntry == pEntry) && (effectiveTick - sFiredTick <= 1);
                auto forceExit = [&]() {
                    if (playLayer->m_player1) {
                        pinPlayerPosition(playLayer->m_player1, { pExit->p1x, pExit->p1y });
                        playLayer->m_player1->m_yVelocity = pExit->p1vy;
                        playLayer->m_player1->m_yVelocityBeforeSlope = pExit->p1vyb;
                        playLayer->m_player1->m_wasTeleported = true;
                    }
                    if (pExit->hasPlayer2 && playLayer->m_player2) {
                        pinPlayerPosition(playLayer->m_player2, { pExit->p2x, pExit->p2y });
                        playLayer->m_player2->m_yVelocity = pExit->p2vy;
                        playLayer->m_player2->m_yVelocityBeforeSlope = pExit->p2vyb;
                        playLayer->m_player2->m_wasTeleported = true;
                    }
                };
                if (firedAlready) {
                    skkbot2::log::info(
                        "prePhyPin force portal exit (gd fire no-op): effTick={} cur=({:.1f},{:.1f}) exit=({:.1f},{:.1f})@{}",
                        effectiveTick,
                        playLayer->m_player1 ? playLayer->m_player1->getPositionX() : 0.0f,
                        playLayer->m_player1 ? playLayer->m_player1->getPositionY() : 0.0f,
                        pExit->p1x, pExit->p1y, pExit->tick);
                    forceExit();
                    return;
                }
                TeleportPortalObject* entryPortal = findTeleportEntryPortal(
                    playLayer, pEntry->p1x, pEntry->p1y, pExit->p1x, pExit->p1y);
                if (entryPortal && entryPortal->m_orangePortal && playLayer->m_player1) {
                    sFiredEntry = pEntry;
                    sFiredTick = effectiveTick;
                    skkbot2::log::info(
                        "prePhyPin fire portal: effTick={} entryObj=({:.1f},{:.1f}) orange=({:.1f},{:.1f}) exit=({:.1f},{:.1f})@{}",
                        effectiveTick,
                        entryPortal->getPositionX(), entryPortal->getPositionY(),
                        entryPortal->m_orangePortal->getPositionX(), entryPortal->m_orangePortal->getPositionY(),
                        pExit->p1x, pExit->p1y, pExit->tick);
                    playLayer->GJBaseGameLayer::teleportPlayer(entryPortal, playLayer->m_player1);
                    if (pExit->hasPlayer2 && playLayer->m_player2) {
                        playLayer->GJBaseGameLayer::teleportPlayer(entryPortal, playLayer->m_player2);
                    }
                    return;
                }
                sFiredEntry = pEntry;
                sFiredTick = effectiveTick;
                skkbot2::log::info(
                    "prePhyPin force portal exit (entry no-orange): effTick={} cur=({:.1f},{:.1f}) exit=({:.1f},{:.1f})@{}",
                    effectiveTick,
                    playLayer->m_player1 ? playLayer->m_player1->getPositionX() : 0.0f,
                    playLayer->m_player1 ? playLayer->m_player1->getPositionY() : 0.0f,
                    pExit->p1x, pExit->p1y, pExit->tick);
                forceExit();
                return;
            }
        }

        auto pinSpike = [&](PlayerObject* p, float pnx, float pny, int pinTick, const char* slot) {
            if (!p || playLayer->m_player1 == nullptr) {
                return;
            }
            const float dx = p->getPositionX() - pnx;
            const float dy = p->getPositionY() - pny;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < 100.0f) {
                return;
            }
            static int sSpikeCount = 0;
            if (++sSpikeCount <= 6 || sSpikeCount % 120 == 0) {
                skkbot2::log::warn(
                    "TELEPORT-SPIKE?: prePhyPin slot={} effTick={} pinTick={} cur=({:.1f},{:.1f}) pin=({:.1f},{:.1f}) dist={:.1f} pfIdx={}/{}",
                    slot, effectiveTick, pinTick,
                    p->getPositionX(), p->getPositionY(), pnx, pny, dist,
                    engine->perFramePlaybackIndex, perFrames->size());
            }
        };

        if (playLayer->m_player1) {
            float const cx = playLayer->m_player1->getPositionX();
            float const cy = playLayer->m_player1->getPositionY();
            float const dx = pfPrev->p1x - cx;
            float const dy = pfPrev->p1y - cy;
            float const d = std::sqrt(dx * dx + dy * dy);
            const double liveVyBeforePin = playLayer->m_player1->m_yVelocity;
            const double liveVybBeforePin = playLayer->m_player1->m_yVelocityBeforeSlope;
            const float liveRotBeforePin = playLayer->m_player1->getRotation();
            if (d < 60.0f) {
                pinSpike(playLayer->m_player1, pfPrev->p1x, pfPrev->p1y, pfPrev->tick, "p1");
                pinPlayerPosition(playLayer->m_player1, { pfPrev->p1x, pfPrev->p1y });
                playLayer->m_player1->m_yVelocity = pfPrev->p1vy;
                playLayer->m_player1->m_yVelocityBeforeSlope = pfPrev->p1vyb;
                if (playLayer->m_player1->m_isBall) {
                    playLayer->m_player1->m_rotationSpeed = 0.f;
                }
                playLayer->m_player1->setRotation(pfPrev->p1rot);
                if (effectiveTick < gTraceWindowEnd) {
                    logP1TraceLine(
                        "PRE", effectiveTick,
                        cx, cy, liveVyBeforePin, liveVybBeforePin, liveRotBeforePin,
                        pfPrev->p1x, pfPrev->p1y, pfPrev->p1vy, pfPrev->p1vyb, pfPrev->p1rot,
                        cx - pfPrev->p1x, cy - pfPrev->p1y,
                        liveVyBeforePin - pfPrev->p1vy, liveVybBeforePin - pfPrev->p1vyb,
                        liveRotBeforePin - pfPrev->p1rot,
                        (pfPrev->p1vis & kVisualGravityNegative) ? 1 : 0,
                        (pfPrev->p1vis & kVisualUpsideDown) ? 1 : 0,
                        (pfPrev->p1vis & kVisualDashing) ? 1 : 0,
                        pfPrev->p1RingId);
                }
            } else {
                skkbot2::log::info(
                    "prePhyPin no-pin (reconcile owns convergence): effTick={} cur=({:.1f},{:.1f}) want=({:.1f},{:.1f}) rem={:.1f}px",
                    effectiveTick, cx, cy, pfPrev->p1x, pfPrev->p1y, d);
            }
        }
        if (pfPrev->hasPlayer2 && playLayer->m_player2) {
            if (pfPrev->p2x == 0.0f && pfPrev->p2y == 0.0f
                && playLayer->m_player2->getParent() != nullptr) {
                skkbot2::log::debug(
                    "prePhyPin p2 dormant-skip: effTick={} pfIdx={}/{} live=({:.1f},{:.1f})",
                    effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                    playLayer->m_player2->getPositionX(), playLayer->m_player2->getPositionY());
            } else {
                pinSpike(playLayer->m_player2, pfPrev->p2x, pfPrev->p2y, pfPrev->tick, "p2");
                pinPlayerPosition(playLayer->m_player2, { pfPrev->p2x, pfPrev->p2y });
                playLayer->m_player2->m_yVelocity = pfPrev->p2vy;
                playLayer->m_player2->m_yVelocityBeforeSlope = pfPrev->p2vyb;
                if (playLayer->m_player2->m_isBall) {
                    playLayer->m_player2->m_rotationSpeed = 0.f;
                }
                playLayer->m_player2->setRotation(pfPrev->p2rot);
            }
        }
    }

    void reconcilePerFrames(int effectiveTick) {
        auto* engine = ReplayEngine::get();
        GJBaseGameLayer* playLayer = this;
        auto* perFrames = engine->activePerFrames();
        if (!engine->perFrameReconciliation || !playLayer || !perFrames || !engine->skMode) {
            return;
        }
        if (m_levelEndAnimationStarted) {
            return;
        }

        engine->postCollisionPinTick = effectiveTick;
        engine->postCollisionPinP1 = false;
        engine->postCollisionPinP2 = false;

        static int pfDiagCount = 0;
        int framesAppliedThisTick = 0;

        if (engine->perFramePlaybackIndex > 0 && engine->perFramePlaybackIndex <= perFrames->size()) {
            int const lastConsumedTick = perFrames->at(engine->perFramePlaybackIndex - 1).tick;
            if (lastConsumedTick > effectiveTick) {
                static int lastAheadLogTick = -1;
                if (lastAheadLogTick < 0 || effectiveTick - lastAheadLogTick >= 60) {
                    lastAheadLogTick = effectiveTick;
                    skkbot2::log::info(
                        "reconcilePF index AHEAD: tick={} pfIdx={}/{} lastConsumedTick={} liveY={:.1f}",
                        effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                        lastConsumedTick,
                        playLayer->m_player1 ? playLayer->m_player1->getPositionY() : 0.f);
                }
            }
        }

        while (engine->perFramePlaybackIndex < perFrames->size()) {
            auto const& pf = perFrames->at(engine->perFramePlaybackIndex);
            if (pf.tick > effectiveTick) {
                break;
            }

            if (pfDiagCount < 5 || (effectiveTick < 260 && pfDiagCount < 30) || pfDiagCount % 1000 == 0) {
                float curP1x = playLayer->m_player1 ? playLayer->m_player1->getPositionX() : 0;
                float curP1y = playLayer->m_player1 ? playLayer->m_player1->getPositionY() : 0;
                ++pfDiagCount;
                skkbot2::log::debug("reconcilePF: tick={} pfIdx={}/{} pf.tick={} cur=({:.1f},{:.1f}) want=({:.1f},{:.1f}) drift=({:.1f},{:.1f})",
                    effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                    pf.tick, curP1x, curP1y, pf.p1x, pf.p1y,
                    curP1x - pf.p1x, curP1y - pf.p1y);
            }

            const float preP1x = playLayer->m_player1 ? playLayer->m_player1->getPositionX() : pf.p1x;
            const float preP1y = playLayer->m_player1 ? playLayer->m_player1->getPositionY() : pf.p1y;
            const double liveVyBeforePin = playLayer->m_player1 ? playLayer->m_player1->m_yVelocity : 0.0;
            const double liveVybBeforePin = playLayer->m_player1 ? playLayer->m_player1->m_yVelocityBeforeSlope : 0.0;
            const float liveRotBeforePin = playLayer->m_player1 ? playLayer->m_player1->getRotation() : 0.f;
            const float dx0 = preP1x - pf.p1x;
            const float dy0 = preP1y - pf.p1y;
            constexpr float kReconcileSkipPx = 60.0f;
            if (dx0 * dx0 + dy0 * dy0 > kReconcileSkipPx * kReconcileSkipPx) {
                float const dx1 = pf.p1x - preP1x;
                float const dy1 = pf.p1y - preP1y;
                float const d1 = std::sqrt(dx1 * dx1 + dy1 * dy1);
                constexpr float kRouteBehindXEps = 1.0f;
                bool const routeBehind = dx1 < -kRouteBehindXEps;
                if (playLayer->m_player1 && !routeBehind && d1 > 0.0001f) {
                    bool const sameX = std::abs(dx1) <= kRouteBehindXEps;
                    constexpr float kSnapEscalationPx = 120.0f;
                    if (d1 >= kSnapEscalationPx) {
                        if (g_deferTeleportToGdTick == effectiveTick) {
                            g_deferTeleportToGdTick = -1;
                            skkbot2::log::info(
                                "reconcilePF defer (ahead teleport): tick={} pfIdx={}/{} cur=({:.1f},{:.1f}) want=({:.1f},{:.1f}) dist={:.1f}",
                                effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                                preP1x, preP1y, pf.p1x, pf.p1y, d1);
                            ++engine->perFramePlaybackIndex;
                            ++framesAppliedThisTick;
                            continue;
                        }
                        const float snapDx = pf.p1x - preP1x;
                        pinPlayerPosition(playLayer->m_player1, { pf.p1x, pf.p1y });
                        playLayer->m_player1->m_yVelocity = pf.p1vy;
                        playLayer->m_player1->m_yVelocityBeforeSlope = pf.p1vyb;
                        if (std::abs(snapDx) > 60.0f) {
                            playLayer->m_gameState.m_cameraPosition.x += snapDx;
                        }
                        engine->postCollisionPinP1 = true;
                        engine->postCollisionPinP1x = pf.p1x;
                        engine->postCollisionPinP1y = pf.p1y;
                        engine->postCollisionPinP1vy = pf.p1vy;
                        engine->postCollisionPinP1vyb = pf.p1vyb;
                        engine->postCollisionPinP1onG = playLayer->m_player1->m_isOnGround;
                        skkbot2::log::info(
                            "reconcilePF snap (large gap): tick={} pfIdx={}/{} cur=({:.1f},{:.1f})->want({:.1f},{:.1f}) dist={:.1f} sameX={} camDx={:.1f}",
                            effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                            preP1x, preP1y, pf.p1x, pf.p1y, d1, sameX ? 1 : 0, snapDx);
                        ++engine->perFramePlaybackIndex;
                        ++framesAppliedThisTick;
                        continue;
                    }
                    float const nx = preP1x + dx1 / d1 * ReplayEngine::kSeamGlideStepPx;
                    float const ny = preP1y + dy1 / d1 * ReplayEngine::kSeamGlideStepPx;
                    pinPlayerPosition(playLayer->m_player1, { nx, ny });
                    playLayer->m_player1->m_yVelocity = pf.p1vy;
                    playLayer->m_player1->m_yVelocityBeforeSlope = pf.p1vyb;
                    engine->postCollisionPinP1 = true;
                    engine->postCollisionPinP1x = nx;
                    engine->postCollisionPinP1y = ny;
                    engine->postCollisionPinP1vy = pf.p1vy;
                    engine->postCollisionPinP1vyb = pf.p1vyb;
                    engine->postCollisionPinP1onG = playLayer->m_player1->m_isOnGround;
                    skkbot2::log::info(
                        "reconcilePF glide step: tick={} pfIdx={}/{} cur=({:.1f},{:.1f})->({:.1f},{:.1f}) want=({:.1f},{:.1f}) dist={:.1f} sameX={}",
                        effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                        preP1x, preP1y, nx, ny, pf.p1x, pf.p1y, d1,
                        sameX ? 1 : 0);
                    ++engine->perFramePlaybackIndex;
                    ++framesAppliedThisTick;
                    continue;
                }
                skkbot2::log::info(
                    "reconcilePF SKIP (route behind): tick={} pfIdx={}/{} pf.tick={} cur=({:.1f},{:.1f}) want=({:.1f},{:.1f}) dist={:.1f} dx={:.1f}",
                    effectiveTick, engine->perFramePlaybackIndex, perFrames->size(),
                    pf.tick, preP1x, preP1y, pf.p1x, pf.p1y, d1, dx1);
                ++engine->perFramePlaybackIndex;
                ++framesAppliedThisTick;
                continue;
            }

            if (playLayer->m_player1) {
                bool leavePosition = false;
                float pinX = pf.p1x;
                float pinY = pf.p1y;
                {
                    float const dx1 = pf.p1x - preP1x;
                    float const dy1 = pf.p1y - preP1y;
                    float const d1 = std::sqrt(dx1 * dx1 + dy1 * dy1);
                    constexpr float kRouteBehindXEps = 1.0f;
                    bool const routeBehind = dx1 < -kRouteBehindXEps;
                    if (!routeBehind) {
                        if (d1 > ReplayEngine::kSeamGlideStepPx) {
                            pinX = preP1x + dx1 / d1 * ReplayEngine::kSeamGlideStepPx;
                            pinY = preP1y + dy1 / d1 * ReplayEngine::kSeamGlideStepPx;
                        } else {
                            engine->seamGlideUntilTick = -1;
                        }
                    } else if (d1 <= ReplayEngine::kSeamGlideStepPx) {
                        engine->seamGlideUntilTick = -1;
                    } else {
                        leavePosition = true;
                    }
                }
                if (!leavePosition) {
                    pinPlayerPosition(playLayer->m_player1, { pinX, pinY });
                    engine->postCollisionPinP1 = true;
                    engine->postCollisionPinP1x = pinX;
                    engine->postCollisionPinP1y = pinY;
                    engine->postCollisionPinP1vy = playLayer->m_player1->m_yVelocity;
                    engine->postCollisionPinP1vyb = playLayer->m_player1->m_yVelocityBeforeSlope;
                    engine->postCollisionPinP1onG = playLayer->m_player1->m_isOnGround;
                }
                if (effectiveTick < gTraceWindowEnd) {
                    logP1TraceLine(
                        "RECON", effectiveTick,
                        preP1x, preP1y, liveVyBeforePin, liveVybBeforePin, liveRotBeforePin,
                        pf.p1x, pf.p1y, pf.p1vy, pf.p1vyb, pf.p1rot,
                        preP1x - pf.p1x, preP1y - pf.p1y,
                        liveVyBeforePin - pf.p1vy, liveVybBeforePin - pf.p1vyb,
                        liveRotBeforePin - pf.p1rot,
                        (pf.p1vis & kVisualGravityNegative) ? 1 : 0,
                        (pf.p1vis & kVisualUpsideDown) ? 1 : 0,
                        (pf.p1vis & kVisualDashing) ? 1 : 0,
                        pf.p1RingId);
                }
                playLayer->m_player1->m_yVelocity = pf.p1vy;
                playLayer->m_player1->m_yVelocityBeforeSlope = pf.p1vyb;
                playLayer->m_player1->setRotation(pf.p1rot);
                if (playLayer->m_player1->m_isBall) {
                    playLayer->m_player1->m_rotationSpeed = 0.f;
                }
                {
                    const bool wantGravNeg = (pf.p1vis & kVisualGravityNegative) != 0;
                    const bool wantUD      = (pf.p1vis & kVisualUpsideDown) != 0;
                    const bool curGravNeg  = playLayer->m_player1->m_gravity < 0.0;
                    const bool curUD       = playLayer->m_player1->m_isUpsideDown;
                    if (curGravNeg != wantGravNeg || curUD != wantUD) {
                        const int lag = effectiveTick - pf.tick;
                        if (std::abs(lag) <= 8) {
                            float mainY = (playLayer->m_player1 && playLayer->m_player1->m_mainLayer)
                                ? playLayer->m_player1->m_mainLayer->getScaleY() : 0.f;
                            skkbot2::log::info(
                                "RECON ud: tick={} pfTick={} lag={} p1 cur(g={} ud={}) -> want(g={} ud={}) p1vis=0x{:02x} mainY={:.2f} veh={:.3f}",
                                effectiveTick, pf.tick, lag,
                                curGravNeg ? 1 : 0, curUD ? 1 : 0,
                                wantGravNeg ? 1 : 0, wantUD ? 1 : 0,
                                static_cast<int>(pf.p1vis),
                                mainY, playLayer->m_player1 ? playLayer->m_player1->m_vehicleSize : 0.f);
                        }
                    }
                    const bool changedGrav = (curGravNeg != wantGravNeg);
                    const bool changedUD = (curUD != wantUD);
                    if (changedGrav) {
                        double mag = std::abs(playLayer->m_player1->m_gravity);
                        if (mag < 0.001) mag = 1.0;
                        playLayer->m_player1->m_gravity = wantGravNeg ? -mag : mag;
                        if (playLayer->m_player1->m_isRobot) {
                            playLayer->m_player1->m_wasRobotJump = false;
                        }
                    }
                    if (changedUD) {
                        playLayer->m_player1->m_isUpsideDown = wantUD;
                        playLayer->m_player1->m_stateFlipGravity = wantUD ? 1 : 0;
                    }
                    {
                        auto* po = playLayer->m_player1;
                        bool needArt = changedGrav || changedUD;
                        float mainYBefore = -9.f;
                        float wantScaleY = 0.f;
                        float wantRot = 0.f;
                        if (po->m_mainLayer) {
                            mainYBefore = po->m_mainLayer->getScaleY();
                            const float wantFlip = wantUD ? -1.0f : 1.0f;
                            const bool normalLike = po->m_isSwing || po->m_isBall || po->isInNormalMode();
                            wantScaleY = normalLike ? 1.0f : ((po->m_isSideways ? -1.0f : 1.0f) * wantFlip);
                            wantRot = po->m_isSideways ? -90.0f : 0.0f;
                            if (!needArt) {
                                const float gotRot = po->m_mainLayer->getRotation();
                                needArt = (std::abs(mainYBefore - wantScaleY) > 0.01f) ||
                                          (std::abs(gotRot - wantRot) > 0.01f);
                            }
                        }
                        if (needArt) {
                            po->updatePlayerArt();
                            float const mainYAfter = po->m_mainLayer ? po->m_mainLayer->getScaleY() : -9.f;
                            skkbot2::log::debug(
                                "RECON vis-grav: tick={} pfTick={} p1 want(g={} ud={}) mainY {:.2f}->{:.2f} wantY={:.2f} changed(g={} ud={})",
                                effectiveTick, pf.tick,
                                wantGravNeg ? 1 : 0, wantUD ? 1 : 0,
                                mainYBefore, mainYAfter, wantScaleY,
                                changedGrav ? 1 : 0, changedUD ? 1 : 0);
                        }
                    }
                }
                if (pf.p1RingId != 0) {
                    reattachDashRing(playLayer, playLayer->m_player1, pf.p1RingId, pf.tick,
                                     engine->dashReattachLast[0], pf.p1vy, pf.p1vyb);
                }
                {
                    const bool wantDash = (pf.p1vis & kVisualDashing) != 0;
                    if (playLayer->m_player1->m_isDashing != wantDash) {
                        playLayer->m_player1->m_isDashing = wantDash;
                    }
                }
            }
            if (pf.hasPlayer2 && playLayer->m_player2) {
                if (pf.p2x == 0.0f && pf.p2y == 0.0f
                    && playLayer->m_player2->getParent() != nullptr) {
                } else {
                    pinPlayerPosition(playLayer->m_player2, { pf.p2x, pf.p2y });
                    playLayer->m_player2->m_yVelocity = pf.p2vy;
                    playLayer->m_player2->m_yVelocityBeforeSlope = pf.p2vyb;
                    playLayer->m_player2->setRotation(pf.p2rot);
                    if (playLayer->m_player2->m_isBall) {
                        playLayer->m_player2->m_rotationSpeed = 0.f;
                    }
                    engine->postCollisionPinP2 = true;
                    engine->postCollisionPinP2x = pf.p2x;
                    engine->postCollisionPinP2y = pf.p2y;
                    engine->postCollisionPinP2vy = pf.p2vy;
                    engine->postCollisionPinP2vyb = pf.p2vyb;
                    engine->postCollisionPinP2onG = playLayer->m_player2->m_isOnGround;
                }
                {
                    const bool wantGravNeg = (pf.p2vis & kVisualGravityNegative) != 0;
                    const bool wantUD      = (pf.p2vis & kVisualUpsideDown) != 0;
                    const bool curGravNeg  = playLayer->m_player2->m_gravity < 0.0;
                    const bool curUD       = playLayer->m_player2->m_isUpsideDown;
                    if (curGravNeg != wantGravNeg || curUD != wantUD) {
                        const int lag = effectiveTick - pf.tick;
                        if (wantUD != wantGravNeg) {
                            skkbot2::log::info(
                                "RECON ud[BUG-04]: tick={} pfTick={} lag={} p2 cur(g={} ud={}) -> want(g={} ud={}) p2vis=0x{:02x}",
                                effectiveTick, pf.tick, lag,
                                curGravNeg ? 1 : 0, curUD ? 1 : 0,
                                wantGravNeg ? 1 : 0, wantUD ? 1 : 0,
                                static_cast<int>(pf.p2vis));
                        } else {
                            skkbot2::log::debug(
                                "RECON ud[BUG-04]: tick={} pfTick={} lag={} p2 cur(g={} ud={}) -> want(g={} ud={}) p2vis=0x{:02x}",
                                effectiveTick, pf.tick, lag,
                                curGravNeg ? 1 : 0, curUD ? 1 : 0,
                                wantGravNeg ? 1 : 0, wantUD ? 1 : 0,
                                static_cast<int>(pf.p2vis));
                        }
                    }
                    const bool changedGrav = (curGravNeg != wantGravNeg);
                    const bool changedUD = (curUD != wantUD);
                    if (changedGrav) {
                        double mag = std::abs(playLayer->m_player2->m_gravity);
                        if (mag < 0.001) mag = 1.0;
                        playLayer->m_player2->m_gravity = wantGravNeg ? -mag : mag;
                        if (playLayer->m_player2->m_isRobot) {
                            playLayer->m_player2->m_wasRobotJump = false;
                        }
                    }
                    if (changedUD) {
                        playLayer->m_player2->m_isUpsideDown = wantUD;
                        playLayer->m_player2->m_stateFlipGravity = wantUD ? 1 : 0;
                    }
                    {
                        auto* po = playLayer->m_player2;
                        bool needArt = changedGrav || changedUD;
                        float mainYBefore = -9.f;
                        float wantScaleY = 0.f;
                        float wantRot = 0.f;
                        if (po->m_mainLayer) {
                            mainYBefore = po->m_mainLayer->getScaleY();
                            const float wantFlip = wantUD ? -1.0f : 1.0f;
                            const bool normalLike = po->m_isSwing || po->m_isBall || po->isInNormalMode();
                            wantScaleY = normalLike ? 1.0f : ((po->m_isSideways ? -1.0f : 1.0f) * wantFlip);
                            wantRot = po->m_isSideways ? -90.0f : 0.0f;
                            if (!needArt) {
                                const float gotRot = po->m_mainLayer->getRotation();
                                needArt = (std::abs(mainYBefore - wantScaleY) > 0.01f) ||
                                          (std::abs(gotRot - wantRot) > 0.01f);
                            }
                        }
                        if (needArt) {
                            po->updatePlayerArt();
                            float const mainYAfter = po->m_mainLayer ? po->m_mainLayer->getScaleY() : -9.f;
                            skkbot2::log::debug(
                                "RECON vis-grav: tick={} pfTick={} p2 want(g={} ud={}) mainY {:.2f}->{:.2f} wantY={:.2f} changed(g={} ud={})",
                                effectiveTick, pf.tick,
                                wantGravNeg ? 1 : 0, wantUD ? 1 : 0,
                                mainYBefore, mainYAfter, wantScaleY,
                                changedGrav ? 1 : 0, changedUD ? 1 : 0);
                        }
                    }
                }
                if (pf.p2RingId != 0) {
                    reattachDashRing(playLayer, playLayer->m_player2, pf.p2RingId, pf.tick,
                                     engine->dashReattachLast[1], pf.p2vy, pf.p2vyb);
                }
                {
                    const bool wantDash = (pf.p2vis & kVisualDashing) != 0;
                    if (playLayer->m_player2->m_isDashing != wantDash) {
                        playLayer->m_player2->m_isDashing = wantDash;
                    }
                }
            }

            const float dx = preP1x - pf.p1x;
            const float dy = preP1y - pf.p1y;
            const float drift = std::max(std::abs(dx), std::abs(dy));
            if (drift > engine->playDriftMax) {
                engine->playDriftMax = drift;
                engine->playDriftMaxTick = pf.tick;
            }
            if (drift > 1.2f && pf.tick - engine->playDriftLastLogTick >= 240) {
                engine->playDriftLastLogTick = pf.tick;
                skkbot2::log::info(
                    "pre-reconcile physics delta: tick={} dx={:.3f} dy={:.3f} "
                    "(max {:.3f}px@{}; position is reconciled afterward)",
                    pf.tick, dx, dy, engine->playDriftMax, engine->playDriftMaxTick);
            }

            ++engine->perFramePlaybackIndex;
            ++framesAppliedThisTick;
        }

        if (framesAppliedThisTick > 1 && engine->perFrameReconciliationCatchUps < 20) {
            ++engine->perFrameReconciliationCatchUps;
            skkbot2::log::info(
                "RECON catch-up[{}]: tick={} applied={} frames in one tick (pfIdx={}/{})",
                engine->perFrameReconciliationCatchUps,
                effectiveTick, framesAppliedThisTick,
                engine->perFramePlaybackIndex, perFrames->size());
        }
    }

    void dispatchPlaybackInputsPre(int tick, int stepDelta) {
        auto* engine = ReplayEngine::get();
        if (m_levelEndAnimationStarted || !engine->hasMacro()) {
            return;
        }
        if (m_player1->m_isDead) {
            return;
        }

        static int dispatchCount = 0;
        if (++dispatchCount <= 5 || dispatchCount % 240 == 0) {
            auto* sk = engine->activeSk;
            auto* list = sk ? engine->activeSkInputs() : nullptr;
            int first0 = list && list->size() > 0 ? (*list)[0].tick : -1;
            int first1 = list && list->size() > 1 ? (*list)[1].tick : -1;
            int first2 = list && list->size() > 2 ? (*list)[2].tick : -1;
            skkbot2::log::debug("dispatchPre: tick={} effectiveTick={} idx={} inputs={} sk={} anchors={} offset={} first=[{},{},{}]",
                tick, tick + engine->tickOffset, engine->executeIndex,
                sk ? static_cast<int>(sk->inputs.size()) : 0,
                engine->skMode ? 1 : 0,
                sk ? static_cast<int>(sk->anchors.size()) : 0,
                engine->tickOffset, first0, first1, first2);
        }

        int effectiveTick = tick + engine->tickOffset;
        engine->lastDispatchEffectiveTick = effectiveTick;

        if (!shouldUseInputOnlySkPlayback() && !shouldUseInputOnlyGDRPlayback()) {
            m_fields->macroInput = true;
            if (engine->skMode && engine->activeSk) {
                dispatchSkInputs(tick, effectiveTick, stepDelta);
            } else if (engine->activeMacro) {
                dispatchGDRInputs(tick, effectiveTick, stepDelta);
            }
            m_fields->macroInput = false;
        }

        engine->respawnTickIndex = -1;
    }

    void executeTick(int tick, int stepDelta) {
        auto* engine = ReplayEngine::get();
        if (m_levelEndAnimationStarted || !engine->hasMacro()) {
            return;
        }

        if (m_player1->m_isDead) {
            m_player1->releaseAllButtons();
            if (m_player2) m_player2->releaseAllButtons();
            {
                static int lastDeadLogTick = -1;
                int const effTick = tick + engine->tickOffset;
                if (lastDeadLogTick < 0 || effTick - lastDeadLogTick >= 120) {
                    lastDeadLogTick = effTick;
                    skkbot2::log::info(
                        "executeTick paused (player dead): tick={} liveY={:.1f}",
                        effTick, m_player1 ? m_player1->getPositionY() : 0.f);
                }
            }
            return;
        }

        if (engine->playbackExhaustionNotified) {
            return;
        }

        int effectiveTick = tick + engine->tickOffset;

        reconcileAnchors(effectiveTick);
        engine->gravStateProbe("playRaw", effectiveTick, m_player1, m_player2);
        engine->gravDiffProbe("raw", effectiveTick, m_player1, m_player2);
        reconcilePerFrames(effectiveTick);
        engine->gravStateProbe("play", effectiveTick, m_player1, m_player2);
        engine->gravDiffProbe("applied", effectiveTick, m_player1, m_player2);
        {
            auto heldBit = [](PlayerObject* p) -> int {
                if (!p) return -1;
                const auto& hb = p->m_holdingButtons;
                auto it = hb.find(1);
                return it == hb.end() ? 0 : (it->second ? 1 : 0);
            };
            const int hp1 = heldBit(m_player1);
            const int hp2 = heldBit(m_player2);
            if (hp1 != engine->holdProbeLast[0] || hp2 != engine->holdProbeLast[1]) {
                engine->holdProbeLast[0] = hp1;
                engine->holdProbeLast[1] = hp2;
                skkbot2::log::debug("hold probe[play]: tick={} p1={} p2={}", effectiveTick, hp1, hp2);
            }
        }

        if (engine->skMode) {
            if (auto* anchors = engine->activeAnchors(); anchors && engine->playbackAnchorIndex > 0) {
                const size_t ai = engine->playbackAnchorIndex - 1;
                auto const& auditAnchor = anchors->at(ai);
                if (auditAnchor.tick == effectiveTick && auditAnchor.rng.fastRandState != 0) {
                    const uintptr_t liveRng = GameToolbox::getfast_srand();
                    if (liveRng != auditAnchor.rng.fastRandState) {
                        if (engine->rngStreamMismatchReports < 6) {
                            ++engine->rngStreamMismatchReports;
                            int lag = -1;
                            for (int back = 1; back <= 3 && ai >= static_cast<size_t>(back); ++back) {
                                if (anchors->at(ai - back).rng.fastRandState == liveRng) {
                                    lag = back;
                                    break;
                                }
                            }
                            skkbot2::log::warn("rng stream relocked: tick={} live=0x{:X} recorded=0x{:X} lag={}",
                                effectiveTick,
                                static_cast<unsigned long long>(liveRng),
                                static_cast<unsigned long long>(auditAnchor.rng.fastRandState),
                                lag);
                        }
                        GameToolbox::fast_srand(auditAnchor.rng.fastRandState);
                    }
                    if (auditAnchor.rng.teleportState != 0) {
                        *skk::gdTeleportRng() = auditAnchor.rng.teleportState;
                    }
                    if (auditAnchor.rng.shakeState != 0) {
                        skk::shakeStateSet(auditAnchor.rng.shakeState);
                    }
                }
            }
        }

        if (!engine->playbackExhaustionNotified) {
            bool exhausted = false;
            int totalInputs = 0;
            if (engine->skMode) {
                if (auto* list = engine->activeSkInputs(); list && !list->empty() &&
                    engine->executeIndex >= list->size()) {
                    exhausted = true;
                    totalInputs = static_cast<int>(list->size());
                }
            } else if (engine->activeMacro) {
                auto& inputList = engine->activeMacro->inputs;
                if (!inputList.empty() && engine->executeIndex >= inputList.size()) {
                    exhausted = true;
                    totalInputs = static_cast<int>(inputList.size());
                }
            }
            if (exhausted) {
                engine->playbackExhaustionNotified = true;
                skkbot2::log::warn("PLAY: all {} inputs of the active segment dispatched (tick={}); "
                                   "switching to MODE_DISABLED to hand control to vanilla GD",
                                   totalInputs, effectiveTick);
                m_player1->releaseAllButtons();
                if (m_player2) m_player2->releaseAllButtons();
                engine->inputIgnored = false;
                engine->engineMode = MODE_DISABLED;
            }
        }

        if (engine->shouldTriggerPersistencePlaybackDeath(effectiveTick)) {
            skkbot2::log::info("PLAY: forced chain death at tick={} (recorded attempt death)", effectiveTick);
            if (auto* playLayer = PlayLayer::get()) {
                if (auto* deathPlayer = engine->persistencePlaybackDeathPlayer(playLayer)) {
                    engine->markPersistencePlaybackDeathPending();
                    playLayer->destroyPlayer(deathPlayer, nullptr);
                }
            }
        }
    }

#ifdef GEODE_IS_MACOS
    void macSubstepDispatch() {
        auto* engine = ReplayEngine::get();
        if (!engine || engine->engineMode != MODE_EXECUTE || !engine->hasMacro()) {
            return;
        }
        int tick = tick_util::current(this, engine);
        executeTick(tick, 0);
        processInputOnly(shouldUseInputOnlySkPlayback(), [&](int p) { dispatchInputOnlySkInputs(p); });
        processInputOnly(shouldUseInputOnlyGDRPlayback(), [&](int p) { dispatchGDRInputsOnly(p); });
    }
#endif

    void processQueuedButtons(float dt, bool clearInputQueue) {
        auto* engine = ReplayEngine::get();
        AccuracyMode captureAccuracy = engine->skMode
            ? (engine->activeSk ? engine->activeSk->accuracyMode : engine->selectedAccuracyMode)
            : (engine->activeMacro ? engine->activeMacro->accuracyMode : engine->selectedAccuracyMode);
        bool capturingCBS = engine->engineMode == MODE_CAPTURE &&
            ReplayEngine::runtimeAccuracyModeFor(captureAccuracy) == AccuracyMode::CBS;

        engine->queuedCaptureCommands.clear();
        engine->cbsCaptureProcessingQueue = false;
        if (capturingCBS && !engine->captureIgnored && !engine->simulatingPath) {
            for (auto const& command : m_queuedButtons) {
                int button = static_cast<int>(command.m_button);
                if (isTrackedHoldButton(button)) {
                    engine->queueCbsCaptureCommand(button, command.m_isPush, command.m_isPlayer2, command.m_timestamp);
                }
            }
            engine->cbsCaptureProcessingQueue = true;
        }

        bool previousMacroInput = m_fields->macroInput;
#ifdef GEODE_IS_MACOS
        if (!engine->simulatingPath && !engine->substepMidStep) {
            macSubstepDispatch();
        }
#endif
        const bool dropUserInput =
            engine->engineMode == MODE_EXECUTE && engine->manualInputIgnoredActive();
        if (dropUserInput) {
            m_queuedButtons.clear();
            for (auto const& command : m_fields->queueMirror) {
                m_queuedButtons.push_back(command);
            }
        }
        m_fields->queueMirror.clear();
        const bool previousDraining = m_fields->drainingQueue;
        m_fields->drainingQueue = true;
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
        m_fields->drainingQueue = previousDraining;

        processInputOnly(shouldUseInputOnlySkPlayback(), [&](int p) { dispatchInputOnlySkInputs(p); });
        processInputOnly(shouldUseInputOnlyGDRPlayback(), [&](int p) { dispatchGDRInputsOnly(p); });

        m_fields->macroInput = previousMacroInput;
#ifdef GEODE_IS_MACOS
        if (engine->engineMode == MODE_CAPTURE && !engine->simulatingPath && !engine->substepMidStep) {
            captureTick(tick_util::current(this, engine));
        }
#endif
        engine->cbsCaptureProcessingQueue = false;
        engine->queuedCaptureCommands.clear();

        engine->clearQueuedMacroCommands();
    }

    void handleButton(bool hold, int button, bool player2) {
        if (!skk::gameplay::isGameplayActive()) {
            return GJBaseGameLayer::handleButton(hold, button, player2);
        }

        auto* engine = ReplayEngine::get();
        if (skkbot2::capture_reconciliation::active()) {
            const bool previous = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            GJBaseGameLayer::handleButton(hold, button, player2);
            g_diagInVanillaHandleButton = previous;
            skkbot2::log::debug(
                "[SKK] capture internal-reconciliation: button={} rawP2={} down={} (vanilla, без повторной записи)",
                button, player2, hold);
            return;
        }
        bool macroInput = m_fields->macroInput || engine->substepMacroDispatch;

        if (button == 1 && !macroInput && !Autoclicker::get()->isAutoclickerInput) {
            Autoclicker::get()->trackUserInput(hold, player2);
        }

        if (g_perFrameReleaseSync && !hold && engine->engineMode == MODE_CAPTURE && engine->hasMacro()) {
            bool recordPlayer2 = player2;
            if (!keepSecondPlayerSlot(this)) {
                recordPlayer2 = false;
            }
            int recordSlot = recordPlayer2 ? 1 : 0;
            PlayerObject* targetPlayer = recordPlayer2 ? m_player2 : m_player1;
            bool trackHoldTransition = isTrackedHoldButton(button) && targetPlayer;

            auto holdBitOf = [button](PlayerObject* p) -> int {
                if (!p) return 0;
                const auto& hb = p->m_holdingButtons;
                auto it = hb.find(button);
                return it == hb.end() ? 0 : (it->second ? 1 : 0);
            };
            int p1Before = holdBitOf(m_player1);
            int p2Before = holdBitOf(m_player2);
            bool wasHeld = trackHoldTransition ? (targetPlayer ? holdBitOf(targetPlayer) : 0) : false;
            const int paramShadowIndex = recordSlot * 3 + (button - 1);
            const bool shadowHeld = trackHoldTransition && engine->recordedHoldShadow[paramShadowIndex];

            int effSlot = recordSlot;
            int p1After = holdBitOf(m_player1);
            int p2After = holdBitOf(m_player2);
            if (trackHoldTransition && p2After != p2Before && !(p1After != p1Before)) {
                effSlot = 1;
            } else if (trackHoldTransition && p1After != p1Before && !(p2After != p2Before)) {
                effSlot = 0;
            }
            const int effBefore = effSlot == 1 ? p2Before : p1Before;
            const bool effChanged = (effSlot == 1 ? (p2After != p2Before) : (p1After != p1Before));

            bool realTransition = (effChanged ? effBefore == 1 : wasHeld) || shadowHeld;
            if (trackHoldTransition) {
                engine->recordedHoldShadow[paramShadowIndex] = hold;
            }
            if (realTransition && !engine->captureIgnored && !engine->simulatingPath && !m_player1->m_isDead) {
                int recordTick = tick_util::current(this, engine);
                float basePhase = static_cast<float>(std::max(0, m_currentStep - engine->tickStartStep));
                AccuracyMode accuracyMode = engine->skMode
                    ? (engine->activeSk ? engine->activeSk->accuracyMode : engine->selectedAccuracyMode)
                    : (engine->activeMacro ? engine->activeMacro->accuracyMode : engine->selectedAccuracyMode);
                float stepOffset = usesStepBasedAccuracy(accuracyMode) ? basePhase : 0.0f;
                double cbsTimeOffset = -1.0;

                if (usesTimedAccuracy(accuracyMode)) {
                    double wallPhase = engine->cbsPhaseFromInputWall();
                    if (wallPhase >= 0.0) {
                        cbsTimeOffset = wallPhase;
                    }
                }

                if (engine->skMode && engine->activeSk) {
                    if (!usesTimedAccuracy(engine->activeSk->accuracyMode)) {
                        stepOffset = 0.0f;
                        cbsTimeOffset = -1.0;
                    }
                    engine->recordSkAction(recordTick, button, recordPlayer2, hold, stepOffset, cbsTimeOffset);
                } else if (engine->activeMacro) {
                    if (!usesTimedAccuracy(engine->activeMacro->accuracyMode)) {
                        stepOffset = 0.0f;
                    }
                    engine->activeMacro->recordAction(recordTick, button, recordPlayer2, hold, stepOffset);
                }
                skkbot2::log::debug("capture input: tick={} button={} p2={} pressed={} via=releasesync",
                    recordTick, button, recordPlayer2, hold);
                engine->markActiveMacroDirty();
                engine->macroInputActive = true;
                engine->triggerAudio(recordPlayer2, button, hold);
            }
            return;
        }

        if (g_perFramePressSync && hold && engine->engineMode == MODE_CAPTURE && engine->hasMacro()) {
            bool recordPlayer2 = player2;
            if (!keepSecondPlayerSlot(this)) {
                recordPlayer2 = false;
            }
            int recordSlot = recordPlayer2 ? 1 : 0;
            PlayerObject* targetPlayer = recordPlayer2 ? m_player2 : m_player1;
            bool trackHoldTransition = isTrackedHoldButton(button) && targetPlayer;

            auto holdBitOf = [button](PlayerObject* p) -> int {
                if (!p) return 0;
                const auto& hb = p->m_holdingButtons;
                auto it = hb.find(button);
                return it == hb.end() ? 0 : (it->second ? 1 : 0);
            };
            int p1Before = holdBitOf(m_player1);
            int p2Before = holdBitOf(m_player2);
            bool wasHeld = trackHoldTransition ? (targetPlayer ? holdBitOf(targetPlayer) : 0) : false;
            const int paramShadowIndex = recordSlot * 3 + (button - 1);
            const bool shadowHeld = trackHoldTransition && engine->recordedHoldShadow[paramShadowIndex];

            int effSlot = recordSlot;
            int p1After = holdBitOf(m_player1);
            int p2After = holdBitOf(m_player2);
            if (trackHoldTransition && p2After != p2Before && !(p1After != p1Before)) {
                effSlot = 1;
            } else if (trackHoldTransition && p1After != p1Before && !(p2After != p2Before)) {
                effSlot = 0;
            }
            const int effBefore = effSlot == 1 ? p2Before : p1Before;
            const bool effChanged = (effSlot == 1 ? (p2After != p2Before) : (p1After != p1Before));

            bool realTransition = effChanged ? (effBefore == 0) : !wasHeld;
            if (trackHoldTransition) {
                engine->recordedHoldShadow[paramShadowIndex] = hold;
            }
            if (realTransition && !engine->captureIgnored && !engine->simulatingPath && !m_player1->m_isDead) {
                int recordTick = tick_util::current(this, engine);
                float basePhase = static_cast<float>(std::max(0, m_currentStep - engine->tickStartStep));
                AccuracyMode accuracyMode = engine->skMode
                    ? (engine->activeSk ? engine->activeSk->accuracyMode : engine->selectedAccuracyMode)
                    : (engine->activeMacro ? engine->activeMacro->accuracyMode : engine->selectedAccuracyMode);
                float stepOffset = usesStepBasedAccuracy(accuracyMode) ? basePhase : 0.0f;
                double cbsTimeOffset = -1.0;

                if (usesTimedAccuracy(accuracyMode)) {
                    double wallPhase = engine->cbsPhaseFromInputWall();
                    if (wallPhase >= 0.0) {
                        cbsTimeOffset = wallPhase;
                    }
                }

                if (engine->skMode && engine->activeSk) {
                    if (!usesTimedAccuracy(engine->activeSk->accuracyMode)) {
                        stepOffset = 0.0f;
                        cbsTimeOffset = -1.0;
                    }
                    engine->recordSkAction(recordTick, button, recordPlayer2, hold, stepOffset, cbsTimeOffset);
                } else if (engine->activeMacro) {
                    if (!usesTimedAccuracy(engine->activeMacro->accuracyMode)) {
                        stepOffset = 0.0f;
                    }
                    engine->activeMacro->recordAction(recordTick, button, recordPlayer2, hold, stepOffset);
                }
                skkbot2::log::debug("capture input: tick={} button={} p2={} pressed={} via=presssync",
                    recordTick, button, recordPlayer2, hold);
                engine->markActiveMacroDirty();
                engine->macroInputActive = true;
                engine->triggerAudio(recordPlayer2, button, hold);
            }
            return;
        }

        if (engine->engineMode == MODE_DISABLED) {
            const bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            GJBaseGameLayer::handleButton(hold, button, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            engine->triggerAudio(player2, button, hold);
            return;
        }

        if (engine->engineMode == MODE_EXECUTE) {
            if (engine->manualInputIgnoredActive() && !macroInput) {
                return;
            }
            const bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            GJBaseGameLayer::handleButton(hold, button, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            if (!macroInput) {
                engine->triggerAudio(player2, button, hold);
            }
            return;
        }

        if (shouldBlockDeferredCapture(this, engine, button, hold, player2, tick_util::current(this, engine))) {
            return;
        }

        if (engine->engineMode != MODE_CAPTURE || !engine->hasMacro()) {
            const bool prevInVanilla = g_diagInVanillaHandleButton;
            g_diagInVanillaHandleButton = true;
            GJBaseGameLayer::handleButton(hold, button, player2);
            g_diagInVanillaHandleButton = prevInVanilla;
            engine->triggerAudio(player2, button, hold);
            return;
        }

        bool recordPlayer2 = player2;
        if (!keepSecondPlayerSlot(this)) {
            recordPlayer2 = false;
        }

        int recordSlot = recordPlayer2 ? 1 : 0;
        PlayerObject* targetPlayer = recordPlayer2 ? m_player2 : m_player1;
        bool trackHoldTransition = isTrackedHoldButton(button) && targetPlayer;
        auto holdBitOf = [button](PlayerObject* p) -> int {
            if (!p) return 0;
            const auto& hb = p->m_holdingButtons;
            auto it = hb.find(button);
            return it == hb.end() ? 0 : (it->second ? 1 : 0);
        };
        int p1Before = holdBitOf(m_player1);
        int p2Before = holdBitOf(m_player2);
        bool wasHeld = trackHoldTransition ? (targetPlayer ? holdBitOf(targetPlayer) : 0) : false;
        const int paramShadowIndex = recordSlot * 3 + (button - 1);
        const bool shadowHeld = trackHoldTransition && engine->recordedHoldShadow[paramShadowIndex];
        AccuracyMode accuracyMode = engine->skMode
            ? (engine->activeSk ? engine->activeSk->accuracyMode : engine->selectedAccuracyMode)
            : (engine->activeMacro ? engine->activeMacro->accuracyMode : engine->selectedAccuracyMode);
        bool recordingCBS = ReplayEngine::runtimeAccuracyModeFor(accuracyMode) == AccuracyMode::CBS;
        auto exactCbsCommand = recordingCBS
            ? engine->popCbsCaptureCommand(button, hold, player2)
            : std::optional<ReplayEngine::QueuedCaptureCommand> {};

        if (engine->engineMode == MODE_CAPTURE && button <= 2) {
            skkbot2::log::debug(
                "raw btn: tick={} down={} button={} p2={} slot={} preHold={} dual={} dead={} ignore={}",
                tick_util::current(this, engine), hold, button, player2, recordSlot,
                trackHoldTransition ? (wasHeld ? 1 : 0) : -1,
                keepSecondPlayerSlot(this) ? 1 : 0,
                m_player1 && m_player1->m_isDead ? 1 : 0,
                engine->captureIgnored ? 1 : 0);
        }

        const int eventTick = tick_util::current(this, engine);

        const bool prevInVanilla = g_diagInVanillaHandleButton;
        g_diagInVanillaHandleButton = true;
        GJBaseGameLayer::handleButton(hold, button, player2);
        g_diagInVanillaHandleButton = prevInVanilla;

        int p1After = holdBitOf(m_player1);
        int p2After = holdBitOf(m_player2);
        const bool p1Changed = p1After != p1Before;
        const bool p2Changed = p2After != p2Before;
        int effSlot = recordSlot;
        if (trackHoldTransition && p2Changed && !p1Changed) {
            effSlot = 1;
        } else if (trackHoldTransition && p1Changed && !p2Changed) {
            effSlot = 0;
        }
        const int effBefore = effSlot == 1 ? p2Before : p1Before;
        const bool effChanged = (effSlot == 1 ? p2Changed : p1Changed);

        if (!hold && engine->captureReleaseSuppressUntil >= eventTick) {
            if (effBefore == 1 || shadowHeld) {
                skkbot2::log::debug(
                    "capture [restore-window] genuine release PASSES: tick={} button={} p2={} "
                    "effSlot={} effBefore={} shadowHeld={}",
                    eventTick, button, player2, effSlot, effBefore, shadowHeld ? 1 : 0);
            } else {
                skkbot2::log::debug("capture drop [restore-window]: tick={} button={} p2={} down=false effSlot={} (post-restore release, not recorded)",
                    eventTick, button, player2, effSlot);
                return;
            }
        }

        if (trackHoldTransition && !hold && wasHeld && engine->isCheckpointHoldResumed(recordSlot, button)) {
            engine->setCheckpointHoldResumed(recordSlot, button, false);
        }

        bool realTransition;
        bool repeatedPress = false;
        if (!trackHoldTransition) {
            realTransition = true;
        } else if (hold) {
            realTransition = effChanged ? effBefore == 0 : !wasHeld;
            if (!realTransition && (wasHeld || shadowHeld)) {
                repeatedPress = true;
            }
        } else {
            realTransition = (effChanged ? effBefore == 1 : wasHeld) || shadowHeld;
        }
        if (trackHoldTransition) {
            engine->recordedHoldShadow[paramShadowIndex] = hold;
        }
        if (!realTransition && !repeatedPress) {
            skkbot2::log::debug("capture drop: tick={} button={} p2={} down={} wasHeld={} shadowHeld={} "
                                "effSlot={} effBefore={} p1={}→{} p2={}→{} (NOT recorded)",
                tick_util::current(this, engine), button, player2, hold, wasHeld ? 1 : 0, shadowHeld ? 1 : 0,
                effSlot, effBefore, p1Before, p1After, p2Before, p2After);
            return;
        }

        if (!engine->captureIgnored && !engine->simulatingPath && !m_player1->m_isDead) {
            int recordTick = tick_util::current(this, engine);
            float stepOffset = 0.0f;
            double cbsTimeOffset = -1.0;
            float basePhase = static_cast<float>(std::max(0, m_currentStep - engine->tickStartStep));

            if (usesStepBasedAccuracy(accuracyMode)) {
                stepOffset = basePhase;
            }
            if (exactCbsCommand || recordingCBS) {
                double wallPhase = engine->cbsPhaseFromInputWall();
                if (wallPhase >= 0.0) {
                    cbsTimeOffset = wallPhase;
                    skkbot2::log::debug("capture CBS wall-phase: tick={} button={} p2={} down={} phase={:.6f}",
                        recordTick, button, recordPlayer2, hold, wallPhase);
                }
                if (cbsTimeOffset < 0.0 && exactCbsCommand) {
                    double offset = exactCbsCommand->timestamp - engine->tickStartTimestamp;
                    if (std::isfinite(offset) && offset >= 0.0) {
                        cbsTimeOffset = offset;
                    }
                } else if (cbsTimeOffset < 0.0 && recordingCBS) {
                    double offset = m_timestamp - engine->tickStartTimestamp;
                    if (std::isfinite(offset) && offset >= 0.0) {
                        cbsTimeOffset = offset;
                    }
                }
            }

            if (engine->skMode && engine->activeSk) {
                if (!usesTimedAccuracy(engine->activeSk->accuracyMode)) {
                    stepOffset = 0.0f;
                    cbsTimeOffset = -1.0;
                }
            } else if (engine->activeMacro) {
                if (!usesTimedAccuracy(engine->activeMacro->accuracyMode)) {
                    stepOffset = 0.0f;
                }
            }

            if (repeatedPress) {
                if (engine->skMode && engine->activeSk) {
                    engine->recordSkAction(recordTick, button, recordPlayer2, false, stepOffset, cbsTimeOffset);
                } else if (engine->activeMacro) {
                    engine->activeMacro->recordAction(recordTick, button, recordPlayer2, false, stepOffset);
                }
                skkbot2::log::info(
                    "[SKK] capture: repeated press tick={} btn={} p2={} - synthesized "
                    "release edge to preserve rapid-tap/orb activation",
                    recordTick, button, recordPlayer2 ? 1 : 0);
            }

            if (engine->skMode && engine->activeSk) {
                engine->recordSkAction(recordTick, button, recordPlayer2, hold, stepOffset, cbsTimeOffset);
                skkbot2::log::debug("capture input: tick={} button={} p2={} pressed={} persistence={} shadow={} step={:.2f} cbs={:.6f} via=raw",
                    recordTick, button, recordPlayer2, hold,
                    engine->canUsePersistenceCapture() ? 1 : 0, shadowHeld ? 1 : 0,
                    stepOffset, cbsTimeOffset);
                if (!hold && engine->captureReleaseSuppressUntil > 0 &&
                    recordTick <= engine->captureReleaseSuppressUntil && skkbot2::step_trace::enabled()) {
                    skkbot2::log::info(
                        "[SKK-RESTORE-WINDOW] записан genuine release tick={} until={} button={} "
                        "rawP2={} storedP2={} effSlot={} effBefore={} shadow={}",
                        recordTick, engine->captureReleaseSuppressUntil, button, player2, recordPlayer2,
                        effSlot, effBefore, shadowHeld);
                }
            } else if (engine->activeMacro) {
                if (!usesTimedAccuracy(engine->activeMacro->accuracyMode)) {
                    stepOffset = 0.0f;
                }
                engine->activeMacro->recordAction(recordTick, button, recordPlayer2, hold, stepOffset);
            }

            engine->markActiveMacroDirty();
            engine->macroInputActive = true;
            engine->triggerAudio(recordPlayer2, button, hold);
        }
    }
};

class $modify(MacroEnginePlayerObject, PlayerObject) {
    void update(float stepDelta) {
        skkbot2::hot::Timed skkbot2Count(skkbot2::hot::MacroPlayerUpdate);
        auto* playLayer = PlayLayer::get();
        auto* engine = ReplayEngine::get();

        bool const stageProbe = playLayer && this == playLayer->m_player1
            && g_pinStage.tick >= 0 && g_pinStage.updN < 2;
        if (stageProbe) {
            g_pinStage.updInY[g_pinStage.updN] = getPositionY();
            g_pinStage.updInMPosY[g_pinStage.updN] = m_position.y;
        }
        auto stageProbeExit = [&]() {
            if (stageProbe) {
                g_pinStage.updOutY[g_pinStage.updN] = getPositionY();
                g_pinStage.updOutMPosY[g_pinStage.updN] = m_position.y;
                ++g_pinStage.updN;
            }
        };

        if (!playLayer || !engine || engine->simulatingPath || !engine->hasQueuedSubstepTick()) {
            if (!engine || !engine->substepMidStep) {
                resetQueuedSubstepVisualState();
            }
            PlayerObject::update(stepDelta);
            stageProbeExit();
            return;
        }

        if (engine->substepMidStep || this != playLayer->m_player1) {
            PlayerObject::update(stepDelta);
            stageProbeExit();
            return;
        }

        engine->simulateQueuedSubstepTick(
            playLayer,
            playLayer->m_player1,
            playLayer->m_player2,
            stepDelta,
            engine->queuedSubstepSegments
        );
        stageProbeExit();
    }

    void updateRotation(float t) {
        auto* playLayer = PlayLayer::get();
        auto* engine = ReplayEngine::get();

        if (playLayer && engine && !engine->substepMidStep && this == playLayer->m_player1 && g_substepP1Split) {
            PlayerObject::updateRotation(g_substepRotationDelta);
            g_substepP1Split = false;
            return;
        }

        if (playLayer && engine && !engine->substepMidStep && playLayer->m_player2 && this == playLayer->m_player2 && g_substepP2Split) {
            PlayerObject::updateRotation(g_substepRotationDelta);
            g_substepP2Split = false;
            return;
        }

        PlayerObject::updateRotation(t);
    }

    void reportButtonCall(const char* kind, int button) {
        if (!skkbot2::Logger::get().wouldLog(skkbot2::Logger::Debug)) {
            return;
        }
        auto* playLayer = PlayLayer::get();
        if (!playLayer) {
                return;
        }
        auto* engine = ReplayEngine::get();
        const bool isP1 = this == playLayer->m_player1;
        const bool isP2 = playLayer->m_player2 && this == playLayer->m_player2;
            int tick = 0;
        if (engine) {
            if (engine->stepClock) {
                tick = std::max(0, engine->stepPairCount + 1);
            } else {
                tick = std::max(0, static_cast<int>(playLayer->m_gameState.m_levelTime * engine->runtimeTickRate()) + 1);
            }
        }
        int engineMode = engine ? static_cast<int>(engine->engineMode) : -1;
        int holdP1 = -1;
        int holdP2 = -1;
        if (playLayer->m_player1) {
            const auto& hb = playLayer->m_player1->m_holdingButtons;
            auto it = hb.find(1);
            holdP1 = it == hb.end() ? 0 : (it->second ? 1 : 0);
        }
        if (playLayer->m_player2) {
            const auto& hb = playLayer->m_player2->m_holdingButtons;
            auto it = hb.find(1);
            holdP2 = it == hb.end() ? 0 : (it->second ? 1 : 0);
        }
        (void)kind; (void)tick; (void)button; (void)isP1; (void)isP2; (void)holdP1; (void)holdP2;
    }

    bool pushButton(PlayerButton button) {
        if (auto* playLayer = PlayLayer::get(); playLayer && playLayer->m_gameState.m_isDualMode) {
            reportButtonCall("push", static_cast<int>(button));
        }
        return PlayerObject::pushButton(button);
    }

    bool releaseButton(PlayerButton button) {
        if (auto* playLayer = PlayLayer::get(); playLayer && playLayer->m_gameState.m_isDualMode) {
            reportButtonCall("release", static_cast<int>(button));
        }
        return PlayerObject::releaseButton(button);
    }

};

namespace {
    safetyhook::InlineHook g_uiKeyDownHook{};
    safetyhook::InlineHook g_uiHandleActionHook{};
    safetyhook::InlineHook g_uiDispatchHook{};
    bool g_uiWallInstalled = false;

    void stampInputArrival() {
        if (auto* engine = ReplayEngine::get()) {
            engine->inputArrivalWallTime = ReplayEngine::wallClockSeconds();
            engine->hasInputArrivalWallTime = true;
        }
    }

    bool uiEscapeForwardTableOk(void* self) {
        uintptr_t base = geode::base::get();
        auto* p = reinterpret_cast<uint8_t*>(self);
        uintptr_t fwd = *reinterpret_cast<uintptr_t*>(p + 0xc8);
        bool ok = fwd >= base + 0x1000 && fwd < base + 0xc00000;
        if (ok) {
            uintptr_t target = *reinterpret_cast<uintptr_t*>(fwd + 0x10);
            ok = target >= base + 0x1000 && target < base + 0xc00000;
        }
        if (!ok) {
            static int fwdWarn = 0;
            if (fwdWarn < 5) {
                fwdWarn++;
                skkbot2::log::warn(
                    "[INPUT-WALL] keyDown SKIP Escape: кривая форвард-таблица "
                    "this={:#x} fwd={:#x}",
                    reinterpret_cast<uintptr_t>(self), fwd);
            }
        }
        return ok;
    }

    void uiKeyDownDetour(UILayer* self, cocos2d::enumKeyCodes key, double ts) {
        static int entryLogged = 0;
        if (entryLogged < 30) {
            entryLogged++;
            skkbot2::log::info(
                "[INPUT-WALL] keyDown enter #{}: key={} this={:#x}",
                entryLogged, static_cast<int>(key),
                reinterpret_cast<uintptr_t>(self));
        }
        stampInputArrival();
        skkbot2::notePlayerInput("key down", static_cast<int>(key));
        if (key == cocos2d::enumKeyCodes::KEY_Escape && !uiEscapeForwardTableOk(self)) {
            return;
        }
        if (key == cocos2d::enumKeyCodes::KEY_Escape && skkbot2::isEntryFrozen()) {
            skkbot2::log::info(
                "[INPUT-WALL] keyDown SKIP Escape: entry frozen, pausing suppressed");
            skkbot2::Logger::get().flush();
            return;
        }
        g_uiKeyDownHook.call<void>(self, key, ts);
    }

    bool uiHandleActionDetour(UILayer* self, int action, bool down, double ts) {
        static int actionLogged = 0;
        if (actionLogged < 30) {
            actionLogged++;
            skkbot2::log::info(
                "[INPUT-WALL] handleAction enter #{}: action={} down={} this={:#x}",
                actionLogged, action, down, reinterpret_cast<uintptr_t>(self));
        }
        stampInputArrival();
        skkbot2::notePlayerInput(down ? "action down" : "action up", action);
        if (action == 10009 && down && skkbot2::isEntryFrozen()) {
            skkbot2::log::info(
                "[INPUT-WALL] handleAction SKIP pause: entry frozen, pausing suppressed");
            skkbot2::Logger::get().flush();
            return false;
        }
        if (action >= 10001 && action <= 10030) {
            auto* p = reinterpret_cast<uint8_t*>(self);
            uintptr_t layerPtr = *reinterpret_cast<uintptr_t*>(
                p + skk::offsets::kFieldUiLayerGameLayerOffset);
            if (layerPtr == 0) {
                static int layerWarn = 0;
                if (layerWarn < 5) {
                    layerWarn++;
                    skkbot2::log::warn(
                        "[INPUT-WALL] handleAction SKIP: [this+0x{:X}]=0, "
                        "action={} this={:#x}",
                        skk::offsets::kFieldUiLayerGameLayerOffset,
                        action, reinterpret_cast<uintptr_t>(self));
                }
                return false;
            }
        }
        return g_uiHandleActionHook.call<bool>(self, action, down, ts);
    }

    void uiDispatchDetour(
        cocos2d::CCKeyboardDispatcher* self, cocos2d::enumKeyCodes key, bool down,
        std::vector<int> const& actions, double ts) {
        static int dispLogged = 0;
        if (dispLogged < 40) {
            dispLogged++;
            void* top = nullptr;
            uintptr_t topVtbl = 0;
            uintptr_t cocosBase = GetModuleHandleW(L"libcocos2d.dll")
                                     ? reinterpret_cast<uintptr_t>(GetModuleHandleW(
                                         L"libcocos2d.dll"))
                                     : 0;
            if (cocosBase) {
                auto* holder = *reinterpret_cast<uint8_t**>(
                    reinterpret_cast<uint8_t*>(self) + 0x38);
                if (holder) {
                    auto* vec = *reinterpret_cast<uint8_t**>(holder + 0x38);
                    if (vec) {
                        int32_t count = *reinterpret_cast<int32_t*>(vec);
                        if (count > 0) {
                            auto** arr = *reinterpret_cast<void***>(vec + 0x10);
                            top = arr[count - 1];
                            if (top) {
                                topVtbl = *reinterpret_cast<uintptr_t*>(top);
                            }
                        }
                    }
                }
            }
            std::string actStr;
            for (size_t i = 0; i < actions.size() && i < 8; ++i) {
                actStr += std::to_string(actions[i]);
                if (i + 1 < actions.size() && i < 7) {
                    actStr += ",";
                }
            }
            skkbot2::log::info(
                "[INPUT-WALL] dispatch #{}: key={} down={} actions=[{}] top={:#x} "
                "topVtbl={:#x} (cocos+{:#x})",
                dispLogged, static_cast<int>(key), down, actStr,
                reinterpret_cast<uintptr_t>(top), topVtbl,
                cocosBase ? topVtbl - cocosBase : 0);
        }
        g_uiDispatchHook.call<void>(self, key, down, actions, ts);
    }
}

namespace skk {
bool installUiInputWallHooks() {
    if (g_uiWallInstalled) {
        return true;
    }
    auto* base = reinterpret_cast<uint8_t*>(geode::base::get());
    const size_t size = base ? skk::offsets::moduleSizeOf(base) : 0;
    if (!base || size == 0) {
        skkbot2::log::warn("[INPUT-WALL] модуль GD нечитаем, хуки UILayer не установлены");
        return false;
    }
    auto keyDown = skk::offsets::resolve(skk::offsets::kUiLayerKeyDown, base, size);
    auto handleAction = skk::offsets::resolve(skk::offsets::kUiLayerHandleAction, base, size);
    if (!keyDown || !handleAction) {
        skkbot2::log::warn(
            "[INPUT-WALL] сайты UILayer не найдены (keyDown={} handleAction={}) - "
            "хуки не установлены, клавиатурный ввод без wall-clock стампа",
            keyDown.has_value(), handleAction.has_value());
        return false;
    }
    try {
        g_uiKeyDownHook = safetyhook::create_inline(
            *keyDown, reinterpret_cast<void*>(&uiKeyDownDetour));
        g_uiHandleActionHook = safetyhook::create_inline(
            *handleAction, reinterpret_cast<void*>(&uiHandleActionDetour));
    } catch (...) {
        skkbot2::log::warn("[INPUT-WALL] create_inline бросил - хуки UILayer не установлены");
        g_uiKeyDownHook = safetyhook::InlineHook{};
        g_uiHandleActionHook = safetyhook::InlineHook{};
        return false;
    }
    g_uiWallInstalled = true;
    skkbot2::log::info(
        "[INPUT-WALL] raw-хуки UILayer установлены: keyDown@0x{:X} handleAction@0x{:X} "
        "patchBytes={:02X} {:02X} {:02X}",
        *keyDown, *handleAction,
        *reinterpret_cast<uint8_t*>(*keyDown),
        *reinterpret_cast<uint8_t*>(*keyDown + 1),
        *reinterpret_cast<uint8_t*>(*keyDown + 2));
    auto* cocosBase = reinterpret_cast<uint8_t*>(geode::base::getCocos());
    const size_t cocosSize = cocosBase ? skk::offsets::moduleSizeOf(cocosBase) : 0;
    if (cocosBase && cocosSize) {
        if (auto dispatch = skk::offsets::resolve(
                skk::offsets::kCocosDispatchToTopDelegate, cocosBase, cocosSize)) {
            try {
                g_uiDispatchHook = safetyhook::create_inline(
                    *dispatch, reinterpret_cast<void*>(&uiDispatchDetour));
                skkbot2::log::info(
                    "[INPUT-WALL] dispatch-хук установлен @0x{:X}", *dispatch);
            } catch (...) {
                skkbot2::log::warn(
                    "[INPUT-WALL] dispatch-хук не установился (не критично)");
            }
        } else {
            skkbot2::log::warn("[INPUT-WALL] сайт dispatch_to_top_delegate не найден");
        }
    } else {
        skkbot2::log::warn("[INPUT-WALL] модуль cocos нечитаем, dispatch-хук не ставился");
    }
    return true;
}
}

class $modify(MacroUiInputWall, UILayer) {

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) {
        if (auto* engine = ReplayEngine::get()) {
            engine->inputArrivalWallTime = ReplayEngine::wallClockSeconds();
            engine->hasInputArrivalWallTime = true;
        }
        skkbot2::notePlayerInput("touch down", 0);
        return UILayer::ccTouchBegan(touch, event);
    }

    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) {
        if (auto* engine = ReplayEngine::get()) {
            engine->inputArrivalWallTime = ReplayEngine::wallClockSeconds();
            engine->hasInputArrivalWallTime = true;
        }
        skkbot2::notePlayerInput("touch up", 0);
        UILayer::ccTouchEnded(touch, event);
    }
};
