#include "physics/near_movers.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/EffectGameObject.hpp>
#include <Geode/binding/HardStreak.hpp>
#include <Geode/binding/OBB2D.hpp>
#include <Geode/cocos/draw_nodes/CCDrawNode.h>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/binding/TeleportPortalObject.hpp>

#include "logger/logger.hpp"

#include "skkBot.hpp"
#include "skc/skc_bot.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cctype>
#include <string>

using namespace geode::prelude;

namespace skk::trajectory {

Settings g_settings;

bool g_simulating = false;
bool g_simDead = false;
bool g_simFullPhysics = false;
bool g_inSpiderRay = false;
bool g_bypassPortalOverride = false;
bool g_simHasBorders = false;
float g_simMinPortalY = 0.0f;
float g_simMaxPortalY = 0.0f;
thread_local std::vector<GameObject*> g_simActivatedPortals;
float g_dtStep = 1.0f / 240.0f;
bool g_dtStepValid = false;

bool isSimulating() { return g_simulating; }
void setSimulating(bool v) { g_simulating = v; }
bool isSimDead() { return g_simDead; }
void setSimDead(bool v) { g_simDead = v; }
bool isSimFullPhysics() { return g_simFullPhysics; }
void setSimFullPhysics(bool v) { g_simFullPhysics = v; }
Settings& settings() { return g_settings; }

geode::Ref<PlayerObject> g_dummyJump = nullptr;
geode::Ref<PlayerObject> g_dummyNormal = nullptr;

PlayerObject* getDummyJump() { return g_dummyJump.data(); }
PlayerObject* getDummyNormal() { return g_dummyNormal.data(); }

void runSimulation(PlayLayer* layer);

namespace {

class TrajectoryDrawNode : public cocos2d::CCDrawNode {
public:
    static TrajectoryDrawNode* create() {
        auto* node = new TrajectoryDrawNode();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    void visit() override {
        if (auto* pl = PlayLayer::get()) {
            runSimulation(pl);
            if (pl->m_objectLayer && getParent()) {
                const auto layerToWorld =
                    pl->m_objectLayer->nodeToWorldTransform();
                const auto worldToParent = getParent()->worldToNodeTransform();
                setAdditionalTransform(
                    cocos2d::CCAffineTransformConcat(layerToWorld,
                                                     worldToParent));
            }
        }
        CCDrawNode::visit();
    }
};

geode::Ref<TrajectoryDrawNode> g_drawNode = nullptr;

}

bool hasDrawNode() {
    return g_drawNode != nullptr;
}

float tickDelta(PlayLayer* layer) {
    if (g_dtStepValid && g_dtStep > 0.0f) {
        return g_dtStep;
    }
    double tps = 240.0;
    if (auto* engine = ReplayEngine::get()) {
        tps = engine->runtimeTickRate();
    }
    double warp = 1.0;
    if (layer) {
        warp = std::clamp<double>(layer->m_gameState.m_timeWarp, 0.0, 1.0);
    }
    if (warp <= 0.0) {
        warp = 1.0;
    }
    return static_cast<float>(warp / std::max(1.0, tps));
}

void copyPlayerState(PlayerObject* from, PlayerObject* to) {
    if (!from || !to) return;

    to->m_wasTeleported = from->m_wasTeleported;
    to->m_fixGravityBug = from->m_fixGravityBug;
    to->m_reverseSync = from->m_reverseSync;

    to->m_yVelocityBeforeSlope = from->m_yVelocityBeforeSlope;
    to->m_dashX = from->m_dashX;
    to->m_dashY = from->m_dashY;
    to->m_dashAngle = from->m_dashAngle;
    to->m_dashStartTime = from->m_dashStartTime;
    to->m_slopeStartTime = from->m_slopeStartTime;
    to->m_justPlacedStreak = from->m_justPlacedStreak;

    to->m_lastCollisionBottom = from->m_lastCollisionBottom;
    to->m_lastCollisionTop = from->m_lastCollisionTop;
    to->m_lastCollisionLeft = from->m_lastCollisionLeft;
    to->m_lastCollisionRight = from->m_lastCollisionRight;
    to->m_unk50C = from->m_unk50C;
    to->m_unk510 = from->m_unk510;
    to->m_currentSlope2 = from->m_currentSlope2;
    to->m_preLastGroundObject = from->m_preLastGroundObject;
    to->m_slopeAngle = from->m_slopeAngle;
    to->m_slopeSlidingMaybeRotated = from->m_slopeSlidingMaybeRotated;
    to->m_quickCheckpointMode = from->m_quickCheckpointMode;
    to->m_collidedObject = from->m_collidedObject;
    to->m_lastGroundObject = from->m_lastGroundObject;
    to->m_collidingWithLeft = from->m_collidingWithLeft;
    to->m_collidingWithRight = from->m_collidingWithRight;
    to->m_maybeSavedPlayerFrame = from->m_maybeSavedPlayerFrame;
    to->m_scaleXRelated2 = from->m_scaleXRelated2;
    to->m_groundYVelocity = from->m_groundYVelocity;
    to->m_yVelocityRelated = from->m_yVelocityRelated;
    to->m_scaleXRelated3 = from->m_scaleXRelated3;

    to->m_scaleXRelated4 = from->m_scaleXRelated4;
    to->m_scaleXRelated5 = from->m_scaleXRelated5;
    to->m_isCollidingWithSlope = from->m_isCollidingWithSlope;
    to->m_isBallRotating = from->m_isBallRotating;
    to->m_unk669 = from->m_unk669;
    to->m_currentPotentialSlope = from->m_currentPotentialSlope;
    to->m_currentSlope = from->m_currentSlope;
    to->unk_584 = from->unk_584;
    to->m_collidingWithSlopeId = from->m_collidingWithSlopeId;
    to->m_slopeFlipGravityRelated = from->m_slopeFlipGravityRelated;
    to->m_slopeAngleRadians = from->m_slopeAngleRadians;
    to->m_rotationSpeed = from->m_rotationSpeed;
    to->m_rotateSpeed = from->m_rotateSpeed;
    to->m_isRotating = from->m_isRotating;
    to->m_isBallRotating2 = from->m_isBallRotating2;
    to->m_isHidden = from->m_isHidden;

    to->m_speedMultiplier = from->m_speedMultiplier;
    to->m_yStart = from->m_yStart;
    to->m_gravity = from->m_gravity;
    to->m_trailingParticleLife = from->m_trailingParticleLife;
    to->m_unk648 = from->m_unk648;
    to->m_gameModeChangedTime = from->m_gameModeChangedTime;
    to->m_padRingRelated = from->m_padRingRelated;
    to->m_maybeReducedEffects = from->m_maybeReducedEffects;
    to->m_maybeIsFalling = from->m_maybeIsFalling;
    to->m_shouldTryPlacingCheckpoint = from->m_shouldTryPlacingCheckpoint;
    to->m_playEffects = from->m_playEffects;
    to->m_maybeCanRunIntoBlocks = from->m_maybeCanRunIntoBlocks;
    to->m_hasGroundParticles = from->m_hasGroundParticles;
    to->m_hasShipParticles = from->m_hasShipParticles;
    to->m_isOnGround3 = from->m_isOnGround3;
    to->m_checkpointTimeout = from->m_checkpointTimeout;
    to->m_lastCheckpointTime = from->m_lastCheckpointTime;
    to->m_lastFlipTime = from->m_lastFlipTime;
    to->m_flashTime = from->m_flashTime;
    to->m_flashDuration = from->m_flashDuration;
    to->m_flashDelay = from->m_flashDelay;
    to->m_flashMainColor = from->m_flashMainColor;
    to->m_flashSecondColor = from->m_flashSecondColor;
    to->m_lastSpiderFlipTime = from->m_lastSpiderFlipTime;
    to->m_unkBool5 = from->m_unkBool5;
    to->m_maybeIsVehicleGlowing = from->m_maybeIsVehicleGlowing;
    to->m_accelerationOrSpeed = from->m_accelerationOrSpeed;
    to->m_snapDistance = from->m_snapDistance;
    to->m_usedRingThisStep = from->m_usedRingThisStep;
    to->m_objectSnappedTo = from->m_objectSnappedTo;
    to->m_onFlyCheckpointTries = from->m_onFlyCheckpointTries;
    to->m_maybeSpriteRelated = from->m_maybeSpriteRelated;

    to->m_useLandParticles0 = from->m_useLandParticles0;
    to->m_landParticlesAngle = from->m_landParticlesAngle;
    to->m_landParticleRelatedY = from->m_landParticleRelatedY;
    to->m_playerStreak = from->m_playerStreak;
    to->m_streakStrokeWidth = from->m_streakStrokeWidth;
    to->m_disableStreakTint = from->m_disableStreakTint;
    to->m_alwaysShowStreak = from->m_alwaysShowStreak;
    to->m_shipStreakType = from->m_shipStreakType;
    to->m_slopeRotation = from->m_slopeRotation;
    to->m_currentSlopeYVelocity = from->m_currentSlopeYVelocity;
    to->m_unk3d0 = from->m_unk3d0;
    to->m_blackOrbRelated = from->m_blackOrbRelated;
    to->m_unk3e0 = from->m_unk3e0;
    to->m_unk3e1 = from->m_unk3e1;
    to->m_isAccelerating = from->m_isAccelerating;
    to->m_isCurrentSlopeTop = from->m_isCurrentSlopeTop;
    to->m_collidedTopMinY = from->m_collidedTopMinY;
    to->m_collidedBottomMaxY = from->m_collidedBottomMaxY;
    to->m_collidedLeftMaxX = from->m_collidedLeftMaxX;
    to->m_collidedRightMinX = from->m_collidedRightMinX;
    to->m_fadeOutStreak = from->m_fadeOutStreak;
    to->m_canPlaceCheckpoint = from->m_canPlaceCheckpoint;
    to->m_originalMainColor = from->m_originalMainColor;
    to->m_originalSecondColor = from->m_originalSecondColor;
    to->m_maybeIsColliding = from->m_maybeIsColliding;

    to->m_jumpBuffered = from->m_jumpBuffered;
    to->m_stateRingJump = from->m_stateRingJump;
    to->m_wasJumpBuffered = from->m_wasJumpBuffered;
    to->m_wasRobotJump = from->m_wasRobotJump;
    to->m_stateJumpBuffered = from->m_stateJumpBuffered;
    to->m_stateRingJump2 = from->m_stateRingJump2;
    to->m_touchedRing = from->m_touchedRing;
    to->m_touchedCustomRing = from->m_touchedCustomRing;
    to->m_touchedGravityPortal = from->m_touchedGravityPortal;
    to->m_maybeTouchedBreakableBlock = from->m_maybeTouchedBreakableBlock;
    to->m_jumpRelatedAC2 = from->m_jumpRelatedAC2;
    to->m_touchedPad = from->m_touchedPad;

    to->m_yVelocity = from->m_yVelocity;
    to->m_fallSpeed = from->m_fallSpeed;
    to->m_isOnSlope = from->m_isOnSlope;
    to->m_wasOnSlope = from->m_wasOnSlope;
    to->m_slopeVelocity = from->m_slopeVelocity;
    to->m_maybeUpsideDownSlope = from->m_maybeUpsideDownSlope;
    to->m_isShip = from->m_isShip;
    to->m_isBird = from->m_isBird;
    to->m_isBall = from->m_isBall;
    to->m_isDart = from->m_isDart;
    to->m_isRobot = from->m_isRobot;
    to->m_isSpider = from->m_isSpider;
    to->m_isUpsideDown = from->m_isUpsideDown;
    to->m_isDead = from->m_isDead;
    to->m_isOnGround = from->m_isOnGround;
    to->m_isGoingLeft = from->m_isGoingLeft;
    to->m_isSideways = from->m_isSideways;
    to->m_isSwing = from->m_isSwing;

    to->m_reverseRelated = from->m_reverseRelated;
    to->m_maybeReverseSpeed = from->m_maybeReverseSpeed;
    to->m_maybeReverseAcceleration = from->m_maybeReverseAcceleration;
    to->m_xVelocityRelated2 = from->m_xVelocityRelated2;
    to->m_isDashing = from->m_isDashing;
    to->m_dashFireFrame = from->m_dashFireFrame;
    to->m_groundObjectMaterial = from->m_groundObjectMaterial;
    to->m_vehicleSize = from->m_vehicleSize;
    to->m_playerSpeed = from->m_playerSpeed;
    to->m_shipRotation = from->m_shipRotation;
    to->m_lastPortalPos = from->m_lastPortalPos;
    to->m_unkUnused3 = from->m_unkUnused3;
    to->m_isOnGround2 = from->m_isOnGround2;
    to->m_lastLandTime = from->m_lastLandTime;
    to->m_platformerVelocityRelated = from->m_platformerVelocityRelated;
    to->m_maybeIsBoosted = from->m_maybeIsBoosted;
    to->m_scaleXRelatedTime = from->m_scaleXRelatedTime;
    to->m_decreaseBoostSlide = from->m_decreaseBoostSlide;
    to->m_unkA29 = from->m_unkA29;
    to->m_isLocked = from->m_isLocked;
    to->m_controlsDisabled = from->m_controlsDisabled;
    to->m_lastGroundedPos = from->m_lastGroundedPos;

    to->m_lastActivatedPortal = from->m_lastActivatedPortal;
    to->m_hasEverJumped = from->m_hasEverJumped;
    to->m_hasEverHitRing = from->m_hasEverHitRing;
    to->m_playerColor1 = from->m_playerColor1;
    to->m_playerColor2 = from->m_playerColor2;

    to->m_position = from->m_position;
    to->setPosition(from->getPosition());
    to->setRotation(from->getRotation());

    to->m_isSecondPlayer = from->m_isSecondPlayer;
    to->m_unkA99 = from->m_unkA99;
    to->m_totalTime = from->m_totalTime;
    to->m_isBeingSpawnedByDualPortal = from->m_isBeingSpawnedByDualPortal;
    to->m_audioScale = from->m_audioScale;
    to->m_unkAngle1 = from->m_unkAngle1;
    to->m_yVelocityRelated3 = from->m_yVelocityRelated3;
    to->m_defaultMiniIcon = from->m_defaultMiniIcon;
    to->m_swapColors = from->m_swapColors;
    to->m_switchDashFireColor = from->m_switchDashFireColor;
    to->m_followRelated = from->m_followRelated;
    to->m_unk838 = from->m_unk838;

    to->m_stateOnGround = from->m_stateOnGround;
    to->m_stateUnk = from->m_stateUnk;
    to->m_stateBoostX = from->m_stateBoostX;
    to->m_stateBoostY = from->m_stateBoostY;
    to->m_maybeStateForce2 = from->m_maybeStateForce2;
    to->m_stateScale = from->m_stateScale;
    to->m_platformerXVelocity = from->m_platformerXVelocity;
    to->m_holdingRight = from->m_holdingRight;
    to->m_holdingLeft = from->m_holdingLeft;
    to->m_leftPressedFirst = from->m_leftPressedFirst;
    to->m_scaleXRelated = from->m_scaleXRelated;
    to->m_maybeHasStopped = from->m_maybeHasStopped;
    to->m_xVelocityRelated = from->m_xVelocityRelated;
    to->m_maybeGoingCorrectSlopeDirection = from->m_maybeGoingCorrectSlopeDirection;
    to->m_isSliding = from->m_isSliding;
    to->m_maybeSlopeForce = from->m_maybeSlopeForce;
    to->m_isOnIce = from->m_isOnIce;
    to->m_physDeltaRelated = from->m_physDeltaRelated;
    to->m_isOnGround4 = from->m_isOnGround4;
    to->m_maybeSlidingTime = from->m_maybeSlidingTime;
    to->m_maybeSlidingStartTime = from->m_maybeSlidingStartTime;
    to->m_changedDirectionsTime = from->m_changedDirectionsTime;
    to->m_slopeEndTime = from->m_slopeEndTime;
    to->m_isMoving = from->m_isMoving;
    to->m_platformerMovingLeft = from->m_platformerMovingLeft;
    to->m_platformerMovingRight = from->m_platformerMovingRight;
    to->m_isSlidingRight = from->m_isSlidingRight;
    to->m_maybeChangedDirectionAngle = from->m_maybeChangedDirectionAngle;
    to->m_unkUnused2 = from->m_unkUnused2;
    to->m_isPlatformer = from->m_isPlatformer;

    to->m_stateNoAutoJump = from->m_stateNoAutoJump;
    to->m_stateDartSlide = from->m_stateDartSlide;
    to->m_stateHitHead = from->m_stateHitHead;
    to->m_stateFlipGravity = from->m_stateFlipGravity;
    to->m_gravityMod = from->m_gravityMod;
    to->m_stateForce = from->m_stateForce;
    to->m_stateForceVector = from->m_stateForceVector;
    to->m_affectedByForces = from->m_affectedByForces;
    to->m_somethingPlayerSpeedTime = from->m_somethingPlayerSpeedTime;
    to->m_playerSpeedAC = from->m_playerSpeedAC;
    to->m_fixRobotJump = from->m_fixRobotJump;
    to->m_inputsLocked = from->m_inputsLocked;
    to->m_gv0123 = from->m_gv0123;
    to->m_iconRequestID = from->m_iconRequestID;

    to->m_unkUnused = from->m_unkUnused;
    to->m_isOutOfBounds = from->m_isOutOfBounds;
    to->m_fallStartY = from->m_fallStartY;
    to->m_disablePlayerSqueeze = from->m_disablePlayerSqueeze;
    to->m_robotAnimation1Enabled = from->m_robotAnimation1Enabled;
    to->m_robotAnimation2Enabled = from->m_robotAnimation2Enabled;
    to->m_spiderAnimationEnabled = from->m_spiderAnimationEnabled;
    to->m_ignoreDamage = from->m_ignoreDamage;
    to->m_enable22Changes = from->m_enable22Changes;
}


cocos2d::ccColor4F parseHexColor(std::string const& hex, cocos2d::ccColor4F fallback) {
    std::string s = hex;
    if (!s.empty() && s.front() == '#') s.erase(s.begin());
    if (s.size() != 6 && s.size() != 8) return fallback;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return fallback;
    }
    auto byte = [&](size_t i) {
        return static_cast<float>(std::stoi(s.substr(i, 2), nullptr, 16)) / 255.0f;
    };
    return ccc4f(byte(0), byte(2), byte(4), s.size() == 8 ? byte(6) : 1.0f);
}

PlayerObject* createVirtualPlayer(PlayLayer* layer) {
    if (!layer) return nullptr;
    auto* dummy = PlayerObject::create(1, 1, layer, layer, true);
    if (dummy) {
        dummy->setPosition({0, 105});
        dummy->setVisible(false);
        dummy->setID("skk-trajectory-dummy"_spr);
        if (layer->m_objectLayer) {
            layer->m_objectLayer->addChild(dummy);
        }
    }
    return dummy;
}

void reset();

void initForLayer(PlayLayer* layer) {
    if (!layer || !layer->m_objectLayer) return;

    reset();

    g_dummyJump = createVirtualPlayer(layer);
    g_dummyNormal = createVirtualPlayer(layer);

    auto* node = TrajectoryDrawNode::create();
    if (node) {
        node->setBlendFunc(ccBlendFunc{GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        node->setZOrder(9999);
        node->setID("skk-trajectory"_spr);
        node->m_bUseArea = false;
        layer->addChild(node, 9999);
        g_drawNode = node;
    }
    skkbot2::log::info(
        "[TRAJ] initForLayer: dummyJump={} dummyNormal={} drawNode={}",
        g_dummyJump != nullptr, g_dummyNormal != nullptr, g_drawNode != nullptr);
}

void clearCollisionLogs(PlayerObject* player) {
    if (!player) return;
    if (player->m_collisionLogTop) player->m_collisionLogTop->removeAllObjects();
    if (player->m_collisionLogBottom) player->m_collisionLogBottom->removeAllObjects();
    if (player->m_collisionLogLeft) player->m_collisionLogLeft->removeAllObjects();
    if (player->m_collisionLogRight) player->m_collisionLogRight->removeAllObjects();
    player->m_prevCollisionTop = player->m_lastCollisionTop;
    player->m_prevCollisionBottom = player->m_lastCollisionBottom;
}

void renderHitboxOutline(cocos2d::CCRect const& rect, cocos2d::ccColor4F const& border) {
    if (!g_drawNode) return;
    cocos2d::CCPoint vertices[4] = {
        {rect.getMinX(), rect.getMinY()},
        {rect.getMinX(), rect.getMaxY()},
        {rect.getMaxX(), rect.getMaxY()},
        {rect.getMaxX(), rect.getMinY()},
    };
    g_drawNode->drawPolygon(vertices, 4, {0.f, 0.f, 0.f, 0.f}, 0.25f, border);
}

void clearDrawing() {
    if (g_drawNode) {
        g_drawNode->clear();
    }
}

void drawLine(const cocos2d::CCPoint& from, const cocos2d::CCPoint& to, float radius, const cocos2d::ccColor4F& color) {
    if (g_drawNode) {
        g_drawNode->drawSegment(from, to, radius, color);
    }
}

void drawCross(const cocos2d::CCPoint& pos, float size, const cocos2d::ccColor4F& color) {
    if (g_drawNode) {
        g_drawNode->drawSegment({pos.x - size, pos.y - size}, {pos.x + size, pos.y + size}, 1.2f, color);
        g_drawNode->drawSegment({pos.x - size, pos.y + size}, {pos.x + size, pos.y - size}, 1.2f, color);
    }
}


bool stepHeadless(PlayLayer* layer, PlayerObject* player, float dtSeconds, bool noCollisions) {
    if (!layer || !player || !(dtSeconds > 0.0f)) return false;

    auto& state = layer->m_gameState;
    const float warp = state.m_timeWarp;
    const double dt = static_cast<double>(dtSeconds);

    state.m_totalTime += dt;
    if (warp > 0.0f) state.m_bestTime += dt / static_cast<double>(warp);
    ++state.m_currentProgress;
    state.m_positionHistoryTime += static_cast<unsigned int>(std::llround(std::max(0.0f, warp) * 1000.0f));
    state.m_stepCommandIndex += 1;
    player->m_totalTime += dt;

    if (const float speed = state.m_timeModRelated; speed != 0.0f) {
        state.m_timeModRelated = 0.0f;
        state.m_timeModRelated2 = false;
        player->updateTimeMod(speed, true);
    }

    if (player->m_touchingRings) player->resetTouchedRings(false);
    clearCollisionLogs(player);

    if (g_simDead || player->m_isDead) return false;

    if (player->m_shipStreak) {
        const int streakType = static_cast<int>(player->m_shipStreakType);
        if (streakType < 2 || streakType > 6) {
            player->m_shipStreakType = static_cast<ShipStreak>(2);
        }
    }

    player->m_playEffects = false;
    player->update(dtSeconds);

    if (!noCollisions && layer->checkCollisions(player, dtSeconds, false) == 1) {
        g_simDead = true;
        player->m_isDead = true;
    }

    player->m_unkUnused3 = player->getRotation();
    player->updateRotation(dtSeconds);
    player->m_shipRotation = player->getPosition();

    if (auto* em = layer->m_effectManager) {
        em->postCollisionCheck();
    }

    return !g_simDead && !player->m_isDead;
}

void simulatePath(PlayLayer* layer, PlayerObject* simPlayer, PlayerObject* sourcePlayer,
                  bool isJumpInput, bool isPlayer2 = false) {
    if (!layer || !simPlayer || !sourcePlayer || !g_drawNode) return;

    simPlayer->copyAttributes(sourcePlayer);
    copyPlayerState(sourcePlayer, simPlayer);

    simPlayer->m_playEffects = false;
    simPlayer->m_hasNoEffects = true;
    simPlayer->m_maybeReducedEffects = false;

    simPlayer->m_gravityMod = sourcePlayer->m_gravityMod;
    simPlayer->m_isSideways = sourcePlayer->m_isSideways;

    simPlayer->m_isDashing = sourcePlayer->m_isDashing;
    simPlayer->m_dashX = sourcePlayer->m_dashX;
    simPlayer->m_dashY = sourcePlayer->m_dashY;
    simPlayer->m_dashAngle = sourcePlayer->m_dashAngle;
    simPlayer->m_isOnGround = sourcePlayer->m_isOnGround;

    cocos2d::CCPoint spiderFrom = simPlayer->getPosition();
    cocos2d::CCPoint spiderTo = spiderFrom;
    bool spiderJumped = false;
    if (isJumpInput) {
        if (sourcePlayer->m_isSpider) {
            if (sourcePlayer->m_isOnGround && !sourcePlayer->m_isDashing) {
                simPlayer->spiderTestJump(false);
                spiderTo = simPlayer->getPosition();
                spiderJumped = spiderFrom != spiderTo;
            } else {
                simPlayer->pushButton(PlayerButton::Jump);
            }
        } else {
            simPlayer->pushButton(PlayerButton::Jump);
        }
    } else {
        simPlayer->releaseButton(PlayerButton::Jump);
        simPlayer->m_jumpBuffered = false;
    }

    simPlayer->setVisible(false);
    g_simDead = false;
    g_simHasBorders = false;
    g_simMinPortalY = 0.0f;
    g_simMaxPortalY = 0.0f;
    {
        struct BypassScope {
            bool prev;
            BypassScope() : prev(g_bypassPortalOverride) { g_bypassPortalOverride = true; }
            ~BypassScope() { g_bypassPortalOverride = prev; }
        } scope;
        const float curMin = layer->getMinPortalY();
        const float curMax = layer->getMaxPortalY();
        const float curY = sourcePlayer->getPosition().y;
        const bool isFree = layer->m_gameState.m_isFreeMode;
        if (!isFree && curMax > curMin && curY >= curMin && curY <= curMax) {
            g_simHasBorders = true;
            g_simMinPortalY = curMin;
            g_simMaxPortalY = curMax;
        }
    }
    g_simActivatedPortals.clear();

    auto* engine = ReplayEngine::get();
    int iterations = std::max(1, engine ? engine->pathLength : g_settings.iterations);
    int stepMultiplier = std::max(1, g_settings.stepMultiplier);
    int effectiveIterations = std::max(1, iterations / stepMultiplier);

    cocos2d::ccColor4F lineColor = isJumpInput ? g_settings.jumpColor : g_settings.normalColor;
    if (isPlayer2) {
        lineColor = isJumpInput
            ? cocos2d::ccColor4F{1.0f, 0.0f, 0.0f, 1.0f}
            : cocos2d::ccColor4F{0.0f, 1.0f, 0.0f, 1.0f};
    }

    if (spiderJumped) {
        g_drawNode->drawSegment(spiderFrom, simPlayer->getPosition(), 1.5f, lineColor);
    }

    float effectiveDt = tickDelta(layer) * static_cast<float>(stepMultiplier);
    cocos2d::CCPoint startPos = simPlayer->getPosition();

    for (int i = 0; i < effectiveIterations; ++i) {
        cocos2d::CCPoint currentPos = simPlayer->getPosition();
        if (simPlayer->m_touchingRings) simPlayer->resetTouchedRings(false);
        clearCollisionLogs(simPlayer);

        if (g_simDead) break;

        if (simPlayer->m_shipStreak) {
            const int streakType = static_cast<int>(simPlayer->m_shipStreakType);
            if (streakType < 2 || streakType > 6) {
                simPlayer->m_shipStreakType = static_cast<ShipStreak>(2);
            }
        }

        simPlayer->update(effectiveDt);

        if (!g_settings.noCollisions && layer->checkCollisions(simPlayer, effectiveDt, false) == 1) {
            g_simDead = true;
        }

        simPlayer->m_unkUnused3 = simPlayer->getRotation();
        simPlayer->updateRotation(effectiveDt);
        simPlayer->m_shipRotation = simPlayer->getPosition();

        g_drawNode->drawSegment(currentPos, simPlayer->getPosition(), 1.5f, lineColor);
    }

    static int s_branchLogCounter = 0;
    if (++s_branchLogCounter % 181 == 1) {
        skkbot2::log::info(
            "[TRAJ] branch p2={} jump={} start=({:.1f},{:.1f}) end=({:.1f},{:.1f}) "
            "dt={:.4f} steps={} dead={} dart={} ship={} spider={} onG={} spJmp={} "
            "spFromY={:.1f} spToY={:.1f} vy={:.2f} gravityMod={:.2f} upsideDown={}",
            isPlayer2, isJumpInput, startPos.x, startPos.y,
            simPlayer->getPosition().x, simPlayer->getPosition().y,
            effectiveDt, effectiveIterations, g_simDead,
            simPlayer->m_isDart, simPlayer->m_isShip, simPlayer->m_isSpider,
            sourcePlayer->m_isOnGround, spiderJumped, spiderFrom.y, spiderTo.y,
            simPlayer->m_yVelocity, simPlayer->m_gravityMod, simPlayer->m_isUpsideDown);
    }

    cocos2d::ccColor4F border = g_settings.hitboxColor;
    cocos2d::ccColor4F inner = g_settings.hitboxInnerColor;
    if (isPlayer2) {
        border.a *= 0.65f;
        inner.a *= 0.65f;
    }
    renderHitboxOutline(simPlayer->getObjectRect(), border);
    renderHitboxOutline(simPlayer->getObjectRect(0.25f, 0.25f), inner);
}

struct SimScope {
    bool previousEngineFlag = false;

    SimScope() {
        if (auto* engine = ReplayEngine::get()) {
            previousEngineFlag = engine->simulatingPath;
            engine->simulatingPath = true;
        }
        g_simulating = true;
    }

    ~SimScope() {
        g_simulating = false;
        if (auto* engine = ReplayEngine::get()) {
            engine->simulatingPath = previousEngineFlag;
        }
    }

    SimScope(SimScope const&) = delete;
    SimScope& operator=(SimScope const&) = delete;
};

void syncSimHooks(bool on);

void runSimulation(PlayLayer* layer) {
    if (!g_drawNode) return;

    auto* engine = ReplayEngine::get();
    bool const enabled = engine ? engine->showTrajectory : g_settings.enabled;
    skk::trajectory::syncSimHooks(enabled);
    bool const suppressed = !enabled
        || !layer
        || skkbot2::render::Renderer::get().isRecording()
        || !layer->m_started
        || layer->m_hasCompletedLevel
        || layer->m_levelEndAnimationStarted
        || !layer->m_player1
        || layer->m_player1->m_isDead;

    if (suppressed) {
        g_drawNode->clear();
        static int prevEnabled = -1;
        static int supLogged = 0;
        if ((int)enabled != prevEnabled) {
            prevEnabled = enabled;
            supLogged = 0;
            skkbot2::log::info("[TRAJ] enabled -> {} (layer={} started={})",
                enabled ? "true" : "false", layer != nullptr,
                layer ? layer->m_started : false);
        }
        if (enabled && supLogged < 10) {
            supLogged++;
            skkbot2::log::info(
                "[TRAJ] suppressed #{}: layer={} recording={} "
                "started={} completed={} endAnim={} p1={} dead={}",
                supLogged, layer != nullptr,
                skkbot2::render::Renderer::get().isRecording(),
                layer ? layer->m_started : false,
                layer ? layer->m_hasCompletedLevel : false,
                layer ? layer->m_levelEndAnimationStarted : false,
                layer ? (layer->m_player1 != nullptr) : false,
                layer && layer->m_player1 ? layer->m_player1->m_isDead : false);
        }
        return;
    }

    if (layer->m_isPaused) {
        return;
    }

    if (!g_dummyJump || !g_dummyNormal || !g_drawNode) {
        initForLayer(layer);
        if (!g_dummyJump || !g_dummyNormal || !g_drawNode) return;
    }

    if (auto* engine = ReplayEngine::get()) {
        g_settings.tps = static_cast<float>(engine->runtimeTickRate());
    }

    g_drawNode->clear();

    static int s_logCounter = 0;
    if (++s_logCounter % 180 == 1 && layer->m_player1) {
        skkbot2::log::info("[TRAJ] sim pos=({:.1f}, {:.1f}) yVel={:.2f} dart={} ship={} iter={}",
            layer->m_player1->m_position.x, layer->m_player1->m_position.y,
            layer->m_player1->m_yVelocity,
            layer->m_player1->m_isDart, layer->m_player1->m_isShip,
            engine ? engine->pathLength : g_settings.iterations);
    }

    SimScope scope;

    simulatePath(layer, g_dummyJump, layer->m_player1, true, false);
    simulatePath(layer, g_dummyNormal, layer->m_player1, false, false);

    if (layer->m_gameState.m_isDualMode && layer->m_player2) {
        simulatePath(layer, g_dummyJump, layer->m_player2, true, true);
        simulatePath(layer, g_dummyNormal, layer->m_player2, false, true);
    }
}

void reset() {
    if (g_drawNode) {
        g_drawNode->removeFromParentAndCleanup(true);
        g_drawNode = nullptr;
    }
    if (g_dummyJump) {
        g_dummyJump->removeFromParentAndCleanup(true);
        g_dummyJump = nullptr;
    }
    if (g_dummyNormal) {
        g_dummyNormal->removeFromParentAndCleanup(true);
        g_dummyNormal = nullptr;
    }
    g_simulating = false;
    g_simDead = false;
    g_dtStep = 1.0f / 240.0f;
    g_dtStepValid = false;
}

static std::vector<geode::Hook*> s_simHooks;
static int s_simHooksState = -1;
static int s_externalSimRefs = 0;
static bool s_trajectoryHooksWanted = false;

void registerSimHooks(auto& self, std::initializer_list<std::string_view> keepEnabled = {}) {
    for (auto& [name, h] : self.m_hooks) {
        if (!h) continue;
        bool keep = false;
        for (auto k : keepEnabled) {
            if (name == k) { keep = true; break; }
        }
        if (keep) continue;
        h->setAutoEnable(false);
        s_simHooks.push_back(h.get());
    }
}

static void applySimHooksState() {
    const bool on = s_trajectoryHooksWanted || s_externalSimRefs > 0;
    if (s_simHooksState == static_cast<int>(on)) return;
    s_simHooksState = static_cast<int>(on);
    for (auto* h : s_simHooks) {
        if (!h) continue;
        if (on && !h->isEnabled()) (void)h->enable();
        else if (!on && h->isEnabled()) (void)h->disable();
    }
}

void syncSimHooks(bool on) {
    s_trajectoryHooksWanted = on;
    applySimHooksState();
}

void retainSimHooks() {
    ++s_externalSimRefs;
    applySimHooksState();
}

void releaseSimHooks() {
    if (s_externalSimRefs > 0) --s_externalSimRefs;
    applySimHooksState();
}

ExternalSimScope::ExternalSimScope(bool fullPhysics) {
    if (auto* engine = ReplayEngine::get()) {
        previousEngineFlag = engine->simulatingPath;
        engine->simulatingPath = true;
    }
    previousSimulating = g_simulating;
    previousFullPhysics = g_simFullPhysics;
    g_simulating = true;
    g_simFullPhysics = fullPhysics;
    retainSimHooks();
}

ExternalSimScope::~ExternalSimScope() {
    releaseSimHooks();
    g_simulating = previousSimulating;
    g_simFullPhysics = previousFullPhysics;
    if (auto* engine = ReplayEngine::get()) {
        engine->simulatingPath = previousEngineFlag;
    }
}

}


class $modify(SkkTrajectoryPlayLayer, PlayLayer) {
    struct Fields {
        ~Fields() {
            skk::trajectory::reset();
        }
    };

    static void onModify(auto& self) {
        (void) self.setHookPriority("PlayLayer::destroyPlayer", -50);
        skk::trajectory::registerSimHooks(self, {"PlayLayer::init", "PlayLayer::resetLevel"});
    }

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        skk::trajectory::initForLayer(this);

        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (!skk::trajectory::hasDrawNode() || !skk::trajectory::g_dummyJump || !skk::trajectory::g_dummyNormal) {
            skk::trajectory::initForLayer(this);
        }
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (skk::trajectory::isSimulating()) {
            if (player != this->m_player1 && player != this->m_player2) {
                skk::trajectory::setSimDead(true);
                if (player) player->m_isDead = true;
                return;
            }
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void playEndAnimationToPos(cocos2d::CCPoint position) {
        if (skk::trajectory::g_simulating) return;
        PlayLayer::playEndAnimationToPos(position);
    }
};

class $modify(SkkTrajectoryBaseGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        skk::trajectory::registerSimHooks(self, {"GJBaseGameLayer::collisionCheckObjects"});
    }

    float getMaxPortalY() {
        if (skk::trajectory::isSimulating() && !skk::trajectory::g_inSpiderRay && !skk::trajectory::g_bypassPortalOverride) {
            return skk::trajectory::g_simHasBorders ? skk::trajectory::g_simMaxPortalY : 100000000.f;
        }
        return GJBaseGameLayer::getMaxPortalY();
    }

    float getMinPortalY() {
        if (skk::trajectory::isSimulating() && !skk::trajectory::g_inSpiderRay && !skk::trajectory::g_bypassPortalOverride) {
            return skk::trajectory::g_simHasBorders ? skk::trajectory::g_simMinPortalY : -100000000.f;
        }
        return GJBaseGameLayer::getMinPortalY();
    }

    void checkCameraLimitAfterTeleport(PlayerObject* player, float yOffset) {
        if (skk::trajectory::g_simulating) return;
        GJBaseGameLayer::checkCameraLimitAfterTeleport(player, yOffset);
    }

    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (skk::trajectory::g_simulating) return;
        GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }

    bool canBeActivatedByPlayer(PlayerObject* player, EffectGameObject* object) {
        if (skk::trajectory::g_simulating) {
            if (!skk::trajectory::g_simFullPhysics) return false;
            auto* pl = PlayLayer::get();
            if (pl && (player == pl->m_player1 || player == pl->m_player2)) return false;
            return GJBaseGameLayer::canBeActivatedByPlayer(player, object);
        }
        return GJBaseGameLayer::canBeActivatedByPlayer(player, object);
    }

    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects,
                               int objectCount, float dt) {
        if (!skk::trajectory::g_simulating) {
            if (objects == &m_calcNonEffectObjects && objectCount > 0 && skk::phys::nearMoversEnabled()) {
                objects = skk::phys::filterNearMovers(player, objects, objectCount, dt);
                objectCount = static_cast<int>(objects->size());
            }
            GJBaseGameLayer::collisionCheckObjects(player, objects, objectCount, dt);
            return;
        }

        if (skk::trajectory::g_settings.noCollisions) return;
        if (!player || !objects || objectCount <= 0) return;

        if (skk::trajectory::g_simFullPhysics) {
            auto* pl = PlayLayer::get();
            if (pl && (player == pl->m_player1 || player == pl->m_player2)) return;
            GJBaseGameLayer::collisionCheckObjects(player, objects, objectCount, dt);
            return;
        }

        auto tryApplySimPortal = [this, player](GameObject* obj, GameObjectType type) {
            auto& seen = skk::trajectory::g_simActivatedPortals;
            if (std::find(seen.begin(), seen.end(), obj) != seen.end()) return;

            auto applyPortalBorders = [this](GameObject* obj, GameObjectType type) {
                auto* portal = static_cast<EffectGameObject*>(obj);
                if (portal->m_cameraIsFreeMode) {
                    skk::trajectory::g_simHasBorders = false;
                    return;
                }
                float const height = this->getGroundHeightForMode(static_cast<int>(type));
                float bottom = obj->getStartPos().y - height * 0.5f;
                if (!portal->m_cameraDisableGridSnap) {
                    bottom = std::floor(bottom / 30.0f) * 30.0f;
                }
                skk::trajectory::g_simHasBorders = true;
                skk::trajectory::g_simMinPortalY = std::max(bottom, 90.0f);
                skk::trajectory::g_simMaxPortalY = skk::trajectory::g_simMinPortalY + height;
            };

            bool handled = true;
            switch (type) {
                case GameObjectType::CubePortal:
                    player->switchedToMode(GameObjectType::CubePortal);
                    skk::trajectory::g_simHasBorders = false;
                    break;
                case GameObjectType::ShipPortal:
                    player->toggleFlyMode(true, true);
                    applyPortalBorders(obj, type);
                    break;
                case GameObjectType::BallPortal:
                    player->toggleRollMode(true, true);
                    applyPortalBorders(obj, type);
                    break;
                case GameObjectType::UfoPortal:
                    player->toggleBirdMode(true, true);
                    applyPortalBorders(obj, type);
                    break;
                case GameObjectType::WavePortal:
                    if (!m_isPlatformer) {
                        player->toggleDartMode(true, true);
                        applyPortalBorders(obj, type);
                    }
                    break;
                case GameObjectType::RobotPortal:
                    player->toggleRobotMode(true, true);
                    skk::trajectory::g_simHasBorders = false;
                    break;
                case GameObjectType::SpiderPortal:
                    player->toggleSpiderMode(true, true);
                    applyPortalBorders(obj, type);
                    break;
                case GameObjectType::SwingPortal:
                    if (!m_isPlatformer) {
                        player->toggleSwingMode(true, true);
                        applyPortalBorders(obj, type);
                    }
                    break;
                case GameObjectType::InverseGravityPortal:
                    player->flipGravity(true, true);
                    break;
                case GameObjectType::NormalGravityPortal:
                    player->flipGravity(false, true);
                    break;
                case GameObjectType::GravityTogglePortal:
                    player->flipGravity(!player->m_isUpsideDown, true);
                    break;
                case GameObjectType::RegularSizePortal:
                    player->togglePlayerScale(false, true);
                    break;
                case GameObjectType::MiniSizePortal:
                    player->togglePlayerScale(true, true);
                    break;
                case GameObjectType::YellowJumpPad:
                case GameObjectType::PinkJumpPad:
                case GameObjectType::RedJumpPad:
                case GameObjectType::SpiderPad: {
                    float const bumpMod = this->getBumpMod(player, static_cast<int>(type));
                    player->bumpPlayer(bumpMod, static_cast<int>(type), true, obj);
                    break;
                }
                case GameObjectType::GravityPad: {
                    auto* eobj = static_cast<EffectGameObject*>(obj);
                    bool const flip = player->m_isSideways ? !eobj->isFacingLeft() : !eobj->isFacingDown();
                    if (player->m_isUpsideDown != flip) {
                        player->propellPlayer(0.8f, true, 10);
                        player->flipGravity(flip, true);
                        player->m_ringJumpedSincePress = true;
                    } else {
                        handled = false;
                    }
                    break;
                }
                case GameObjectType::Modifier: {
                    float spd = 0.0f;
                    switch (obj->m_objectID) {
                        case 200: spd = 0.7f; break;
                        case 201: spd = 0.9f; break;
                        case 202: spd = 1.1f; break;
                        case 203: spd = 1.3f; break;
                        case 1334: spd = 1.6f; break;
                        default: handled = false; break;
                    }
                    if (handled && spd > 0.0f) {
                        player->updateTimeMod(spd, true);
                    }
                    break;
                }
                case GameObjectType::TeleportPortal: {
                    if (obj->m_objectID != 747) { handled = false; break; }
                    auto* tp = static_cast<TeleportPortalObject*>(obj);
                    if (!tp->m_orangePortal) { handled = false; break; }

                    cocos2d::CCPoint const portalStart = tp->m_orangePortal->getStartPos();
                    cocos2d::CCPoint const objectStart = tp->getStartPos();
                    float const yOffset = portalStart.y - objectStart.y;

                    cocos2d::CCPoint const playerPos = player->getPosition();
                    cocos2d::CCPoint targetPos = { playerPos.x, tp->getRealPosition().y + yOffset };

                    if (tp->m_saveOffset) {
                        cocos2d::CCPoint const objectReal = tp->getRealPosition();
                        targetPos.x += objectReal.x - playerPos.x;
                        targetPos.y += objectReal.y - playerPos.y;
                    }
                    if (tp->m_ignoreX) targetPos.x = playerPos.x;
                    if (tp->m_ignoreY) targetPos.y = playerPos.y;

                    player->m_wasTeleported = true;
                    player->m_fallStartY = 0.0f;
                    player->setPosition(targetPos);
                    player->m_position = targetPos;

                    if (tp->m_gravityMode == 1) player->flipGravity(false, true);
                    else if (tp->m_gravityMode == 2) player->flipGravity(true, true);
                    else if (tp->m_gravityMode == 3) player->flipGravity(!player->m_isUpsideDown, true);
                    break;
                }
                default:
                    handled = false;
                    break;
            }

            if (handled) {
                seen.push_back(obj);
                static uint64_t s_portalLog = 0;
                if (++s_portalLog % 60 == 1) {
                    skkbot2::log::info(
                        "[TRAJ] portal type={} id={} pos=({:.1f},{:.1f}) spd={:.2f} "
                        "dart={} ship={} spider={} upsideDown={} scale={:.2f}",
                        static_cast<int>(type), obj->m_objectID,
                        obj->getPosition().x, obj->getPosition().y,
                        player->m_playerSpeed, player->m_isDart,
                        player->m_isShip, player->m_isSpider,
                        player->m_isUpsideDown, player->m_vehicleSize);
                }
            }
        };

        auto isSimPortalType = [](GameObjectType t) -> bool {
            switch (t) {
                case GameObjectType::CubePortal:
                case GameObjectType::ShipPortal:
                case GameObjectType::BallPortal:
                case GameObjectType::UfoPortal:
                case GameObjectType::WavePortal:
                case GameObjectType::RobotPortal:
                case GameObjectType::SpiderPortal:
                case GameObjectType::SwingPortal:
                case GameObjectType::InverseGravityPortal:
                case GameObjectType::NormalGravityPortal:
                case GameObjectType::GravityTogglePortal:
                case GameObjectType::RegularSizePortal:
                case GameObjectType::MiniSizePortal:
                case GameObjectType::YellowJumpPad:
                case GameObjectType::PinkJumpPad:
                case GameObjectType::RedJumpPad:
                case GameObjectType::GravityPad:
                case GameObjectType::SpiderPad:
                case GameObjectType::Modifier:
                case GameObjectType::TeleportPortal:
                    return true;
                default:
                    return false;
            }
        };

        auto* pl = PlayLayer::get();
        const bool isDummy = !pl || (player != pl->m_player1 && player != pl->m_player2);
        const cocos2d::CCRect playerRect = player->getObjectRect();
        static thread_local std::vector<GameObject*> filtered;
        filtered.clear();
        filtered.reserve(static_cast<size_t>(std::max(0, objectCount)));

        for (int i = 0; i < objectCount; ++i) {
            GameObject* object = objects->at(i);
            if (!object || object->m_isGroupDisabled || object->m_isDisabled || object == m_anticheatSpike) {
                continue;
            }

            const auto type = object->m_objectType;
            if (type == GameObjectType::Solid || type == GameObjectType::Breakable ||
                type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard ||
                type == GameObjectType::Slope) {
                filtered.push_back(object);
            } else if (isDummy && !object->m_isNoTouch && isSimPortalType(type) &&
                       canTouchObject(object) &&
                       playerRect.intersectsRect(object->getObjectRect())) {
                tryApplySimPortal(object, type);
            }
        }

        GJBaseGameLayer::collisionCheckObjects(player, &filtered, static_cast<int>(filtered.size()), dt);
    }

