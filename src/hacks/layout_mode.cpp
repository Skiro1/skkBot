#include <Geode/Geode.hpp>
#include <Geode/modify/AnimatedGameObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/ParticleGameObject.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/ShaderLayer.hpp>

#include <Geode/binding/EffectGameObject.hpp>
#include <Geode/binding/GJGradientLayer.hpp>
#include <Geode/binding/GJMGLayer.hpp>
#include <Geode/binding/GJSpriteColor.hpp>

#include "../skkBot.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace geode::prelude;

namespace skk::layout {

namespace {

std::vector<geode::Hook*> g_layoutHooks;
bool g_hooksActive = false;
PlayLayer* g_portalPlayLayer = nullptr;
std::vector<std::pair<GameObject*, GameObject*>> g_portalBackPairs;
std::vector<int> g_hiddenGradientKeys;
bool g_realP1Visible = true;
bool g_realP2Visible = true;
bool g_hasSavedPlayerVis = false;

bool isPortalWithBackId(int id) {
    switch (id) {
        case 10:
        case 11:
        case 12:
        case 13:
        case 45:
        case 46:
        case 47:
        case 99:
        case 101:
        case 111:
        case 286:
        case 287:
        case 660:
        case 745:
        case 747:
        case 749:
        case 1331:
        case 1933:
        case 2064:
        case 2902:
        case 2926:
            return true;
        default:
            return false;
    }
}

void clearTrackingState() {
    g_portalBackPairs.clear();
    g_portalPlayLayer = nullptr;
    g_hiddenGradientKeys.clear();
    g_realP1Visible = true;
    g_realP2Visible = true;
    g_hasSavedPlayerVis = false;
}

void ensurePortalBackMap(PlayLayer* pl) {
    if (!pl) return;
    if (g_portalPlayLayer == pl) return;

    g_portalBackPairs.clear();
    g_portalPlayLayer = pl;
    if (!pl->m_objects) return;

    std::vector<GameObject*> pendingPortals;
    pendingPortals.reserve(64);
    for (auto* obj : CCArrayExt<GameObject*>(pl->m_objects)) {
        if (!obj) continue;
        if (isPortalWithBackId(obj->m_objectID) && !obj->m_isHide) {
            pendingPortals.push_back(obj);
            continue;
        }
        if (obj->m_objectID == 38 && !pendingPortals.empty()) {
            auto const backPos = obj->m_startPosition;
            GameObject* parent = nullptr;
            for (size_t i = pendingPortals.size(); i-- > 0;) {
                auto const pPos = pendingPortals[i]->m_startPosition;
                if (std::fabs(pPos.x - backPos.x) < 0.5f && std::fabs(pPos.y - backPos.y) < 0.5f) {
                    parent = pendingPortals[i];
                    pendingPortals.erase(pendingPortals.begin() + static_cast<ptrdiff_t>(i));
                    break;
                }
            }
            if (!parent) {
                parent = pendingPortals.back();
                pendingPortals.pop_back();
            }
            g_portalBackPairs.emplace_back(obj, parent);
        }
    }
    std::sort(g_portalBackPairs.begin(), g_portalBackPairs.end(),
              [](auto const& a, auto const& b) { return a.first < b.first; });
}

GameObject* findPortalBackParent(GameObject* backObj) {
    if (!backObj || g_portalBackPairs.empty()) return nullptr;
    auto it = std::lower_bound(
        g_portalBackPairs.begin(), g_portalBackPairs.end(), backObj,
        [](auto const& entry, GameObject* key) { return entry.first < key; });
    if (it != g_portalBackPairs.end() && it->first == backObj) {
        return it->second;
    }
    return nullptr;
}

void registerHook(geode::Result<geode::Hook*> res) {
    if (!res) return;
    auto* hook = res.unwrap();
    if (!hook) return;
    hook->setAutoEnable(false);
    g_layoutHooks.push_back(hook);
}

void setHooksEnabled(bool enable) {
    if (g_hooksActive == enable) return;
    g_hooksActive = enable;
    for (auto* hook : g_layoutHooks) {
        if (!hook) continue;
        if (enable) {
            (void)hook->enable();
        } else {
            (void)hook->disable();
        }
    }
}

cocos2d::ccColor3B const& tcbotLayoutColor(int id) {
    static constexpr cocos2d::ccColor3B kBg      { 40, 125, 255 };
    static constexpr cocos2d::ccColor3B kGround  { 0, 102, 255 };
    static constexpr cocos2d::ccColor3B kLine    { 255, 255, 255 };
    static constexpr cocos2d::ccColor3B kLbg     { 255, 175, 75 };
    static constexpr cocos2d::ccColor3B kBlack   { 0, 0, 0 };
    static constexpr cocos2d::ccColor3B kDefault { 255, 255, 255 };

    switch (id) {
        case 1000:
        case 1013:
        case 1014:
            return kBg;
        case 1001:
        case 1009:
            return kGround;
        case 1002:
            return kLine;
        case 1007:
            return kLbg;
        case 1010:
            return kBlack;
        default:
            return kDefault;
    }
}

bool isSpeedPortalId(int id) {
    switch (id) {
        case 200:
        case 201:
        case 202:
        case 203:
        case 1334:
            return true;
        default:
            return false;
    }
}

bool shouldShowInLayout(GameObject* obj) {
    if (!obj) return false;
    if (obj->m_objectID == 44) return true;

    if (obj->m_isNoTouch || obj->m_isDisabled || obj->m_isGroupDisabled) {
        return false;
    }

    switch (obj->m_objectType) {
        case GameObjectType::Decoration:
            if (obj->m_objectID == 38) {
                return shouldShowInLayout(findPortalBackParent(obj));
            }
            return obj->m_objectID == 749 || obj->m_objectID == 2064;
        case GameObjectType::Solid:
        case GameObjectType::Slope:
        case GameObjectType::Breakable:
        case GameObjectType::Hazard:
        case GameObjectType::AnimatedHazard:
        case GameObjectType::CubePortal:
        case GameObjectType::ShipPortal:
        case GameObjectType::BallPortal:
        case GameObjectType::UfoPortal:
        case GameObjectType::WavePortal:
        case GameObjectType::RobotPortal:
        case GameObjectType::SpiderPortal:
        case GameObjectType::SwingPortal:
        case GameObjectType::DualPortal:
        case GameObjectType::SoloPortal:
        case GameObjectType::InverseGravityPortal:
        case GameObjectType::NormalGravityPortal:
        case GameObjectType::GravityTogglePortal:
        case GameObjectType::RegularSizePortal:
        case GameObjectType::MiniSizePortal:
        case GameObjectType::InverseMirrorPortal:
        case GameObjectType::NormalMirrorPortal:
        case GameObjectType::TeleportPortal:
        case GameObjectType::YellowJumpPad:
        case GameObjectType::PinkJumpPad:
        case GameObjectType::GravityPad:
        case GameObjectType::RedJumpPad:
        case GameObjectType::SpiderPad:
        case GameObjectType::YellowJumpRing:
        case GameObjectType::PinkJumpRing:
        case GameObjectType::GravityRing:
        case GameObjectType::GreenRing:
        case GameObjectType::DropRing:
        case GameObjectType::RedJumpRing:
        case GameObjectType::CustomRing:
        case GameObjectType::DashRing:
        case GameObjectType::GravityDashRing:
        case GameObjectType::SpiderOrb:
        case GameObjectType::TeleportOrb:
        case GameObjectType::SecretCoin:
        case GameObjectType::UserCoin:
        case GameObjectType::Collectible:
            return true;
        case GameObjectType::Modifier:
            return isSpeedPortalId(obj->m_objectID) || obj->m_objectID == 2063;
        default:
            return false;
    }
}

bool isAlreadyHiddenVisuals(GameObject* obj) {
    if (!obj) return true;
    if (obj->m_isActivated || obj->isVisible() || obj->getParent() || obj->m_particle) {
        return false;
    }
    if (obj->m_glowSprite && (obj->m_glowSprite->isVisible() || obj->m_glowSprite->getParent())) {
        return false;
    }
    if (obj->m_colorSprite && obj->m_colorSprite->getParent() && obj->m_colorSprite->getParent() != obj &&
        obj->m_colorSprite->isVisible()) {
        return false;
    }
    return true;
}

void hideObjectVisuals(GameObject* obj) {
    if (!obj) return;
    obj->deactivateObject(true);
    obj->setVisible(false);
    if (obj->getParent()) {
        obj->removeFromParentAndCleanup(false);
    }
    if (obj->m_glowSprite) {
        obj->m_glowSprite->setVisible(false);
        if (obj->m_glowSprite->getParent()) {
            obj->m_glowSprite->removeFromParentAndCleanup(false);
        }
    }
    if (obj->m_colorSprite) {
        obj->m_colorSprite->setVisible(false);
        if (obj->m_colorSprite->getParent() && obj->m_colorSprite->getParent() != obj) {
            obj->m_colorSprite->removeFromParentAndCleanup(false);
        }
    }
    if (obj->m_particle) {
        auto* p = obj->m_particle;
        p->stopSystem();
        p->setVisible(false);
        obj->unclaimParticle();
        if (p->getParent()) {
            p->removeFromParentAndCleanup(false);
        }
    }
}

void silenceResidualParticles(PlayLayer* pl) {
    if (!pl) return;
    if (pl->m_unclaimedParticles) {
        for (auto* p : CCArrayExt<cocos2d::CCParticleSystemQuad*>(pl->m_unclaimedParticles)) {
            if (!p) continue;
            p->stopSystem();
            p->setVisible(false);
            if (p->getParent()) {
                p->removeFromParentAndCleanup(false);
            }
        }
    }
    if (pl->m_temporaryParticles) {
        for (auto* p : CCArrayExt<cocos2d::CCParticleSystemQuad*>(pl->m_temporaryParticles)) {
            if (!p) continue;
            p->stopSystem();
            p->setVisible(false);
        }
    }
}

}

void syncLayoutMode(bool enabled) {
    auto* pl = PlayLayer::get();
    setHooksEnabled(enabled && pl != nullptr);

    if (!pl) return;

    if (enabled) {
        ensurePortalBackMap(pl);
        if (!g_hasSavedPlayerVis) {
            g_realP1Visible = pl->m_player1 ? (!pl->m_player1->m_isHidden && pl->m_player1->isVisible()) : true;
            g_realP2Visible = pl->m_player2 ? (!pl->m_player2->m_isHidden && pl->m_player2->isVisible()) : true;
            g_hasSavedPlayerVis = true;
        }
        if (pl->m_player1) {
            pl->m_player1->toggleVisibility(true);
            pl->m_player1->setVisible(true);
        }
        if (pl->m_player2 && pl->m_gameState.m_isDualMode) {
            pl->m_player2->toggleVisibility(true);
            pl->m_player2->setVisible(true);
        }
    } else {
        if (g_hasSavedPlayerVis) {
            if (pl->m_player1) {
                pl->m_player1->toggleVisibility(g_realP1Visible);
                pl->m_player1->setVisible(g_realP1Visible);
            }
            if (pl->m_player2) {
                pl->m_player2->toggleVisibility(g_realP2Visible);
                pl->m_player2->setVisible(g_realP2Visible);
            }
            g_hasSavedPlayerVis = false;
        }
        if (pl->m_gradientLayers && !g_hiddenGradientKeys.empty()) {
            for (auto [key, layer] : CCDictionaryExt<int, GJGradientLayer*>(pl->m_gradientLayers)) {
                if (!layer || !layer->m_triggerObject) continue;
                if (std::find(g_hiddenGradientKeys.begin(), g_hiddenGradientKeys.end(), key) !=
                    g_hiddenGradientKeys.end()) {
                    layer->setVisible(true);
                }
            }
            g_hiddenGradientKeys.clear();
        }
    }

    if (enabled && pl->m_shaderLayer) {
        pl->m_shaderLayer->m_state.m_usesShaders = false;
        pl->m_shaderLayer->m_state.m_zLayerDirty = true;
        pl->updateShaderLayer(0.0f);
        if (pl->m_shaderLayer->getParent()) {
            pl->m_shaderLayer->removeFromParentAndCleanup(false);
        }
    }

    if (pl->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj) continue;
            if (enabled && !shouldShowInLayout(obj)) {
                if (!isAlreadyHiddenVisuals(obj)) {
                    hideObjectVisuals(obj);
                }
            } else {
                if (obj->m_isActivated || obj->getParent() || obj->isVisible()) {
                    obj->deactivateObject(true);
                }
                if (obj->m_particle && !obj->m_particle->isVisible()) {
                    obj->m_particle->setVisible(true);
                }
            }
        }
    }
    if (pl->m_uiObjects) {
        for (auto* obj : CCArrayExt<GameObject*>(pl->m_uiObjects)) {
            if (!obj) continue;
            if (enabled && !shouldShowInLayout(obj)) {
                if (!isAlreadyHiddenVisuals(obj)) {
                    hideObjectVisuals(obj);
                }
            } else if (obj->m_isActivated || obj->getParent() || obj->isVisible()) {
                obj->deactivateObject(true);
            }
        }
    }
    if (enabled) {
        silenceResidualParticles(pl);
    }
    if (pl->m_glitterParticles) {
        pl->m_glitterParticles->setVisible(!enabled);
    }
    if (!enabled && pl->m_shaderLayer) {
        pl->m_shaderLayer->m_state.m_prevTime = -1.0;
        pl->m_shaderLayer->m_state.m_zLayerDirty = true;
    }

    pl->updateVisibility(0.0f);
    pl->updateLevelColors();
    pl->updateGradientLayers();
    if (!enabled) {
        pl->updateShaderLayer(0.0f);
        auto* eng = ReplayEngine::get();
        if (eng && eng->noShaders && pl->m_shaderLayer && pl->m_shaderLayer->getParent()) {
            pl->m_shaderLayer->m_state.m_usesShaders = false;
            pl->m_shaderLayer->removeFromParentAndCleanup(false);
        }
    }
}

}

