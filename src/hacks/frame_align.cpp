#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <atomic>
#include <cmath>

#include "../logger/logger.hpp"
#include "../skkBot.hpp"
#include "../skc/skc_frame.hpp"
#include "../trajectory/trajectory.hpp"

using namespace geode::prelude;

namespace skkbot2::framealign {

static std::atomic<bool> g_logsEnabled{false};
static std::atomic<bool> g_patchCubeSnap{false};
static std::atomic<bool> g_initialized{false};

struct PendingPortalPhase {
    bool valid = false;
    float speed = 0.0f;
    double edgeX = 0.0;
    int attempt = -1;
};
static PendingPortalPhase g_pendingPortal[2] = {};

static float speedPortalValue(int objectId) {
    switch (objectId) {
        case 200: return 0.7f;
        case 201: return 0.9f;
        case 202: return 1.1f;
        case 203: return 1.3f;
        case 1334: return 1.6f;
        default: return 0.0f;
    }
}

void refreshFromSettings() {
    auto* mod = Mod::get();
    if (mod && !mod->getSavedValue<bool>("gui_frame_align_patch_reset_v1", false)) {
        mod->setSavedValue("gui_frame_align_patch", false);
        mod->setSavedValue("gui_frame_align_patch_reset_v1", true);
        skkbot2::Logger::get().info("[FRAME-ALIGN] one-time migration: Frame Align Patch forced OFF");
    }
    g_logsEnabled.store(mod && mod->getSavedValue<bool>("gui_frame_align_logs", false), std::memory_order_relaxed);
    g_patchCubeSnap.store(mod && mod->getSavedValue<bool>("gui_frame_align_patch", false), std::memory_order_relaxed);
    g_initialized.store(true, std::memory_order_relaxed);
}

static inline void ensureInit() {
    if (!g_initialized.load(std::memory_order_relaxed)) refreshFromSettings();
}

bool logsEnabled() {
    ensureInit();
    return g_logsEnabled.load(std::memory_order_relaxed);
}

bool patchCubeSnapEnabled() {
    ensureInit();
    return g_patchCubeSnap.load(std::memory_order_relaxed);
}

void setLogsEnabled(bool v) {
    g_logsEnabled.store(v, std::memory_order_relaxed);
    g_initialized.store(true, std::memory_order_relaxed);
}

void setPatchCubeSnapEnabled(bool v) {
    g_patchCubeSnap.store(v, std::memory_order_relaxed);
    g_initialized.store(true, std::memory_order_relaxed);
}

static const char* speedName(float s) {
    if (s == 0.7f) return "slow(0.7)";
    if (s == 0.9f) return "normal(0.9)";
    if (s == 1.0f) return "1.0";
    if (s == 1.1f) return "fast(1.1)";
    if (s == 1.3f) return "faster(1.3)";
    if (s == 1.6f) return "fastest(1.6)";
    return "custom";
}

static void logContext(char const* tag) {
    auto* eng = ReplayEngine::get();
    auto* pl = PlayLayer::get();
    unsigned skcFrame = skk::skc::FrameClock::get().getFrame();
    Logger::get().info(
        "[FRAME-ALIGN] {} level={} skcFrame={} tick={} mode={} skMode={} play={} rec={} startPos={} attempt={}",
        tag,
        pl && pl->m_level ? pl->m_level->m_levelName.c_str() : "<no-level>",
        skcFrame,
        eng->tickOffset,
        static_cast<int>(eng->engineMode),
        eng->skMode ? 1 : 0,
        (eng->engineMode == MODE_EXECUTE) ? 1 : 0,
        (eng->engineMode == MODE_CAPTURE) ? 1 : 0,
        (pl && pl->m_startPosObject) ? 1 : 0,
        pl ? pl->m_attempts : -1);
}

void logEvent(char const* tag, char const* detail) {
    if (!logsEnabled()) return;
    logContext(tag);
    Logger::get().info("[FRAME-ALIGN] {} {}", tag, detail);
}

}

class $modify(SkkFrameAlignBaseGameLayer, GJBaseGameLayer) {
    void playerTouchedTrigger(PlayerObject* player, EffectGameObject* object) {
        if (player && object &&
            skkbot2::framealign::patchCubeSnapEnabled() &&
            !skk::trajectory::isSimulating()) {
            const float speed = skkbot2::framealign::speedPortalValue(object->m_objectID);
            if (speed > 0.0f && !player->m_isPlatformer && !player->m_isSideways && !player->m_isGoingLeft) {
                const int slot = player->m_isSecondPlayer ? 1 : 0;
                const float halfW = player->getObjectRect().size.width * 0.5f;
                const double edgeX = static_cast<double>(object->getObjectRect().getMinX()) - static_cast<double>(halfW);
                auto* pl = PlayLayer::get();
                skkbot2::framealign::g_pendingPortal[slot] = {
                    true, speed, edgeX, pl ? pl->m_attempts : -1
                };
            }
        }
        GJBaseGameLayer::playerTouchedTrigger(player, object);
    }
};

