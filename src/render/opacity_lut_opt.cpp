#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GJEffectManager.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

using namespace geode::prelude;

namespace {

constexpr int kMaxGroupId = 9999;

struct OpacityLutState {
    std::array<float, kMaxGroupId + 1> lut{};
    std::vector<int> dirtyIds;
    GJEffectManager* manager = nullptr;
    bool inUpdateVis = false;
    bool valid = false;
    bool empty = true;

    OpacityLutState() {
        lut.fill(1.0f);
        dirtyIds.reserve(256);
    }

    void clearDirty() noexcept {
        for (int id : dirtyIds) {
            lut[id] = 1.0f;
        }
        dirtyIds.clear();
    }

    void rebuild(GJEffectManager* em) {
        clearDirty();
        manager = em;
        if (!em) {
            valid = false;
            empty = true;
            return;
        }
        const auto& map = em->m_opacityEffectMap;
        if (map.empty()) {
            empty = true;
            valid = true;
            return;
        }
        empty = false;
        for (const auto& [id, action] : map) {
            if (id >= 0 && id <= kMaxGroupId) {
                lut[id] = action.m_currentValue;
                dirtyIds.push_back(id);
            }
        }
        valid = true;
    }
};

thread_local OpacityLutState g_opacityLut;

}

class $modify(SkkOpacityLutPlayLayer, PlayLayer) {
    void updateVisibility(float dt) {
        auto& s = g_opacityLut;
        const bool prevIn = s.inUpdateVis;
        const bool prevValid = s.valid;
        GJEffectManager* const prevMgr = s.manager;
        const bool prevEmpty = s.empty;

        s.inUpdateVis = true;
        s.valid = false;
        PlayLayer::updateVisibility(dt);

        s.inUpdateVis = prevIn;
        s.valid = prevValid;
        s.manager = prevMgr;
        s.empty = prevEmpty;
    }
};

class $modify(SkkOpacityLutBaseLayer, GJBaseGameLayer) {
    void preUpdateVisibility(float dt) {
        GJBaseGameLayer::preUpdateVisibility(dt);
        if (g_opacityLut.inUpdateVis) {
            g_opacityLut.rebuild(m_effectManager);
        }
    }
};

class $modify(SkkOpacityLutEffectManager, GJEffectManager) {
    float opacityModForGroup(int id) {
        const auto& s = g_opacityLut;
        if (s.valid && this == s.manager) {
            if (s.empty) {
                return 1.0f;
            }
            const int k = (id < 0) ? 0 : ((id > kMaxGroupId) ? kMaxGroupId : id);
            return s.lut[k];
        }
        return GJEffectManager::opacityModForGroup(id);
    }
};