class $modify(LayoutGameObject, GameObject) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("GameObject::colorForMode"));
        skk::layout::registerHook(self.getHook("GameObject::groupOpacityMod"));
        skk::layout::registerHook(self.getHook("GameObject::activateObject"));
        skk::layout::registerHook(self.getHook("GameObject::setVisible"));
        skk::layout::registerHook(self.getHook("GameObject::setOpacity"));
    }

    cocos2d::ccColor3B const& colorForMode(int id, bool mainColor) {
        (void)mainColor;
        return skk::layout::tcbotLayoutColor(id);
    }

    float groupOpacityMod() {
        return skk::layout::shouldShowInLayout(this) ? 1.0f : 0.0f;
    }

    void activateObject() {
        if (!skk::layout::shouldShowInLayout(this)) {
            if (skk::layout::isAlreadyHiddenVisuals(this)) {
                m_unk3ee = false;
                return;
            }
            skk::layout::hideObjectVisuals(this);
            return;
        }

        if (m_isInvisible || m_isDisabled2) {
            bool const savedInvisible = m_isInvisible;
            bool const savedDisabled2 = m_isDisabled2;
            m_isInvisible = false;
            m_isDisabled2 = false;
            GameObject::activateObject();
            m_isInvisible = savedInvisible;
            m_isDisabled2 = savedDisabled2;
        } else {
            GameObject::activateObject();
        }

        if (m_particle && !m_particle->isVisible()) {
            m_particle->setVisible(true);
        }
    }

    void setVisible(bool visible) {
        if (!skk::layout::shouldShowInLayout(this)) {
            if (!isVisible() && !m_particle &&
                (!m_glowSprite || !m_glowSprite->isVisible()) &&
                (!m_colorSprite || !m_colorSprite->isVisible())) {
                return;
            }
            GameObject::setVisible(false);
            return;
        }
        GameObject::setVisible(visible);
    }

    void setOpacity(unsigned char opacity) {
        if (!skk::layout::shouldShowInLayout(this)) {
            if (!isVisible() && !getParent()) {
                return;
            }
            GameObject::setOpacity(0);
            return;
        }

        bool const glowDesynced =
            m_glowSprite && m_glowSprite->getOpacity() == 0 && m_opacityMod > 0.0f && m_colorType != 2;
        bool const needOverride =
            m_isDisabled2 || m_shouldBlendBase || m_shouldBlendDetail || m_opacityMod2 > 0.0f ||
            (m_baseColor && m_baseColor->m_opacity != 1.0f) ||
            (m_detailColor && m_detailColor->m_opacity != 1.0f);
        if (!needOverride && !glowDesynced && opacity == 255 && getOpacity() == 255 &&
            (!m_colorSprite || m_colorSprite->getOpacity() == 255)) {
            return;
        }

        bool const savedDisabled2 = m_isDisabled2;
        bool const savedBlendBase = m_shouldBlendBase;
        bool const savedBlendDetail = m_shouldBlendDetail;
        float const savedOpacityMod2 = m_opacityMod2;
        float const savedBaseOpacity = m_baseColor ? m_baseColor->m_opacity : 1.0f;
        float const savedDetailOpacity = m_detailColor ? m_detailColor->m_opacity : 1.0f;

        if (needOverride) {
            m_isDisabled2 = false;
            m_shouldBlendBase = false;
            m_shouldBlendDetail = false;
            m_opacityMod2 = 0.0f;
            if (m_baseColor) m_baseColor->m_opacity = 1.0f;
            if (m_detailColor) m_detailColor->m_opacity = 1.0f;
        }

        GameObject::setOpacity(255);

        if (glowDesynced && m_glowSprite->getOpacity() == 0) {
            auto const glowOpacity = static_cast<unsigned char>(std::clamp(255.0f * m_opacityMod, 0.0f, 255.0f));
            m_glowSprite->setOpacity(glowOpacity);
            m_glowSprite->setChildOpacity(glowOpacity);
        }

        if (needOverride) {
            m_isDisabled2 = savedDisabled2;
            m_shouldBlendBase = savedBlendBase;
            m_shouldBlendDetail = savedBlendDetail;
            m_opacityMod2 = savedOpacityMod2;
            if (m_baseColor) m_baseColor->m_opacity = savedBaseOpacity;
            if (m_detailColor) m_detailColor->m_opacity = savedDetailOpacity;
        }
    }
};

