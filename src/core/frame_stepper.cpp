#include "frame_stepper.hpp"
#include "hotpath.hpp"
#include "skkBot.hpp"
#include "hacks/autoclicker.hpp"
#include "hacks/physicsbypass.hpp"
#include "logger/logger.hpp"
#include "render/renderer.hpp"
#include "skc/skc_bot.hpp"

#include <Geode/Bindings.hpp>
#include <Geode/binding/CheckpointObject.hpp>
#include <Geode/binding/EnhancedGameObject.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GameToolbox.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <algorithm>
#include <cmath>

namespace {
    static void clearNativeQueuedButtons(PlayLayer* playLayer) {
        if (playLayer) {
            playLayer->m_queuedButtons.clear();
        }
    }

    static void releasePlayerButtons(PlayLayer* playLayer) {
        if (!playLayer) {
            return;
        }
        if (playLayer->m_player1) {
            playLayer->m_player1->releaseAllButtons();
        }
        if (playLayer->m_player2) {
            playLayer->m_player2->releaseAllButtons();
        }
    }

    static bool playerWantsHold(PlayerObject* player) {
        if (!player) return false;
        return player->m_holdingButtons[1];
    }

    static bool playerCanReceiveLiveInput(PlayerObject* player) {
        if (!player) return false;
        if (player->m_isDead) return false;
        return true;
    }

    static void applyJumpHoldDelta(PlayerObject* player, bool desired) {
        if (!playerCanReceiveLiveInput(player)) {
            return;
        }

        bool currentlyHeld = playerWantsHold(player);
        if (desired == currentlyHeld) {
            return;
        }

        if (desired) {
            player->pushButton(PlayerButton::Jump);
        } else {
            player->releaseButton(PlayerButton::Jump);
        }
    }

    static bool canStepNow() {
        auto* pl = PlayLayer::get();
        if (!pl) return false;
        if (pl->m_isPaused) return false;
        if (!pl->m_started) return false;
        if (pl->m_hasCompletedLevel || pl->m_levelEndAnimationStarted) return false;
        return true;
    }

    static std::vector<StepperUsedObjectState> collectUsedObjects(PlayLayer* play) {
        std::vector<StepperUsedObjectState> out;
        if (!play || !play->m_objects || !play->m_player1) return out;
        const float px = play->m_player1->getPositionX();
        const float minX = px - 2500.0f;
        const float maxX = px + 2500.0f;
        const int count = static_cast<int>(play->m_objects->count());
        for (int i = 0; i < count; ++i) {
            auto* obj = static_cast<GameObject*>(play->m_objects->objectAtIndex(i));
            if (!obj) continue;
            const float ox = obj->getPositionX();
            if (ox < minX || ox > maxX) continue;
            switch (obj->m_objectType) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard:
            case GameObjectType::Slope:
            case GameObjectType::Decoration:
                continue;
            default:
                break;
            }
            if (auto* enhanced = typeinfo_cast<EnhancedGameObject*>(obj)) {
                out.push_back({ enhanced, enhanced->m_activatedByPlayer1, enhanced->m_activatedByPlayer2 });
            }
        }
        return out;
    }
}


FrameStepper::FrameStepper() {
    auto* mod = Mod::get();
    if (mod) {
        m_stepCount = std::clamp(mod->getSavedValue<int>("stepper_step_count", 1), 1, 100);
        m_autoPauseOnDeath = mod->getSavedValue<bool>("stepper_auto_pause_death", false);
        m_holdEnabled = mod->getSavedValue<bool>("stepper_hold", true);
        m_holdDelay = mod->getSavedValue<float>("stepper_hold_delay", 0.25f);
        m_holdSpeed = mod->getSavedValue<int>("stepper_hold_speed", 1);
        if ((m_holdDelay >= 0.149f && m_holdDelay <= 0.151f) ||
            (m_holdDelay >= 0.249f && m_holdDelay <= 0.251f)) {
            m_holdDelay = 0.25f;
            mod->setSavedValue<float>("stepper_hold_delay", m_holdDelay);
        }
        if (m_holdSpeed == 3) {
            m_holdSpeed = 1;
            mod->setSavedValue<int>("stepper_hold_speed", m_holdSpeed);
        }
    }
}

FrameStepper::~FrameStepper() {
    clearHistory();
}

void FrameStepper::dropSnapshot(StepperSnapshot& snap) {
    if (snap.checkpoint) {
        snap.checkpoint->release();
        snap.checkpoint = nullptr;
    }
}

void FrameStepper::clearHistory() {
    for (auto& s : m_history) {
        dropSnapshot(s);
    }
    m_history.clear();
}