class $modify(SkkFrameAlignPlayerObject, PlayerObject) {
    void updateTimeMod(float speed, bool noEffects) {
        const bool doLog = skkbot2::framealign::logsEnabled();
        const float before = this->m_playerSpeed;
        const float beforeYStart = this->m_yStart;
        const float beforeGravity = this->m_gravity;
        const float beforeMul = this->m_speedMultiplier;
        const double beforeSnap = this->m_snapDistance;
        const auto beforePosX = this->getPositionX();
        const auto beforePosY = this->getPositionY();
        const auto* objSnapped = this->m_objectSnappedTo;
        const int snappedId = objSnapped ? objSnapped->m_uniqueID : 0;

        if (doLog) {
            auto* eng = ReplayEngine::get();
            unsigned skcFrame = skk::skc::FrameClock::get().getFrame();
            skkbot2::Logger::get().info(
                "[FRAME-ALIGN] updateTimeMod BEFORE p={} speed {:.4f}({})->{:.4f}({}) noEffects={} "
                "x={:.6f} y={:.6f} yStart={:.6f} gravity={:.6f} speedMul={:.6f} snapDist={:.6f} snappedTo={} "
                "tickOff={} skcFrame={} mode={} play={} rec={}",
                this->m_isSecondPlayer ? "P2" : "P1",
                before, skkbot2::framealign::speedName(before),
                speed, skkbot2::framealign::speedName(speed),
                noEffects,
                beforePosX, beforePosY, beforeYStart, beforeGravity, beforeMul, beforeSnap, snappedId,
                eng->tickOffset, skcFrame, static_cast<int>(eng->engineMode),
                (eng->engineMode == MODE_EXECUTE) ? 1 : 0, (eng->engineMode == MODE_CAPTURE) ? 1 : 0);
        }

        PlayerObject::updateTimeMod(speed, noEffects);

        if (skkbot2::framealign::patchCubeSnapEnabled() && !skk::trajectory::isSimulating()) {
            const int slot = this->m_isSecondPlayer ? 1 : 0;
            auto& pending = skkbot2::framealign::g_pendingPortal[slot];
            auto* pl = PlayLayer::get();
            const int curAttempt = pl ? pl->m_attempts : -1;
            if (pending.valid && pending.attempt == curAttempt && pending.speed == speed) {
                if (!this->m_isPlatformer && !this->m_isSideways && !this->m_isGoingLeft &&
                    before != speed && before > 0.0f && speed > 0.0f) {
                    const double pxAfter = static_cast<double>(this->getPositionX());
                    const double overshoot = pxAfter - pending.edgeX;
                    const double oldRate = static_cast<double>(before) * static_cast<double>(beforeMul);
                    const double newRate = static_cast<double>(speed) * static_cast<double>(this->m_speedMultiplier);
                    const double maxOvershoot = oldRate * (1.0 / 60.0);
                    if (oldRate > 0.0 && newRate > 0.0 && overshoot > 0.0 && overshoot <= maxOvershoot) {
                        const double newX = pending.edgeX + overshoot * (newRate / oldRate);
                        this->setPositionX(static_cast<float>(newX));
                        this->m_position.x = static_cast<float>(newX);
                        if (doLog) {
                            skkbot2::Logger::get().info(
                                "[FRAME-ALIGN][PORTAL-PHASE] p={} speed {:.4f}->{:.4f} edgeX={:.6f} "
                                "x {:.6f}->{:.6f} (dx={:.6f})",
                                this->m_isSecondPlayer ? "P2" : "P1",
                                before, speed, pending.edgeX, pxAfter, newX, newX - pxAfter);
                        }
                    }
                }
                pending.valid = false;
            }
        }

        if (doLog) {
            auto* eng = ReplayEngine::get();
            unsigned skcFrame = skk::skc::FrameClock::get().getFrame();
            skkbot2::Logger::get().info(
                "[FRAME-ALIGN] updateTimeMod AFTER  p={} speed {:.4f}({}) yStart={:.6f} gravity={:.6f} "
                "speedMul={:.6f} x={:.6f} y={:.6f} snapDist={:.6f} tickOff={} skcFrame={}",
                this->m_isSecondPlayer ? "P2" : "P1",
                this->m_playerSpeed, skkbot2::framealign::speedName(this->m_playerSpeed),
                this->m_yStart, this->m_gravity, this->m_speedMultiplier,
                this->getPositionX(), this->getPositionY(), this->m_snapDistance,
                eng->tickOffset, skcFrame);
        }
    }

