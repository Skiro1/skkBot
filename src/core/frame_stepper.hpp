#pragma once

#include <Geode/Geode.hpp>

#include <array>
#include <deque>
#include <functional>
#include <unordered_map>
#include <vector>

class PlayLayer;
class CheckpointObject;
class EnhancedGameObject;

struct StepperUsedObjectState {
    EnhancedGameObject* object = nullptr;
    bool activatedByPlayer1 = false;
    bool activatedByPlayer2 = false;
};

struct StepperSnapshot {
    CheckpointObject* checkpoint = nullptr;
    double levelTime = 0.0;
    std::array<bool, 4> p1_holdingButtons{};
    std::array<bool, 4> p2_holdingButtons{};
    double p1_yVelocity = 0.0;
    double p2_yVelocity = 0.0;
    cocos2d::CCPoint p1_pos{0.0f, 0.0f};
    cocos2d::CCPoint p2_pos{0.0f, 0.0f};
    float p1_rot = 0.0f;
    float p2_rot = 0.0f;
    uint64_t fastSrandSeed = 0;
    int randomSeed = 0;
    int replayRandSeed = 0;
    std::unordered_map<int, int> persistentItems;
    std::vector<StepperUsedObjectState> usedObjects;
    cocos2d::CCPoint cameraPos{0.0f, 0.0f};
    float cameraZoom = 1.0f;
    cocos2d::CCPoint objectLayerPos{0.0f, 0.0f};
    float objectLayerScaleX = 1.0f;
    float objectLayerScaleY = 1.0f;
    float objectLayerRot = 0.0f;
};

class FrameStepper {
public:
    static FrameStepper& get() {
        static FrameStepper instance;
        return instance;
    }

    bool isEnabled() const;
    void setEnabled(bool enabled);
    void toggle();

    int getStepCount() const { return m_stepCount; }
    void setStepCount(int count);

    void stepForward(int frames = 0, bool fromMenuButton = false);
    void stepBackward(int frames = 0, bool fromMenuButton = false);

    bool isHoldToStepEnabled() const { return m_holdEnabled; }
    void setHoldToStepEnabled(bool enabled);

    bool isAutoPauseOnDeathEnabled() const { return m_autoPauseOnDeath; }
    void setAutoPauseOnDeathEnabled(bool enabled);
    void updateAutoPause();

    float getHoldDelay() const { return m_holdDelay; }
    void setHoldDelay(float delay);

    int getHoldSpeed() const { return m_holdSpeed; }
    void setHoldSpeed(int speed);

    bool consumeAdvanceStep() { return false; }

    bool updateScheduler(cocos2d::CCScheduler* scheduler, float dt);

    void onResetLevel();
    void onPlayLayerDestroy();

    void setHoldState(bool active, bool forward);
    void setKeyHoldState(bool held, bool forward);
    bool isKeyHeld() const { return m_keyHeld; }

    void setHoldProbe(std::function<bool()> probe);

    bool isStepBackActive() const { return m_isStepBackActive; }
    size_t getHistorySize() const { return m_history.size(); }
    void clearHistory();

private:
    FrameStepper();
    ~FrameStepper();

    void captureCurrentFrameState(PlayLayer* pl);
    bool restorePreviousFrameState(PlayLayer* pl, int stepsBack);
    void dropSnapshot(StepperSnapshot& snap);

    static constexpr size_t kMaxHistory = 100;
    std::deque<StepperSnapshot> m_history;

    int m_stepCount = 1;
    bool m_holdEnabled = true;
    float m_holdDelay = 0.15f;
    int m_holdSpeed = 1;
    bool m_autoPauseOnDeath = false;
    bool m_autoPaused = false;

    bool m_nextFrame = false;
    int m_pendingClick = 0;
    int m_keyTapPending = 0;

    bool m_nextBackFrame = false;
    int m_pendingBackClick = 0;
    int m_keyBackTapPending = 0;
    bool m_isStepBackActive = false;

    bool m_holdActive = false;
    bool m_holdForward = true;
    bool m_keyHeld = false;
    bool m_keyForward = true;
    std::function<bool()> m_holdProbe;
    float m_holdTimer = 0.0f;
    int m_holdTickCounter = 0;
};