void FrameStepper::captureCurrentFrameState(PlayLayer* pl) {
    if (!pl || !pl->m_started || pl->m_playerDied || pl->m_isPaused) return;

    auto* cp = pl->createCheckpoint();
    if (!cp) return;
    cp->retain();

    StepperSnapshot snap;
    snap.checkpoint = cp;
    snap.levelTime = pl->m_gameState.m_levelTime;

    if (pl->m_player1) {
        for (int i = 0; i < 4; ++i) snap.p1_holdingButtons[i] = pl->m_player1->m_holdingButtons[i];
        snap.p1_yVelocity = pl->m_player1->m_yVelocity;
        snap.p1_pos = pl->m_player1->getPosition();
        snap.p1_rot = pl->m_player1->getRotation();
    }
    if (pl->m_player2) {
        for (int i = 0; i < 4; ++i) snap.p2_holdingButtons[i] = pl->m_player2->m_holdingButtons[i];
        snap.p2_yVelocity = pl->m_player2->m_yVelocity;
        snap.p2_pos = pl->m_player2->getPosition();
        snap.p2_rot = pl->m_player2->getRotation();
    }

    snap.fastSrandSeed = GameToolbox::getfast_srand();
    snap.randomSeed = pl->m_randomSeed;
    snap.replayRandSeed = pl->m_replayRandSeed;

    if (pl->m_effectManager) {
        snap.persistentItems = pl->m_effectManager->m_persistentItemCountMap;
    }

    snap.usedObjects = collectUsedObjects(pl);

    if (auto* objLayer = pl->m_objectLayer) {
        snap.objectLayerPos = objLayer->getPosition();
        snap.objectLayerScaleX = objLayer->getScaleX();
        snap.objectLayerScaleY = objLayer->getScaleY();
        snap.objectLayerRot = objLayer->getRotation();
    }
    snap.cameraPos = pl->m_gameState.m_cameraPosition;

    m_history.push_back(std::move(snap));
    while (m_history.size() > kMaxHistory) {
        dropSnapshot(m_history.front());
        m_history.pop_front();
    }
}

bool FrameStepper::restorePreviousFrameState(PlayLayer* pl, int stepsBack) {
    if (!pl || m_history.empty() || stepsBack <= 0) return false;

    int available = static_cast<int>(m_history.size());
    int popCount = std::min(stepsBack, available);

    for (int i = 0; i < popCount - 1; ++i) {
        dropSnapshot(m_history.back());
        m_history.pop_back();
    }
    if (m_history.empty()) return false;

    auto snap = std::move(m_history.back());
    m_history.pop_back();

    if (!snap.checkpoint) return false;

    m_isStepBackActive = true;
    if (pl->m_checkpointArray) {
        pl->m_checkpointArray->addObject(snap.checkpoint);
    }

    pl->resetLevel();

    if (pl->m_checkpointArray) {
        pl->m_checkpointArray->removeObject(snap.checkpoint, false);
    }
    m_isStepBackActive = false;

    if (pl->m_player1) {
        for (int i = 0; i < 4; ++i) pl->m_player1->m_holdingButtons[i] = snap.p1_holdingButtons[i];
        pl->m_player1->m_yVelocity = snap.p1_yVelocity;
        pl->m_player1->setPosition(snap.p1_pos);
        pl->m_player1->m_position = snap.p1_pos;
        pl->m_player1->setRotation(snap.p1_rot);
        pl->m_player1->m_isDead = false;
        pl->m_player1->setOpacity(255);
        if (pl->m_player1->m_waveTrail) pl->m_player1->m_waveTrail->reset();
    }
    if (pl->m_player2) {
        for (int i = 0; i < 4; ++i) pl->m_player2->m_holdingButtons[i] = snap.p2_holdingButtons[i];
        pl->m_player2->m_yVelocity = snap.p2_yVelocity;
        pl->m_player2->setPosition(snap.p2_pos);
        pl->m_player2->m_position = snap.p2_pos;
        pl->m_player2->setRotation(snap.p2_rot);
        pl->m_player2->m_isDead = false;
        pl->m_player2->setOpacity(255);
        if (pl->m_player2->m_waveTrail) pl->m_player2->m_waveTrail->reset();
    }
    pl->m_playerDied = false;

    GameToolbox::fast_srand(snap.fastSrandSeed);
    pl->m_randomSeed = snap.randomSeed;
    pl->m_replayRandSeed = snap.replayRandSeed;

    if (pl->m_effectManager) {
        pl->m_effectManager->m_persistentItemCountMap = snap.persistentItems;
    }

    for (const auto& u : snap.usedObjects) {
        if (u.object) {
            u.object->m_activatedByPlayer1 = u.activatedByPlayer1;
            u.object->m_activatedByPlayer2 = u.activatedByPlayer2;
        }
    }

    pl->m_gameState.m_levelTime = snap.levelTime;
    pl->m_resumeTimer = 0.0f;
    pl->m_queuedButtons.clear();

    if (auto* objLayer = pl->m_objectLayer) {
        objLayer->setPosition(snap.objectLayerPos);
        objLayer->setScaleX(snap.objectLayerScaleX);
        objLayer->setScaleY(snap.objectLayerScaleY);
        objLayer->setRotation(snap.objectLayerRot);
    }

    dropCarry();
    if (auto* engine = ReplayEngine::get()) {
        engine->lastDriveWall = skkbot2::hot::now();
    }

    pl->updateCamera(0.0f);
    pl->updateVisibility(0.0f);

    dropSnapshot(snap);
    return true;
}