class $modify(LayoutAnimatedGameObject, AnimatedGameObject) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("AnimatedGameObject::activateObject"));
        skk::layout::registerHook(self.getHook("AnimatedGameObject::updateSyncedAnimation"));
    }

    void activateObject() {
        if (!skk::layout::shouldShowInLayout(this)) {
            if (skk::layout::isAlreadyHiddenVisuals(this)) {
                m_unk3ee = false;
                return;
            }
            skk::layout::hideObjectVisuals(this);
            return;
        }

        AnimatedGameObject::activateObject();
    }

    void updateSyncedAnimation(float totalTime, int frameIndex) {
        if (!skk::layout::shouldShowInLayout(this)) return;
        AnimatedGameObject::updateSyncedAnimation(totalTime, frameIndex);
    }
};

class $modify(LayoutEnhancedGameObject, EnhancedGameObject) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("EnhancedGameObject::updateSyncedAnimation"));
        skk::layout::registerHook(self.getHook("EnhancedGameObject::updateRotateAction"));
    }

    void updateSyncedAnimation(float totalTime, int frameIndex) {
        if (!skk::layout::shouldShowInLayout(this)) return;
        EnhancedGameObject::updateSyncedAnimation(totalTime, frameIndex);
    }

    void updateRotateAction(float dt) {
        if (!skk::layout::shouldShowInLayout(this)) return;
        EnhancedGameObject::updateRotateAction(dt);
    }
};

