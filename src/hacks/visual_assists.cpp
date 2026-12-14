#include <Geode/Geode.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/modify/CurrencyRewardLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/ShaderLayer.hpp>

#include "../skkBot.hpp"

using namespace geode::prelude;

namespace skk::visual {

static std::vector<geode::Hook*> g_deathEffectHooks;
static std::vector<geode::Hook*> g_mirrorHooks;
static std::vector<geode::Hook*> g_respawnFlashHooks;
static std::vector<geode::Hook*> g_shaderHooks;
static std::vector<geode::Hook*> g_hideCompleteEndHooks;
static std::vector<geode::Hook*> g_hideCompleteRewardHooks;
static int g_deathEffectState = -1;
static int g_mirrorState = -1;
static int g_respawnFlashState = -1;
static int g_shaderState = -1;
static int g_hideCompleteEndState = -1;
static int g_hideCompleteRewardState = -1;

static void syncHookGroup(std::vector<geode::Hook*> const& hooks, int& state, bool enable) {
    if (state == static_cast<int>(enable)) return;
    state = static_cast<int>(enable);
    for (auto* h : hooks) {
        if (!h) continue;
        if (enable && !h->isEnabled()) (void)h->enable();
        else if (!enable && h->isEnabled()) (void)h->disable();
    }
}

static void registerHooks(auto& self, std::vector<geode::Hook*>& out,
                          std::initializer_list<std::string_view> names) {
    for (auto& [name, h] : self.m_hooks) {
        if (!h) continue;
        bool want = false;
        for (auto n : names) {
            if (name == n) { want = true; break; }
        }
        if (!want) continue;
        h->setAutoEnable(false);
        out.push_back(h.get());
    }
}

void applyHideAttempts(bool enabled) {
    if (auto* gm = GameManager::get()) gm->setGameVariable("0135", enabled);
}

void applyHidePlaytestText(bool enabled) {
    if (auto* gm = GameManager::get()) gm->setGameVariable("0174", enabled);
}

void syncHooks() {
    auto* e = ReplayEngine::get();
    const bool noDeath = e && e->noDeathEffect;
    const bool noMirror = e && e->noMirror;
    const bool noRespawn = e && e->noRespawnFlash;
    const bool noShaders = e && e->noShaders;
    const bool hideComplete = e && e->hideComplete;
    const int prevShaderState = g_shaderState;
    syncHookGroup(g_deathEffectHooks, g_deathEffectState, noDeath);
    syncHookGroup(g_mirrorHooks, g_mirrorState, noMirror);
    syncHookGroup(g_respawnFlashHooks, g_respawnFlashState, noRespawn);
    syncHookGroup(g_shaderHooks, g_shaderState, noShaders);
    syncHookGroup(g_hideCompleteEndHooks, g_hideCompleteEndState, hideComplete);
    syncHookGroup(g_hideCompleteRewardHooks, g_hideCompleteRewardState, hideComplete);

    if (prevShaderState != -1 && prevShaderState != g_shaderState) {
        if (auto* pl = PlayLayer::get(); pl && pl->m_shaderLayer) {
            if (noShaders) {
                pl->m_shaderLayer->m_state.m_usesShaders = false;
                pl->m_shaderLayer->m_state.m_zLayerDirty = true;
                pl->updateShaderLayer(0.0f);
                if (pl->m_shaderLayer->getParent()) {
                    pl->m_shaderLayer->removeFromParentAndCleanup(false);
                }
            } else if (!(e && e->layoutMode)) {
                pl->m_shaderLayer->m_state.m_prevTime = -1.0;
                pl->m_shaderLayer->m_state.m_zLayerDirty = true;
                pl->updateShaderLayer(0.0f);
            }
        }
    }
}

void loadAndSync() {
    auto* e = ReplayEngine::get();
    auto* mod = Mod::get();
    auto* gm = GameManager::get();
    e->hideAttempts = gm ? gm->getGameVariable("0135") : mod->getSavedValue<bool>("gui_hide_attempts", false);
    e->hidePlaytestText = gm ? gm->getGameVariable("0174") : mod->getSavedValue<bool>("gui_hide_playtest_text", false);
    e->hideComplete = mod->getSavedValue<bool>("gui_hide_complete", false);
    e->noDeathEffect = mod->getSavedValue<bool>("gui_no_death_effect", false);
    e->noMirror = mod->getSavedValue<bool>("gui_no_mirror", false);
    e->noRespawnFlash = mod->getSavedValue<bool>("gui_no_respawn_flash", false);
    e->noShaders = mod->getSavedValue<bool>("gui_no_shaders", false);
    syncHooks();
}

}

$on_mod(Loaded) {
    skk::visual::loadAndSync();
}

class $modify(SkkVisualPlayerObject, PlayerObject) {
    static void onModify(auto& self) {
        skk::visual::registerHooks(self, skk::visual::g_deathEffectHooks,
            {"PlayerObject::playDeathEffect"});
        skk::visual::registerHooks(self, skk::visual::g_respawnFlashHooks,
            {"PlayerObject::playSpawnEffect"});
    }

    void playDeathEffect() {
    }

    void playSpawnEffect() {
    }
};

class $modify(SkkVisualGJBaseGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        skk::visual::registerHooks(self, skk::visual::g_mirrorHooks,
            {"GJBaseGameLayer::toggleFlipped"});
    }

    void toggleFlipped(bool p0, bool p1) {
        (void)p0;
        (void)p1;
    }
};

class $modify(SkkVisualEndLevelLayer, EndLevelLayer) {
    static void onModify(auto& self) {
        skk::visual::registerHooks(self, skk::visual::g_hideCompleteEndHooks,
            {"EndLevelLayer::showLayer"});
    }

    void showLayer(bool p0) {
        EndLevelLayer::showLayer(p0);
        this->setVisible(false);
    }
};

class $modify(SkkVisualCurrencyRewardLayer, CurrencyRewardLayer) {
    static void onModify(auto& self) {
        skk::visual::registerHooks(self, skk::visual::g_hideCompleteRewardHooks,
            {"CurrencyRewardLayer::init"});
    }

    bool init(int p0, int p1, int p2, int p3, CurrencySpriteType p4, int p5,
              CurrencySpriteType p6, int p7, cocos2d::CCPoint p8,
              CurrencyRewardType p9, float p10, float p11) {
        if (!CurrencyRewardLayer::init(p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11)) return false;
        this->setVisible(false);
        return true;
    }
};

class $modify(SkkVisualShaderLayer, ShaderLayer) {
    static void onModify(auto& self) {
        skk::visual::registerHooks(self, skk::visual::g_shaderHooks,
            {"ShaderLayer::performCalculations", "ShaderLayer::visit"});
    }

    void performCalculations() {
        ShaderLayer::performCalculations();
        m_state.m_usesShaders = false;
    }

    void visit() {
    }
};
