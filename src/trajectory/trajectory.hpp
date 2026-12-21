#pragma once

#include <Geode/cocos/include/ccTypes.h>
#include <Geode/Geode.hpp>

class PlayerObject;
class PlayLayer;

namespace skk::trajectory {

struct Settings {
    bool enabled = false;
    bool performance = true;
    bool noCollisions = false;
    int iterations = 150;
    int stepMultiplier = 1;
    float tps = 240.0f;
    cocos2d::ccColor4F jumpColor = {0.91f, 0.00f, 1.00f, 1.00f};
    cocos2d::ccColor4F normalColor = {0.00f, 1.00f, 1.00f, 1.00f};
    cocos2d::ccColor4F hitboxColor = {1.00f, 0.00f, 0.00f, 1.00f};
    cocos2d::ccColor4F hitboxInnerColor = {0.00f, 0.25f, 1.00f, 1.00f};
};

Settings& settings();
bool isSimulating();
void setSimulating(bool v);
bool isSimDead();
void setSimDead(bool v);

class ExternalSimScope {
public:
    explicit ExternalSimScope(bool fullPhysics = false);
    ~ExternalSimScope();
    ExternalSimScope(ExternalSimScope const&) = delete;
    ExternalSimScope& operator=(ExternalSimScope const&) = delete;

private:
    bool previousEngineFlag = false;
    bool previousSimulating = false;
    bool previousFullPhysics = false;
};

bool isSimFullPhysics();
void setSimFullPhysics(bool v);

void retainSimHooks();
void releaseSimHooks();

void copyPlayerState(PlayerObject* from, PlayerObject* to);
void clearCollisionLogs(PlayerObject* player);
PlayerObject* createVirtualPlayer(PlayLayer* layer);
PlayerObject* getDummyJump();
PlayerObject* getDummyNormal();
float tickDelta(PlayLayer* layer);

bool stepHeadless(PlayLayer* layer, PlayerObject* player, float dtSeconds, bool noCollisions = false);

void clearDrawing();
void drawLine(const cocos2d::CCPoint& from, const cocos2d::CCPoint& to, float radius, const cocos2d::ccColor4F& color);
void drawCross(const cocos2d::CCPoint& pos, float size, const cocos2d::ccColor4F& color);

}