    void checkSnapJumpToObject(GameObject* object) {
        const bool doLog = skkbot2::framealign::logsEnabled();
        const bool patch = skkbot2::framealign::patchCubeSnapEnabled();
        if (!doLog && !patch) {
            PlayerObject::checkSnapJumpToObject(object);
            return;
        }

        auto* eng = ReplayEngine::get();
        const unsigned skcFrame = skk::skc::FrameClock::get().getFrame();
        const auto pxBefore = this->getPositionX();
        const auto pyBefore = this->getPositionY();
        const double snapBefore = this->m_snapDistance;
        const int prevId = this->m_objectSnappedTo ? this->m_objectSnappedTo->m_uniqueID : 0;
        const int curId = object ? object->m_uniqueID : 0;
        const float objX = object ? object->getPositionX() : 0.f;
        const float objY = object ? object->getPositionY() : 0.f;
        const float objRealX = object ? object->getRealPosition().x : 0.f;
        const float objRealY = object ? object->getRealPosition().y : 0.f;
        const float prevObjX = this->m_objectSnappedTo ? this->m_objectSnappedTo->getPositionX() : 0.f;
        const float prevObjY = this->m_objectSnappedTo ? this->m_objectSnappedTo->getPositionY() : 0.f;

        if (patch) {
            if (doLog) {
                skkbot2::Logger::get().warn(
                    "[FRAME-ALIGN][PATCH] checkSnapJumpToObject SKIPPED p={} tickOff={} skcFrame={} mode={} play={} rec={} "
                    "x={:.6f} y={:.6f} speed={:.4f}({}) snapDist={:.6f} prevObjId={} curObjId={} "
                    "prevObj=({:.6f},{:.6f}) curObj=({:.6f},{:.6f}) curObjReal=({:.6f},{:.6f})",
                    this->m_isSecondPlayer ? "P2" : "P1",
                    eng->tickOffset, skcFrame, static_cast<int>(eng->engineMode),
                    (eng->engineMode == MODE_EXECUTE) ? 1 : 0, (eng->engineMode == MODE_CAPTURE) ? 1 : 0,
                    pxBefore, pyBefore, this->m_playerSpeed, skkbot2::framealign::speedName(this->m_playerSpeed), snapBefore,
                    prevId, curId, prevObjX, prevObjY, objX, objY, objRealX, objRealY);
            }
            return;
        }

        PlayerObject::checkSnapJumpToObject(object);

        if (doLog) {
            const auto pxAfter = this->getPositionX();
            const auto pyAfter = this->getPositionY();
            const double snapAfter = this->m_snapDistance;
            const int snappedAfter = this->m_objectSnappedTo ? this->m_objectSnappedTo->m_uniqueID : 0;
            const bool changed = (pxAfter != pxBefore) || (pyAfter != pyBefore) || (snapAfter != snapBefore);
            if (changed || (prevId != curId && curId != 0)) {
                skkbot2::Logger::get().info(
                    "[FRAME-ALIGN] checkSnapJumpToObject p={} tickOff={} skcFrame={} mode={} play={} rec={} "
                    "x {:.6f}->{:.6f} (dx={:.6f}) y {:.6f}->{:.6f} (dy={:.6f}) snap {:.6f}->{:.6f} (ds={:.6f}) "
                    "speed={:.4f}({}) prevObjId={} curObjId={} snappedAfter={} "
                    "prevObj=({:.6f},{:.6f}) curObj=({:.6f},{:.6f}) curObjReal=({:.6f},{:.6f}) changed={}",
                    this->m_isSecondPlayer ? "P2" : "P1",
                    eng->tickOffset, skcFrame, static_cast<int>(eng->engineMode),
                    (eng->engineMode == MODE_EXECUTE) ? 1 : 0, (eng->engineMode == MODE_CAPTURE) ? 1 : 0,
                    pxBefore, pxAfter, (double)pxAfter - (double)pxBefore,
                    pyBefore, pyAfter, (double)pyAfter - (double)pyBefore,
                    snapBefore, snapAfter, snapAfter - snapBefore,
                    this->m_playerSpeed, skkbot2::framealign::speedName(this->m_playerSpeed),
                    prevId, curId, snappedAfter,
                    prevObjX, prevObjY, objX, objY, objRealX, objRealY,
                    changed ? 1 : 0);
            }
        }
    }
};
