
#include <Geode/Geode.hpp>
#include "../core/hotpath.hpp"
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include "logger/logger.hpp"
#include "skkBot.hpp"

using namespace geode::prelude;

namespace skk::safe_mode {

bool on() {
    auto* engine = ReplayEngine::get();
    return engine && engine->safeMode;
}

bool freezeAttempts() {
    return on();
}

bool freezeJumps() {
    return on();
}

}

static geode::Hook* s_safeModeJumpsHook = nullptr;
static int s_safeModeJumpsState = -1;

static void syncSafeModeJumpsHook(bool active) {
    if (!s_safeModeJumpsHook || s_safeModeJumpsState == static_cast<int>(active)) return;
    s_safeModeJumpsState = static_cast<int>(active);
    if (active && !s_safeModeJumpsHook->isEnabled()) {
        (void)s_safeModeJumpsHook->enable();
    } else if (!active && s_safeModeJumpsHook->isEnabled()) {
        (void)s_safeModeJumpsHook->disable();
    }
}

class $modify(SafeModePlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        const bool ret = PlayLayer::init(level, dontCreateObjects);

        m_isTestMode = skk::safe_mode::on();
        syncSafeModeJumpsHook(skk::safe_mode::on() && skk::safe_mode::freezeJumps());
        if (m_isTestMode) {
            skkbot2::Logger::get().info(
                "skkBot2: safe mode on — progress suppressed for this level");
        }

        return ret;
    }

    void resetLevel() {
        syncSafeModeJumpsHook(skk::safe_mode::on() && skk::safe_mode::freezeJumps());
        if (skk::safe_mode::on() && skk::safe_mode::freezeAttempts() && m_level) {
            m_level->m_attempts = m_level->m_attempts - 1;
        }
        PlayLayer::resetLevel();
    }
};

class $modify(SafeModePlayerObject, PlayerObject) {
    static void onModify(auto& self) {
        if (auto res = self.getHook("PlayerObject::incrementJumps")) {
            s_safeModeJumpsHook = res.unwrap();
            s_safeModeJumpsHook->setAutoEnable(false);
        }
    }

void incrementJumps() {
          skkbot2::hot::Count skkbot2Count(skkbot2::hot::SafeModeJumps);
          if (skk::safe_mode::on() && skk::safe_mode::freezeJumps()) {
            return;
        }
        PlayerObject::incrementJumps();
    }
};