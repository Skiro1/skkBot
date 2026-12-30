#pragma once


#include <functional>

namespace geode { class Hook; }
namespace cocos2d { class CCNode; }

namespace skkbot2 {
namespace render {
namespace reshade {

enum class Fx : int {
    Cas = 0,
    Bloom,
    ColorGrade,
    Vignette,
    FilmGrain,
    ChromaticAberration,
    Grayscale,
    Pixelate,
    Invert,
    Flip,
    Dithering,
    Vhs,
    Crt,
    Sepia,
    Posterize,
    Halftone,
    Neon,
    GodRays,
    LensFlare,
    Aurora,
    Sunset,
    FakeHdr,
    Butter,
    Raindrop,
    Fog,
    DustFilm,
    Polaroid,
    Wobble,
    MotionBlur,
    RadialBlur,
    DepthFocus,
    Parallax,
    Ascii,
    SplitScreen,
    CinematicLut,
    Halation,
    AnamorphicStreak,
    Caustics,
    SpeedLines,
    MatrixRain,
    Cartoon,
    Count
};

constexpr int kFxCount = static_cast<int>(Fx::Count);

enum class Group : int {
    Stylize = 0,
    Retro,
    Blur,
    Distort,
    Film,
    Light,
    Count
};

constexpr int kGroupCount = static_cast<int>(Group::Count);

struct GroupMeta {
    const char* title;
    int count;
    Fx fx[12];
};

const GroupMeta& groupMeta(Group g);

bool isGroupedFx(Fx fx);

struct FxState {
    bool on = false;
    int mode = 0;
    float p[4] = {0.f, 0.f, 0.f, 0.f};
};

struct GroupState {
    bool on = false;
    int mode = 0;
};

enum class Profile : int {
    Custom = 0,
    Natural,
    Cyberpunk,
    Retro,
    Cinema,
    Dreamscape,
    Comic,
    Noir,
    Arcade,
    Ethereal,
    Glitch,
    Rtx,
    Nostalgic,
    DeepWater,
    Sunset,
    Synthwave,
    Anime,
    Liminal,
    Matrix,
    Showcase,
    Showcase4k,
    Count
};

constexpr int kProfileCount = static_cast<int>(Profile::Count);

const char* profileName(Profile p);
const char* profileDesc(Profile p);

void applyProfile(Profile p);

struct Config {
    int profile = 0;
    bool enabled = false;
    bool applyVideo = true;
    bool applyLive = true;
    bool globalScene = false;
    bool excludePlayer = false;
    float strength = 1.0f;
    bool compare = false;
    float comparePos = 0.5f;
    int compareShape = 0;
    float compareAngle = 0.0f;
    int aa = 0;
    FxState fx[kFxCount];
    GroupState group[kGroupCount];
};

struct ParamMeta {
    const char* label;
    float min;
    float max;
    float step;
    float def;
    const char* suffix;
};

struct FxMeta {
    const char* title;
    const char* category;
    int nParams;
    ParamMeta params[4];
    const char* modeLabel;
    int nModes;
    const char* modes[6];
};

const FxMeta& fxMeta(Fx fx);

Config& config();

void loadSettings();
void saveSettings();
void resetDefaults();

bool saveUserPreset();
bool loadUserPreset();

bool anyVideoEffect(const Config& c);
bool anyLiveEffect(const Config& c);

bool processVideo(unsigned inputTex, unsigned presentTex, unsigned presentFbo,
                  unsigned w, unsigned h, double timeSeconds,
                  unsigned fullSceneTex = 0);

int hidePlayers();
void restorePlayers(int mask);

bool excludeCaptureIntercept(cocos2d::CCNode* node);

void registerLiveLayerHook(geode::Hook* hook);
void registerLiveSceneHook(geode::Hook* hook);
void syncLiveHooks();

bool ensureAuxTarget(unsigned w, unsigned h, unsigned* outFbo, unsigned* outTex);

void beginVideoSceneCapture();
void endVideoSceneCapture();
bool videoSceneCaptureActive();

bool shouldWrapLive();
bool shouldWrapScene();
void renderLive(const std::function<void()>& visitNext);

void resetResources();

}
}
}