    void flipGravity(PlayerObject* object, bool flip, bool noEffects) {
        if (skk::trajectory::g_simulating) {
            auto* pl = PlayLayer::get();
            if (pl && object && object != pl->m_player1 && object != pl->m_player2) {
                object->flipGravity(flip, true);
            }
            return;
        }
        GJBaseGameLayer::flipGravity(object, flip, noEffects);
    }

    void playerTouchedRing(PlayerObject* player, RingObject* object) {
        if (skk::trajectory::g_simulating) {
            auto* pl = PlayLayer::get();
            if (pl && player != pl->m_player1 && player != pl->m_player2) {
                if (skk::trajectory::g_simFullPhysics) {
                    GJBaseGameLayer::playerTouchedRing(player, object);
                }
            }
            return;
        }
        GJBaseGameLayer::playerTouchedRing(player, object);
    }

    void destroyObject(GameObject* object) {
        if (skk::trajectory::g_simulating) return;
        GJBaseGameLayer::destroyObject(object);
    }
};

class $modify(SkkTrajectoryPlayerObject, PlayerObject) {
    static void onModify(auto& self) {
        skk::trajectory::registerSimHooks(self, {"PlayerObject::update"});
    }

    void update(float dt) {
        PlayerObject::update(dt);

        if (skk::trajectory::g_simulating) return;

        auto* pl = PlayLayer::get();
        if (!pl || (this != pl->m_player1 && this != pl->m_player2)) return;

        if (dt > 0.0f) {
            skk::trajectory::g_dtStep = dt;
            skk::trajectory::g_dtStepValid = true;
        }
    }

