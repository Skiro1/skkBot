#pragma once

#include <Geode/Geode.hpp>
#include <cocos2d.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include "skkBot.hpp"
#include "skc/skc_bot.hpp"

namespace skk::dashspin {

inline constexpr int kDashSpinActionTag = 12;

struct DashSnap {
    bool active = false;
    float baseRot = 0.f;
    float ratePerSec = 0.f;
    double startTickDt = 0.0;
};

struct State {
    bool pending = true;
    int halfTicksSeen = 0;
    double tickDt = 0.0;
    std::unordered_map<PlayerObject*, DashSnap> snaps;
};

inline State& state() {
    static State s;
    return s;
}

inline bool enabled() {
    if (!PlayLayer::get()) return false;
    auto* e = ReplayEngine::get();
    bool skk = e && (e->engineMode == MODE_CAPTURE || e->engineMode == MODE_EXECUTE);
    bool skc = skk::skc::Bot::get().isRecording() || skk::skc::Bot::get().isPlaying();
    return skk || skc;
}

inline float tickDelta() {
    float tps = 240.f;
    if (auto* engine = ReplayEngine::get()) {
        float rt = static_cast<float>(engine->runtimeTickRate());
        if (std::isfinite(rt) && rt > 0.f) tps = rt;
    }
    float warp = 1.f;
    if (auto* layer = GJBaseGameLayer::get()) {
        warp = layer->m_gameState.m_timeWarp;
    }
    if (!std::isfinite(warp) || warp <= 0.f) warp = 1.f;
    return 1.f / tps / std::max(warp, 1.f);
}

inline DashSnap& snapFor(PlayerObject* player) {
    return state().snaps[player];
}

inline void clearFor(PlayerObject* player) {
    if (!player) return;
    state().snaps.erase(player);
}

inline void reset() {
    auto& s = state();
    s.snaps.clear();
    s.pending = true;
    s.halfTicksSeen = 0;
    s.tickDt = 0.0;
}

inline void preStep() {
    auto& s = state();
    if (!s.pending) return;
    s.pending = false;
    if (enabled()) s.tickDt += static_cast<double>(tickDelta());
}

inline void postStep(bool isHalfTick) {
    auto& s = state();
    if (!isHalfTick) {
        s.halfTicksSeen = 0;
        s.pending = true;
        return;
    }
    if (++s.halfTicksSeen >= 2) {
        s.halfTicksSeen = 0;
        s.pending = true;
    }
}

}