bool FrameStepper::isEnabled() const {
    return ReplayEngine::get()->tickStepping;
}

void FrameStepper::setEnabled(bool enabled) {
    if (enabled) {
        if (auto* engine = ReplayEngine::get()) {
            if (engine->engineMode == MODE_EXECUTE ||
                engine->pendingAction == ReplayEngine::PendingAction::Play) {
                skkbot2::log::info("Frame Stepper: refused - playback is active");
                return;
            }
        }
        auto& bot = skk::skc::Bot::get();
        if (bot.getState() == skk::skc::State::Playback || bot.isPlaybackArmed() ||
            bot.getPendingAction() == skk::skc::PendingAction::Play) {
            skkbot2::log::info("Frame Stepper: refused - SKC playback is active");
            return;
        }
    }
    ReplayEngine::get()->setFrameStepEnabled(enabled, PlayLayer::get());
    if (!enabled) {
        m_nextFrame = false;
        m_pendingClick = 0;
        m_nextBackFrame = false;
        m_pendingBackClick = 0;
        clearHistory();
    } else {
        if (auto* pl = PlayLayer::get()) {
            if (m_history.empty()) {
                captureCurrentFrameState(pl);
            }
        }
    }
}

void FrameStepper::toggle() {
    setEnabled(!isEnabled());
}

void FrameStepper::setStepCount(int count) {
    m_stepCount = std::clamp(count, 1, 100);
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<int>("stepper_step_count", m_stepCount);
    }
}

void FrameStepper::setHoldToStepEnabled(bool enabled) {
    m_holdEnabled = enabled;
    if (!enabled) {
        m_holdActive = false;
        m_keyHeld = false;
        m_holdTimer = 0.0f;
        m_holdTickCounter = 0;
    }
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<bool>("stepper_hold", enabled);
    }
}

void FrameStepper::setHoldDelay(float delay) {
    m_holdDelay = std::max(0.01f, delay);
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<float>("stepper_hold_delay", m_holdDelay);
    }
}

void FrameStepper::setHoldSpeed(int speed) {
    m_holdSpeed = std::clamp(speed, 1, 30);
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<int>("stepper_hold_speed", m_holdSpeed);
    }
}

void FrameStepper::setAutoPauseOnDeathEnabled(bool enabled) {
    m_autoPauseOnDeath = enabled;
    if (!enabled) {
        m_autoPaused = false;
    }
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<bool>("stepper_auto_pause_death", enabled);
    }
}

void FrameStepper::updateAutoPause() {
    if (!m_autoPauseOnDeath) {
        return;
    }

    auto* pl = PlayLayer::get();
    if (!pl) {
        m_autoPaused = false;
        return;
    }

    const bool dead = pl->m_playerDied || (pl->m_player1 && pl->m_player1->m_isDead);

    if (dead) {
        if (isEnabled() && canStepNow() && !m_autoPaused) {
            m_autoPaused = true;
            setEnabled(false);
        }
        return;
    }

    if (m_autoPaused) {
        if (pl->m_started && !pl->m_isPaused && !pl->m_hasCompletedLevel
            && !pl->m_levelEndAnimationStarted) {
            m_autoPaused = false;
            setEnabled(true);
        }
    }
}

void FrameStepper::stepForward(int frames, bool fromMenuButton) {
    if (!canStepNow()) {
        return;
    }

    if (!isEnabled()) {
        setEnabled(true);
    }

    if (fromMenuButton && m_holdEnabled) {
        m_nextFrame = false;
        m_pendingClick = 0;
        m_holdTimer = 0.0f;
        m_holdTickCounter = 0;
        return;
    }

    int count = frames > 0 ? frames : m_stepCount;
    count = std::clamp(count, 1, 100);

    if (!fromMenuButton) {
        m_keyTapPending = count;
        return;
    }

    m_nextFrame = true;
    m_pendingClick = count - 1;
}