    void stopDashing() {
        if (!skk::trajectory::g_simulating) return PlayerObject::stopDashing();

        bool orig = m_playEffects;
        m_playEffects = false;
        PlayerObject::stopDashing();
        m_playEffects = orig;
    }

    void playSpiderDashEffect(cocos2d::CCPoint from, cocos2d::CCPoint to) {
        if (skk::trajectory::g_simulating) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }

    void spiderTestJump(bool dynamic) {
        if (!skk::trajectory::g_simulating) {
            PlayerObject::spiderTestJump(dynamic);
            return;
        }
        struct SpiderRayScope {
            bool prev;
            SpiderRayScope() : prev(skk::trajectory::g_inSpiderRay) { skk::trajectory::g_inSpiderRay = true; }
            ~SpiderRayScope() { skk::trajectory::g_inSpiderRay = prev; }
        } rayScope;
        PlayerObject::spiderTestJump(dynamic);
    }

    void ringJump(RingObject* object, bool skipCheck) {
        if (skk::trajectory::g_simulating) {
            auto* pl = PlayLayer::get();
            if (pl && this != pl->m_player1 && this != pl->m_player2) {
                if (skk::trajectory::g_simFullPhysics) {
                    PlayerObject::ringJump(object, skipCheck);
                }
            }
            return;
        }
        PlayerObject::ringJump(object, skipCheck);
    }

    void incrementJumps() {
        if (skk::trajectory::g_simulating) return;
        PlayerObject::incrementJumps();
    }
};

class $modify(SkkTrajectoryEffectGameObject, EffectGameObject) {
    static void onModify(auto& self) {
        skk::trajectory::registerSimHooks(self);
    }

    void triggerObject(GJBaseGameLayer* layer, int uniqueID, std::vector<int> const* remapKeys) {
        if (skk::trajectory::g_simulating) return;
        EffectGameObject::triggerObject(layer, uniqueID, remapKeys);
    }
};

class $modify(SkkTrajectoryGameObject, GameObject) {
    static void onModify(auto& self) {
        skk::trajectory::registerSimHooks(self);
    }

    void playShineEffect() {
        if (skk::trajectory::g_simulating) return;
        GameObject::playShineEffect();
    }
};

class $modify(SkkTrajectoryHardStreak, HardStreak) {
    static void onModify(auto& self) {
        skk::trajectory::registerSimHooks(self);
    }

    void addPoint(cocos2d::CCPoint point) {
        if (skk::trajectory::g_simulating) return;
        HardStreak::addPoint(point);
    }
};