class $modify(LayoutParticleGameObject, ParticleGameObject) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("ParticleGameObject::updateSyncedAnimation"));
    }

    void updateSyncedAnimation(float totalTime, int frameIndex) {
        if (!skk::layout::shouldShowInLayout(this)) return;
        ParticleGameObject::updateSyncedAnimation(totalTime, frameIndex);
    }
};

class $modify(LayoutBaseGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("GJBaseGameLayer::updateLevelColors"));
        skk::layout::registerHook(self.getHook("GJBaseGameLayer::visitWithColorFlash"));
        skk::layout::registerHook(self.getHook("GJBaseGameLayer::updateGradientLayers"));
        skk::layout::registerHook(self.getHook("GJBaseGameLayer::claimCustomParticle"));
        skk::layout::registerHook(self.getHook("GJBaseGameLayer::spawnParticleTrigger"));
    }

    void updateLevelColors() {
        GJBaseGameLayer::updateLevelColors();
        if (m_background) {
            m_background->setColor(skk::layout::tcbotLayoutColor(1000));
        }
        if (m_groundLayer) {
            m_groundLayer->updateGround01Color(skk::layout::tcbotLayoutColor(1001));
            m_groundLayer->updateGround02Color(skk::layout::tcbotLayoutColor(1009));
            if (m_groundLayer->m_lineSprite) {
                m_groundLayer->m_lineSprite->setColor(skk::layout::tcbotLayoutColor(1002));
                m_groundLayer->m_lineSprite->setOpacity(255);
            }
        }
        if (m_groundLayer2) {
            m_groundLayer2->updateGround01Color(skk::layout::tcbotLayoutColor(1001));
            m_groundLayer2->updateGround02Color(skk::layout::tcbotLayoutColor(1009));
            if (m_groundLayer2->m_lineSprite) {
                m_groundLayer2->m_lineSprite->setColor(skk::layout::tcbotLayoutColor(1002));
                m_groundLayer2->m_lineSprite->setOpacity(255);
            }
        }
        if (m_middleground) {
            m_middleground->updateGroundColor(skk::layout::tcbotLayoutColor(1013), true);
            m_middleground->updateGroundColor(skk::layout::tcbotLayoutColor(1014), false);
        }
    }

    void visitWithColorFlash() {
        CCNode::visit();
    }

    void updateGradientLayers() {
        if (!m_gradientLayers) return;
        for (auto [key, layer] : CCDictionaryExt<int, GJGradientLayer*>(m_gradientLayers)) {
            if (!layer) continue;
            if (layer->isVisible()) {
                if (std::find(skk::layout::g_hiddenGradientKeys.begin(),
                              skk::layout::g_hiddenGradientKeys.end(),
                              key) == skk::layout::g_hiddenGradientKeys.end()) {
                    skk::layout::g_hiddenGradientKeys.push_back(key);
                }
                layer->setVisible(false);
            }
        }
    }

    cocos2d::CCParticleSystemQuad* claimCustomParticle(
        std::string const& key,
        cocos2d::ParticleStruct const& particleStruct,
        int zLayer,
        int zOrder,
        int uiObject,
        bool dontAdd
    ) {
        (void)key;
        (void)particleStruct;
        (void)zLayer;
        (void)zOrder;
        (void)uiObject;
        (void)dontAdd;
        return nullptr;
    }

    void spawnParticleTrigger(int particleID, cocos2d::CCPoint position, float rotation, float scale) {
        (void)particleID;
        (void)position;
        (void)rotation;
        (void)scale;
    }
};