void FrameStepper::stepBackward(int frames, bool fromMenuButton) {
    if (!canStepNow()) {
        return;
    }

    if (!isEnabled()) {
        setEnabled(true);
    }

    if (fromMenuButton && m_holdEnabled) {
        m_nextBackFrame = false;
        m_pendingBackClick = 0;
        m_holdTimer = 0.0f;
        m_holdTickCounter = 0;
        return;
    }

    int count = frames > 0 ? frames : m_stepCount;
    count = std::clamp(count, 1, 100);

    if (!fromMenuButton) {
        m_keyBackTapPending = count;
        return;
    }

    m_nextBackFrame = true;
    m_pendingBackClick = count - 1;
}

bool FrameStepper::updateScheduler(cocos2d::CCScheduler* scheduler, float dt) {
    auto* pl = PlayLayer::get();
    if (!pl || pl->m_isPaused || !pl->m_started || pl->m_levelEndAnimationStarted
        || pl->m_resumeTimer > 0.0f) {
        return false;
    }

    if (m_history.empty() && !pl->m_playerDied) {
        captureCurrentFrameState(pl);
    }

    const bool mouseDown = m_holdProbe ? m_holdProbe() : false;
    const bool menuHold = m_holdEnabled && m_holdActive && (mouseDown || !m_holdProbe);
    const bool engaged = m_keyHeld || menuHold;

    if (engaged) {
        m_holdTimer += dt;
        if (m_holdTimer >= m_holdDelay) {
            if (m_pendingClick > 0) m_pendingClick = 0;
            if (m_pendingBackClick > 0) m_pendingBackClick = 0;
        }
    } else {
        m_holdTimer = 0.0f;
        m_holdTickCounter = 0;
    }

    auto* engine = ReplayEngine::get();
    float stepDt = dt;
    if (engine) {
        float warped = static_cast<float>(engine->fixedPhysicsDelta());
        if (auto* pl2 = PlayLayer::get()) {
            const double warp =
                std::clamp(static_cast<double>(pl2->m_gameState.m_timeWarp), 0.1, 2.0);
            const float scaled = static_cast<float>(engine->fixedPhysicsDelta(warp));
            if (scaled > 0.0f && std::isfinite(scaled)) {
                warped = scaled;
            }
        }
        stepDt = warped;
    }

    if (m_keyTapPending > 0) {
        if (engaged) {
            if (m_holdTimer >= m_holdDelay) {
                m_keyTapPending = 0;
            }
            return true;
        }
        const int count = m_keyTapPending;
        m_keyTapPending = 0;
        m_nextFrame = true;
        m_pendingClick = count - 1;
    }

    if (m_keyBackTapPending > 0) {
        if (engaged) {
            if (m_holdTimer >= m_holdDelay) {
                m_keyBackTapPending = 0;
            }
            return true;
        }
        const int count = m_keyBackTapPending;
        m_keyBackTapPending = 0;
        m_nextBackFrame = true;
        m_pendingBackClick = count - 1;
    }

    if (m_nextBackFrame) {
        m_nextBackFrame = false;
        restorePreviousFrameState(pl, 1);
        return true;
    }

    if (m_pendingBackClick > 0) {
        m_pendingBackClick--;
        restorePreviousFrameState(pl, 1);
        return true;
    }

    if (m_nextFrame) {
        m_nextFrame = false;
        captureCurrentFrameState(pl);
        pl->m_resumeTimer = 0.0f;
        scheduler->cocos2d::CCScheduler::update(stepDt);
        return true;
    }

    if (m_pendingClick > 0) {
        m_pendingClick--;
        captureCurrentFrameState(pl);
        pl->m_resumeTimer = 0.0f;
        scheduler->cocos2d::CCScheduler::update(stepDt);
        return true;
    }

    if (engaged && m_holdTimer >= m_holdDelay) {
        m_holdTimer = m_holdDelay;
        if (++m_holdTickCounter >= m_holdSpeed) {
            m_holdTickCounter = 0;
            const bool fwd = m_keyHeld ? m_keyForward : m_holdForward;
            if (fwd) {
                m_nextFrame = true;
            } else {
                m_nextBackFrame = true;
            }
        }
    }

    return true;
}