class $modify(LayoutPlayerObject, PlayerObject) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("PlayerObject::toggleVisibility"));
    }

    void toggleVisibility(bool visible) {
        if (auto* pl = PlayLayer::get()) {
            if (this == pl->m_player1) {
                skk::layout::g_realP1Visible = visible;
                skk::layout::g_hasSavedPlayerVis = true;
                PlayerObject::toggleVisibility(true);
                return;
            }
            if (this == pl->m_player2) {
                skk::layout::g_realP2Visible = visible;
                skk::layout::g_hasSavedPlayerVis = true;
                PlayerObject::toggleVisibility(pl->m_gameState.m_isDualMode ? true : visible);
                return;
            }
        }
        PlayerObject::toggleVisibility(visible);
    }
};

class $modify(LayoutShaderLayer, ShaderLayer) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("ShaderLayer::performCalculations"));
        skk::layout::registerHook(self.getHook("ShaderLayer::visit"));
    }

    void performCalculations() {
        ShaderLayer::performCalculations();
        m_state.m_usesShaders = false;
    }

    void visit() {
    }
};

class $modify(LayoutPlayLayer, PlayLayer) {
    static void onModify(auto& self) {
        skk::layout::registerHook(self.getHook("PlayLayer::updateVisibility"));
    }

    void updateVisibility(float dt) {
        PlayLayer::updateVisibility(dt);

        int const limit = std::min(m_activeObjectsCount, static_cast<int>(m_activeObjects.size()));
        for (int i = 0; i < limit; ++i) {
            auto* obj = m_activeObjects[i];
            if (!obj) continue;
            if (!obj->m_isActivated && !obj->getParent() && !obj->isVisible() && !obj->m_particle) {
                continue;
            }
            if (!skk::layout::shouldShowInLayout(obj)) {
                skk::layout::hideObjectVisuals(obj);
            } else {
                if (!obj->getParent() || !obj->isVisible()) {
                    obj->deactivateObject(true);
                    obj->activateObject();
                }
                if (obj->getOpacity() != 255 ||
                    (obj->m_colorSprite && obj->m_colorSprite->getOpacity() != 255) ||
                    (obj->m_glowSprite && obj->m_glowSprite->getOpacity() == 0 &&
                     obj->m_opacityMod > 0.0f && obj->m_colorType != 2)) {
                    obj->setOpacity(255);
                }
            }
        }

        if (m_uiObjects) {
            for (auto* obj : CCArrayExt<GameObject*>(m_uiObjects)) {
                if (!obj || skk::layout::isAlreadyHiddenVisuals(obj)) continue;
                if (!skk::layout::shouldShowInLayout(obj)) {
                    skk::layout::hideObjectVisuals(obj);
                }
            }
        }

        if (m_glitterParticles && m_glitterParticles->isVisible()) {
            m_glitterParticles->setVisible(false);
        }

        if (m_player1 && (m_player1->m_isHidden || !m_player1->isVisible())) {
            if (!skk::layout::g_hasSavedPlayerVis) {
                skk::layout::g_realP1Visible = false;
                skk::layout::g_hasSavedPlayerVis = true;
            }
            m_player1->toggleVisibility(true);
            m_player1->setVisible(true);
        }
        if (m_player2 && m_gameState.m_isDualMode && (m_player2->m_isHidden || !m_player2->isVisible())) {
            if (!skk::layout::g_hasSavedPlayerVis) {
                skk::layout::g_realP2Visible = false;
                skk::layout::g_hasSavedPlayerVis = true;
            }
            m_player2->toggleVisibility(true);
            m_player2->setVisible(true);
        }
    }

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        skk::layout::clearTrackingState();
        auto* engine = ReplayEngine::get();
        if (engine && engine->layoutMode) {
            skk::layout::syncLayoutMode(true);
        }
    }

    void onQuit() {
        skk::layout::setHooksEnabled(false);
        skk::layout::clearTrackingState();
        PlayLayer::onQuit();
    }
};