void FrameStepper::onResetLevel() {
    if (!m_isStepBackActive) {
        m_pendingClick = 0;
        m_nextFrame = false;
        m_pendingBackClick = 0;
        m_nextBackFrame = false;
        clearHistory();
    }
}

void FrameStepper::onPlayLayerDestroy() {
    m_pendingClick = 0;
    m_keyTapPending = 0;
    m_nextFrame = false;
    m_pendingBackClick = 0;
    m_keyBackTapPending = 0;
    m_nextBackFrame = false;
    m_holdActive = false;
    m_keyHeld = false;
    m_holdTimer = 0.0f;
    m_holdTickCounter = 0;
    clearHistory();
    if (auto* engine = ReplayEngine::get()) {
        engine->syncFrameStepAudio(FMODAudioEngine::sharedEngine());
    }
}

void FrameStepper::setHoldState(bool active, bool forward) {
    if (m_holdActive != active || m_holdForward != forward) {
        m_holdActive = active;
        m_holdForward = forward;
        if (!active && !m_keyHeld) {
            m_holdTimer = 0.0f;
            m_holdTickCounter = 0;
        }
    }
}

void FrameStepper::setKeyHoldState(bool held, bool forward) {
    m_keyHeld = held;
    m_keyForward = forward;
    if (!held && !m_holdActive) {
        m_holdTimer = 0.0f;
        m_holdTickCounter = 0;
    }
}

void FrameStepper::setHoldProbe(std::function<bool()> probe) {
    m_holdProbe = std::move(probe);
}


void ReplayEngine::clearFrameStepState() {
    singleTickStep = false;
    frameStepMusicSeekPending = false;
}

int ReplayEngine::computeFrameStepMusicTimeMS(PlayLayer* playLayer) const {
    if (!playLayer || !playLayer->m_levelSettings) {
        return 0;
    }

    double seconds = static_cast<double>(playLayer->m_gameState.m_levelTime)
        + static_cast<double>(playLayer->m_levelSettings->m_songOffset);
    int musicTime = static_cast<int>(std::llround(seconds * 1000.0));

    if (auto* audio = FMODAudioEngine::sharedEngine()) {
        musicTime += audio->m_musicOffset;
    }

    return std::max(0, musicTime);
}

void ReplayEngine::requestFrameStepMusicSync(PlayLayer* playLayer) {
    frameStepPendingMusicTimeMs = computeFrameStepMusicTimeMS(playLayer);
    frameStepMusicSeekPending = true;
}

void ReplayEngine::syncFrameStepAudio(FMODAudioEngine* audio) {
    if (!audio) audio = FMODAudioEngine::sharedEngine();
    if (!audio) return;

    auto* pl = PlayLayer::get();
    bool shouldPause = audio
        && pl
        && pl->m_started
        && !pl->m_isPaused
        && tickStepping
        && !skkbot2::render::Renderer::get().isRecording();

    if (shouldPause) {
        if (!frameStepAudioActive) {
            audio->pauseAllMusic(true);
            frameStepAudioActive = true;
        }
    } else {
        if (frameStepAudioActive) {
            audio->resumeAllMusic();
            frameStepAudioActive = false;
        }
    }
}

void ReplayEngine::setFrameStepEnabled(bool enabled, PlayLayer* playLayer) {
    tickStepping = enabled;
    singleTickStep = false;
    frameStepMusicSeekPending = false;

    if (!enabled) {
        clearFrameStepState();
        if (playLayer) {
            clearNativeQueuedButtons(playLayer);
            clearQueuedSubstepState();
            clearQueuedMacroCommands();
            queuedCaptureCommands.clear();
            cbsCaptureProcessingQueue = false;
        }
        resetTimingTracking();
        if (playLayer && engineMode == MODE_DISABLED) {
            resetDeferredInputState();
            releasePlayerButtons(playLayer);
        }
    }

    syncFrameStepAudio(FMODAudioEngine::sharedEngine());
}

void ReplayEngine::bridgeUserHoldsToPlayer(PlayLayer* playLayer) {
    if (!playLayer) return;
    if (engineMode == MODE_EXECUTE) return;
    auto* ac = Autoclicker::get();
    if (!ac || ac->isAutoclickerInput) return;

    applyJumpHoldDelta(playLayer->m_player1, ac->userHoldingP1);

    bool dualOrTwoPlayer = playLayer->m_levelSettings && (
        playLayer->m_levelSettings->m_twoPlayerMode ||
        playLayer->m_gameState.m_isDualMode
    );
    if (dualOrTwoPlayer) {
        applyJumpHoldDelta(playLayer->m_player2, ac->userHoldingP2);
    }
}
