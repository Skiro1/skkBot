#include "reshade.hpp"

#include "reshade_shaders.hpp"
#include "smaa/smaa_shader.hpp"
#include "smaa/smaa_lookup_textures.hpp"
#include "../logger/logger.hpp"

#include <Geode/Geode.hpp>
#include <Geode/cocos/shaders/ccGLStateCache.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

namespace skkbot2 {
namespace render {
namespace reshade {

static std::atomic<bool> g_liveActiveCache{false};

static const FxMeta kMeta[kFxCount] = {
     {"CAS Sharpening", "SHARPEN", 1, {{"Sharpness", 0.f, 1.f, 0.01f, 0.5f, ""}}, nullptr, 0, {}},
     {"Bloom", "SHARPEN", 3,
               {{"Threshold", 0.f, 1.f, 0.01f, 0.55f, ""},
                {"Intensity", 0.f, 3.f, 0.01f, 1.0f, ""},
                {"Radius", 0.f, 10.f, 0.1f, 3.0f, ""}}, nullptr, 0, {}},
     {"Color Grade", "COLOR", 4,
                    {{"Brightness", -1.f, 1.f, 0.01f, 0.f, ""},
                     {"Contrast", -1.f, 1.f, 0.01f, 0.f, ""},
                     {"Saturation", -1.f, 1.f, 0.01f, 0.f, ""},
                     {"Temperature", -0.25f, 0.25f, 0.005f, 0.f, ""}},
                    "LUT preset", 6, {"Vibrant", "Teal & Orange", "Warm Film", "Cool Night", "Pastel", "Neutral"}},
     {"Vignette", "COLOR", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.4f, ""}}, nullptr, 0, {}},
     {"Film Grain", "FILM", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.45f, ""}}, nullptr, 0, {}},
     {"Chromatic Aberration", "LENS", 1,
                            {{"Strength", 0.f, 0.03f, 0.0005f, 0.005f, ""}}, nullptr, 0, {}},
     {"Grayscale", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"Pixelate", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"Invert", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"Flip", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"Dithering", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"VHS", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"CRT", "STYLIZE", 0, {}, nullptr, 0, {}},
     {"Sepia", "COLOR", 1, {{"Strength", 0.f, 1.f, 0.01f, 1.0f, ""}}, nullptr, 0, {}},
     {"Posterize", "STYLIZE", 1, {{"Levels", 2.f, 16.f, 1.f, 6.f, ""}}, nullptr, 0, {}},
     {"Halftone", "STYLIZE", 1, {{"Scale", 10.f, 120.f, 1.f, 45.f, ""}}, nullptr, 0, {}},
     {"Neon", "STYLIZE", 1, {{"Speed", 0.f, 5.f, 0.05f, 1.0f, ""}}, nullptr, 0, {}},
     {"God Rays", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.35f, ""}}, nullptr, 0, {}},
     {"Lens Flare", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.5f, ""}}, nullptr, 0, {}},
     {"Ambient Aurora", "LIGHT", 1, {{"Strength", 0.f, 2.f, 0.01f, 0.75f, ""}}, nullptr, 0, {}},
     {"Sunset", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.75f, ""}}, nullptr, 0, {}},
     {"Fake HDR", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.65f, ""}}, nullptr, 0, {}},
     {"Butter Camera", "LENS", 1, {{"Strength", 0.f, 1.f, 0.01f, 1.0f, ""}}, nullptr, 0, {}},
     {"Raindrop Glass", "LENS", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.8f, ""}}, nullptr, 0, {}},
     {"Fog", "LENS", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.6f, ""}}, nullptr, 0, {}},
     {"Dust Film", "FILM", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.7f, ""}}, nullptr, 0, {}},
     {"Film Polaroid", "FILM", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.85f, ""}}, nullptr, 0, {}},
     {"Camera Wobble", "LENS", 1, {{"Speed", 0.f, 4.f, 0.05f, 1.0f, ""}}, nullptr, 0, {}},
     {"Motion Blur", "LENS", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.5f, ""}}, nullptr, 0, {}},
     {"Radial Blur", "LENS", 1, {{"Strength", 0.f, 0.1f, 0.001f, 0.02f, ""}}, nullptr, 0, {}},
     {"Depth Focus", "LENS", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.5f, ""}}, nullptr, 0, {}},
     {"Parallax", "LENS", 1, {{"Depth", 0.f, 1.f, 0.01f, 0.5f, ""}}, nullptr, 0, {}},
     {"ASCII", "STYLIZE", 1, {{"Scale", 20.f, 1200.f, 1.f, 90.f, ""}}, nullptr, 0, {}},
     {"Split Screen", "LENS", 1, {{"Border", 0.f, 10.f, 0.5f, 1.0f, "px"}},
                    "Layout", 3, {"Horizontal", "Vertical", "Quad 2x2"}},
     {"Cinematic LUT", "COLOR", 1, {{"Strength", 0.f, 1.f, 0.01f, 1.0f, ""}}, nullptr, 0, {}},
     {"Halation", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.45f, ""}}, nullptr, 0, {}},
     {"Anamorphic Streak", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.40f, ""}}, nullptr, 0, {}},
     {"Caustics", "LIGHT", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.65f, ""}}, nullptr, 0, {}},
     {"Speed Lines", "STYLIZE", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.55f, ""}}, nullptr, 0, {}},
     {"Matrix Rain", "STYLIZE", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.85f, ""}}, nullptr, 0, {}},
     {"Cartoon", "STYLIZE", 1, {{"Strength", 0.f, 1.f, 0.01f, 0.70f, ""}}, nullptr, 0, {}},
};

const FxMeta& fxMeta(Fx fx) {
    int i = static_cast<int>(fx);
    if (i < 0 || i >= kFxCount) i = 0;
    return kMeta[i];
}

static const GroupMeta kGroupMeta[kGroupCount] = {
     {"Stylize", 12, {Fx::Grayscale, Fx::Invert, Fx::Flip, Fx::Sepia,
                                 Fx::Posterize, Fx::Halftone, Fx::Neon, Fx::Ascii,
                                 Fx::Butter, Fx::SpeedLines, Fx::MatrixRain,
                                 Fx::Cartoon}},
     {"Retro", 4, {Fx::Vhs, Fx::Crt, Fx::Dithering, Fx::Pixelate}},
     {"Blur", 3, {Fx::MotionBlur, Fx::RadialBlur, Fx::DepthFocus}},
     {"Distort", 4, {Fx::ChromaticAberration, Fx::Wobble, Fx::Raindrop,
                                Fx::Parallax}},
     {"Film", 3, {Fx::FilmGrain, Fx::DustFilm, Fx::Polaroid}},
     {"Light", 5, {Fx::GodRays, Fx::LensFlare, Fx::Aurora, Fx::Sunset,
                            Fx::Caustics}},
};

const GroupMeta& groupMeta(Group g) {
    int i = static_cast<int>(g);
    if (i < 0 || i >= kGroupCount) i = 0;
    return kGroupMeta[i];
}

bool isGroupedFx(Fx fx) {
    for (int g = 0; g < kGroupCount; ++g) {
        for (int m = 0; m < kGroupMeta[g].count; ++m) {
            if (kGroupMeta[g].fx[m] == fx) return true;
        }
    }
    return false;
}

Config& config() {
    static Config c;
    return c;
}

static geode::Hook* g_liveLayerHook = nullptr;
static geode::Hook* g_liveSceneHook = nullptr;

static void setLiveHookEnabled(geode::Hook* hook, bool on) {
    if (!hook) return;
    if (on && !hook->isEnabled()) {
        (void)hook->enable();
    } else if (!on && hook->isEnabled()) {
        (void)hook->disable();
    }
}

void registerLiveLayerHook(geode::Hook* hook) {
    g_liveLayerHook = hook;
    if (g_liveLayerHook) g_liveLayerHook->setAutoEnable(false);
    syncLiveHooks();
}

void registerLiveSceneHook(geode::Hook* hook) {
    g_liveSceneHook = hook;
    if (g_liveSceneHook) g_liveSceneHook->setAutoEnable(false);
    syncLiveHooks();
}

void syncLiveHooks() {
    const Config& c = config();
    const bool live = g_liveActiveCache.load(std::memory_order_relaxed);
    const bool sceneNeeded = c.globalScene || c.excludePlayer;
    setLiveHookEnabled(g_liveLayerHook, live && !c.globalScene);
    setLiveHookEnabled(g_liveSceneHook, live && sceneNeeded);
}

static void resetConfigToDefaults() {
    Config& c = config();
    c = Config{};
    for (int i = 0; i < kFxCount; ++i) {
        const FxMeta& m = kMeta[i];
        for (int k = 0; k < m.nParams && k < 4; ++k) c.fx[i].p[k] = m.params[k].def;
    }
    for (int g = 0; g < kGroupCount; ++g) {
        c.group[g].on = false;
        c.group[g].mode = 0;
    }
}

static std::string fxKey(int i, const std::string& suffix) {
    return std::string("gui_reshade_fx") + std::to_string(i) + "_" + suffix;
}

void loadSettings() {
    resetConfigToDefaults();
    auto* mod = Mod::get();
    Config& c = config();
    c.profile = std::clamp(mod->getSavedValue<int>("gui_reshade_profile", 0),
                           0, kProfileCount - 1);
    c.enabled = mod->getSavedValue<bool>("gui_reshade_enabled", false);
    c.applyVideo = mod->getSavedValue<bool>("gui_reshade_video", true);
    c.applyLive = mod->getSavedValue<bool>("gui_reshade_live", true);
    c.globalScene = mod->getSavedValue<bool>("gui_reshade_globalscene", false);
    c.excludePlayer = mod->getSavedValue<bool>("gui_reshade_excludeplayer", false);
    c.strength = std::clamp(mod->getSavedValue<float>("gui_reshade_strength", 1.0f), 0.0f, 1.0f);
    c.compare = mod->getSavedValue<bool>("gui_reshade_compare", false);
    c.comparePos = std::clamp(mod->getSavedValue<float>("gui_reshade_comparepos", 0.5f), 0.05f, 0.95f);
    c.compareShape = std::clamp(mod->getSavedValue<int>("gui_reshade_compareshape", 0), 0, 3);
    c.compareAngle = std::clamp(mod->getSavedValue<float>("gui_reshade_compareangle", 0.0f), -180.0f, 180.0f);
    c.aa = std::clamp(mod->getSavedValue<int>("gui_reshade_aa", 0), 0, 3);
    for (int i = 0; i < kFxCount; ++i) {
        const FxMeta& m = kMeta[i];
        FxState& s = c.fx[i];
        s.on = mod->getSavedValue<bool>(fxKey(i, "on"), false) &&
               !isGroupedFx(static_cast<Fx>(i));
        s.mode = std::clamp(mod->getSavedValue<int>(fxKey(i, "mode"), 0),
                            0, std::max(0, m.nModes - 1));
        for (int k = 0; k < m.nParams && k < 4; ++k) {
            const ParamMeta& p = m.params[k];
            float v = mod->getSavedValue<float>(fxKey(i, "p" + std::to_string(k)), p.def);
            s.p[k] = std::clamp(v, p.min, p.max);
        }
    }
    for (int g = 0; g < kGroupCount; ++g) {
        GroupState& gs = c.group[g];
        const std::string base = "gui_reshade_group" + std::to_string(g);
        gs.on = mod->getSavedValue<bool>(base + "_on", false);
        gs.mode = std::clamp(mod->getSavedValue<int>(base + "_mode", 0),
                             0, std::max(0, kGroupMeta[g].count - 1));
    }
    g_liveActiveCache.store(anyLiveEffect(c), std::memory_order_relaxed);
    syncLiveHooks();
    skkbot2::Logger::get().info(
        "ReShade: settings loaded enabled={} video={} live={} globalScene={} excludedPlayer={}",
        c.enabled ? 1 : 0, c.applyVideo ? 1 : 0, c.applyLive ? 1 : 0,
        c.globalScene ? 1 : 0, c.excludePlayer ? 1 : 0);
}

void saveSettings() {
    auto* mod = Mod::get();
    const Config& c = config();
    mod->setSavedValue("gui_reshade_profile", c.profile);
    mod->setSavedValue("gui_reshade_enabled", c.enabled);
    mod->setSavedValue("gui_reshade_video", c.applyVideo);
    mod->setSavedValue("gui_reshade_live", c.applyLive);
    mod->setSavedValue("gui_reshade_globalscene", c.globalScene);
    mod->setSavedValue("gui_reshade_excludeplayer", c.excludePlayer);
    mod->setSavedValue("gui_reshade_strength", c.strength);
    mod->setSavedValue("gui_reshade_compare", c.compare);
    mod->setSavedValue("gui_reshade_comparepos", c.comparePos);
    mod->setSavedValue("gui_reshade_compareshape", c.compareShape);
    mod->setSavedValue("gui_reshade_compareangle", c.compareAngle);
    mod->setSavedValue("gui_reshade_aa", c.aa);
    for (int i = 0; i < kFxCount; ++i) {
        const FxMeta& m = kMeta[i];
        const FxState& s = c.fx[i];
        mod->setSavedValue(fxKey(i, "on"), s.on);
        mod->setSavedValue(fxKey(i, "mode"), s.mode);
        for (int k = 0; k < m.nParams && k < 4; ++k) {
            mod->setSavedValue(fxKey(i, "p" + std::to_string(k)), s.p[k]);
        }
    }
    for (int g = 0; g < kGroupCount; ++g) {
        const std::string base = "gui_reshade_group" + std::to_string(g);
        mod->setSavedValue(base + "_on", c.group[g].on);
        mod->setSavedValue(base + "_mode", c.group[g].mode);
    }
    g_liveActiveCache.store(anyLiveEffect(c), std::memory_order_relaxed);
    syncLiveHooks();
}

void resetDefaults() {
    resetConfigToDefaults();
    saveSettings();
}

static std::filesystem::path userPresetPath() {
    return std::filesystem::path(Mod::get()->getSaveDir().native()) / "reshade_preset.json";
}

bool saveUserPreset() {
    const Config& c = config();
    matjson::Value root = matjson::Value::object();
    root["version"] = 2;
    root["aa"] = c.aa;

    matjson::Value fxArr = matjson::Value::array();
    for (int i = 0; i < kFxCount; ++i) {
        const FxState& s = c.fx[i];
        matjson::Value obj = matjson::Value::object();
        obj["on"] = s.on;
        obj["mode"] = s.mode;
        matjson::Value params = matjson::Value::array();
        for (int k = 0; k < 4; ++k) params.push(static_cast<double>(s.p[k]));
        obj["p"] = params;
        fxArr.push(obj);
    }
    root["fx"] = fxArr;

    matjson::Value grpArr = matjson::Value::array();
    for (int g = 0; g < kGroupCount; ++g) {
        const GroupState& gs = c.group[g];
        matjson::Value obj = matjson::Value::object();
        obj["on"] = gs.on;
        obj["mode"] = gs.mode;
        grpArr.push(obj);
    }
    root["group"] = grpArr;

    const auto path = userPresetPath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        skkbot2::Logger::get().warn("ReShade: failed to open preset file for writing");
        return false;
    }
    const std::string dump = root.dump(2);
    out.write(dump.data(), static_cast<std::streamsize>(dump.size()));
    out.close();
    skkbot2::Logger::get().info("ReShade: user preset saved");
    return true;
}

bool loadUserPreset() {
    const auto path = userPresetPath();
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        skkbot2::Logger::get().warn("ReShade: user preset file not found");
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    in.close();
    auto parsed = matjson::parse(text);
    if (!parsed) {
        skkbot2::Logger::get().warn("ReShade: user preset JSON parse failed");
        return false;
    }
    const matjson::Value& root = parsed.unwrap();
    Config& c = config();
    if (root.contains("aa") && root["aa"].isNumber()) {
        c.aa = std::clamp(static_cast<int>(root["aa"].asInt().unwrapOr(0)), 0, 3);
    }
    if (root.contains("fx") && root["fx"].isArray()) {
        const auto arrRes = root["fx"].asArray();
        if (arrRes) {
            const auto& arr = arrRes.unwrap();
            const size_t n = std::min(arr.size(), static_cast<size_t>(kFxCount));
            for (size_t i = 0; i < n; ++i) {
                const matjson::Value& obj = arr[i];
                if (!obj.isObject()) continue;
                const FxMeta& m = kMeta[i];
                FxState& s = c.fx[i];
                s.on = obj["on"].asBool().unwrapOr(false) &&
                       !isGroupedFx(static_cast<Fx>(i));
                s.mode = std::clamp(static_cast<int>(obj["mode"].asInt().unwrapOr(0)),
                                    0, std::max(0, m.nModes - 1));
                if (obj.contains("p") && obj["p"].isArray()) {
                    const auto pRes = obj["p"].asArray();
                    if (pRes) {
                        const auto& pArr = pRes.unwrap();
                        for (int k = 0; k < m.nParams && k < 4 && static_cast<size_t>(k) < pArr.size(); ++k) {
                            const float v = static_cast<float>(pArr[k].asDouble().unwrapOr(m.params[k].def));
                            s.p[k] = std::clamp(v, m.params[k].min, m.params[k].max);
                        }
                    }
                }
            }
        }
    }
    if (root.contains("group") && root["group"].isArray()) {
        const auto arrRes = root["group"].asArray();
        if (arrRes) {
            const auto& arr = arrRes.unwrap();
            const size_t n = std::min(arr.size(), static_cast<size_t>(kGroupCount));
            for (size_t g = 0; g < n; ++g) {
                const matjson::Value& obj = arr[g];
                if (!obj.isObject()) continue;
                GroupState& gs = c.group[g];
                gs.on = obj["on"].asBool().unwrapOr(false);
                gs.mode = std::clamp(static_cast<int>(obj["mode"].asInt().unwrapOr(0)),
                                     0, std::max(0, kGroupMeta[g].count - 1));
            }
        }
    }
    c.enabled = true;
    c.profile = 0;
    saveSettings();
    skkbot2::Logger::get().info("ReShade: user preset loaded");
    return true;
}

static const char* kProfileNames[kProfileCount] = {
    "Custom", "Natural", "Cyberpunk", "Retro", "Cinema", "Dreamscape",
    "Comic", "Noir", "Arcade", "Ethereal", "Glitch", "RTX",
    "Nostalgic", "Deep Water", "Sunset", "Synthwave", "Anime",
    "Liminal", "Matrix", "Showcase", "Showcase 4K"
};

static const char* kProfileDescs[kProfileCount] = {
    "Your own manual tweaks.",
    "Clean ACES-like everyday look: subtle Fake HDR, CAS, soft bloom and SMAA High.",
    "Split-tone neon: teal/orange, Fake HDR, halation, streak, glow and RGB split.",
    "CRT monitor: scanlines, warm film grade, halation, bloom and fine grain.",
    "Filmic grade: Cinematic LUT, Fake HDR, halation, streak, flare, grain and SMAA.",
    "Orton pastel dream: soft bloom, fog, slow aurora curtains and parallax depth.",
    "Comic cel-shading: Sobel ink outlines, punchy color, Fake HDR and vignette.",
    "High-contrast B&W noir: grayscale, Fake HDR, film grain, vignette and SMAA High.",
    "Arcade pixels: pixelate, neon rainbow, vibrant color, glow (AA off).",
    "Dreamy Orton haze: soft bloom, drifting fog, dust film, halation and DoF.",
    "VHS analog glitch: tape noise, stronger RGB split, glow and film grain.",
    "Crisp RTX look: Cinematic LUT, Fake HDR, god rays, streak, CAS and SMAA High.",
    "Warm Polaroid memory: VHS tape, halation, soft fog, fade and vignette.",
    "Underwater mood: animated caustics, teal fog, wave drops and radial blur.",
    "Golden-hour sunset: warm gradient, fog, halation, bloom and SMAA High.",
    "Synthwave: magenta/cyan split-tone, CRT, neon, streak, halation and RGB split.",
    "Crisp anime: SMAA High, CAS, vibrant grade, Fake HDR, butter lift and bloom.",
    "Liminal found-footage: thick fog, VHS, grain, muted warm tint and vignette.",
    "Matrix digital rain: falling green glyphs, CRT scanlines and crisp glow.",
    "Faithful YouTube showcase: SMAA High, light CAS, subtle high-threshold bloom and micro color polish.",
    "Faithful 4K offline showcase: SMAA Ultra, clean CAS, subtle high-threshold bloom and micro color polish."
};

const char* profileName(Profile p) {
    int i = static_cast<int>(p);
    if (i < 0 || i >= kProfileCount) i = 0;
    return kProfileNames[i];
}

const char* profileDesc(Profile p) {
    int i = static_cast<int>(p);
    if (i < 0 || i >= kProfileCount) i = 0;
    return kProfileDescs[i];
}

void applyProfile(Profile p) {
    Config& c = config();
    const int pi = static_cast<int>(p);
    if (p == Profile::Custom || pi <= 0 || pi >= kProfileCount) {
        c.profile = 0;
        saveSettings();
        return;
    }
    for (int i = 0; i < kFxCount; ++i) {
        FxState s;
        const FxMeta& m = kMeta[i];
        for (int k = 0; k < m.nParams && k < 4; ++k) s.p[k] = m.params[k].def;
        c.fx[i] = s;
    }
    for (int g = 0; g < kGroupCount; ++g) c.group[g] = GroupState{};

    auto enableFx = [&](Fx f) -> FxState& {
        FxState& s = c.fx[static_cast<int>(f)];
        if (!isGroupedFx(f)) s.on = true;
        return s;
    };
    auto setFx = [&](Fx f, float p0, float p1 = 0.f, float p2 = 0.f, float p3 = 0.f) -> FxState& {
        FxState& s = enableFx(f);
        s.p[0] = p0; s.p[1] = p1; s.p[2] = p2; s.p[3] = p3;
        return s;
    };
    auto enableGroup = [&](Group g, int mode) -> GroupState& {
        GroupState& gs = c.group[static_cast<int>(g)];
        gs.on = true;
        gs.mode = mode;
        return gs;
    };
    constexpr int kStylizeGrayscale = 0,
                  kStylizeNeon = 6, kStylizeButter = 8,
                  kStylizeMatrixRain = 10, kStylizeCartoon = 11;
    constexpr int kRetroVhs = 0, kRetroCrt = 1, kRetroPixelate = 3;
    constexpr int kBlurRadial = 1, kBlurDepthFocus = 2;
    constexpr int kDistortAberration = 0, kDistortRaindrop = 2, kDistortParallax = 3;
    constexpr int kFilmGrain = 0, kFilmDust = 1, kFilmPolaroid = 2;
    constexpr int kLightGodRays = 0, kLightLensFlare = 1, kLightAurora = 2,
                  kLightSunset = 3, kLightCaustics = 4;

    c.enabled = true;
    c.aa = 1;

    switch (p) {
        case Profile::Natural: {
            c.aa = 2;
            setFx(Fx::Cas, 0.20f);
            setFx(Fx::Bloom, 0.80f, 0.12f, 6.0f);
            setFx(Fx::FakeHdr, 0.10f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.04f, 0.05f, 0.0f);
            cg.mode = 5;
            break;
        }
        case Profile::Cyberpunk: {
            setFx(Fx::Cas, 0.30f);
            setFx(Fx::Bloom, 0.56f, 0.34f, 8.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.10f, 0.16f, -0.03f);
            cg.mode = 1;
            setFx(Fx::FakeHdr, 0.18f);
            setFx(Fx::Halation, 0.28f);
            setFx(Fx::AnamorphicStreak, 0.30f);
            enableGroup(Group::Distort, kDistortAberration);
            setFx(Fx::ChromaticAberration, 0.0028f);
            break;
        }
        case Profile::Retro: {
            setFx(Fx::Cas, 0.18f);
            setFx(Fx::Bloom, 0.64f, 0.24f, 7.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.06f, 0.04f, 0.03f);
            cg.mode = 2;
            enableGroup(Group::Retro, kRetroCrt);
            enableGroup(Group::Film, kFilmGrain);
            setFx(Fx::FilmGrain, 0.18f);
            break;
        }
        case Profile::Cinema: {
            c.aa = 2;
            setFx(Fx::Cas, 0.26f);
            setFx(Fx::Bloom, 0.70f, 0.18f, 7.5f);
            setFx(Fx::CinematicLut, 0.72f);
            setFx(Fx::FakeHdr, 0.14f);
            setFx(Fx::Halation, 0.26f);
            enableGroup(Group::Film, kFilmGrain);
            setFx(Fx::FilmGrain, 0.18f);
            enableGroup(Group::Light, kLightLensFlare);
            setFx(Fx::LensFlare, 0.24f);
            enableGroup(Group::Blur, kBlurDepthFocus);
            setFx(Fx::DepthFocus, 0.12f);
            setFx(Fx::Vignette, 0.26f);
            break;
        }
        case Profile::Dreamscape: {
            setFx(Fx::Cas, 0.16f);
            setFx(Fx::Bloom, 0.54f, 0.40f, 9.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.02f, -0.04f, 0.06f, 0.01f);
            cg.mode = 4;
            setFx(Fx::Fog, 0.18f);
            enableGroup(Group::Light, kLightAurora);
            setFx(Fx::Aurora, 0.52f);
            enableGroup(Group::Distort, kDistortParallax);
            setFx(Fx::Parallax, 0.08f);
            break;
        }
        case Profile::Comic: {
            FxState& cg = setFx(Fx::ColorGrade, 0.01f, 0.08f, 0.12f, 0.0f);
            cg.mode = 0;
            enableGroup(Group::Stylize, kStylizeCartoon);
            setFx(Fx::Cartoon, 0.68f);
            enableGroup(Group::Distort, kDistortAberration);
            setFx(Fx::ChromaticAberration, 0.0018f);
            setFx(Fx::Vignette, 0.18f);
            break;
        }
        case Profile::Noir: {
            c.aa = 2;
            setFx(Fx::Cas, 0.34f);
            setFx(Fx::Bloom, 0.74f, 0.18f, 7.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.01f, 0.14f, 0.0f, 0.0f);
            cg.mode = 5;
            setFx(Fx::FakeHdr, 0.14f);
            enableGroup(Group::Stylize, kStylizeGrayscale);
            enableGroup(Group::Film, kFilmGrain);
            setFx(Fx::FilmGrain, 0.28f);
            setFx(Fx::Vignette, 0.34f);
            break;
        }
        case Profile::Arcade: {
            setFx(Fx::Bloom, 0.60f, 0.28f, 5.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.08f, 0.14f, 0.0f);
            cg.mode = 0;
            setFx(Fx::Halation, 0.12f);
            enableGroup(Group::Retro, kRetroPixelate);
            c.aa = 0;
            break;
        }
        case Profile::Ethereal: {
            setFx(Fx::Cas, 0.18f);
            setFx(Fx::Bloom, 0.54f, 0.40f, 9.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.02f, -0.04f, 0.05f, 0.01f);
            cg.mode = 4;
            setFx(Fx::Fog, 0.22f);
            setFx(Fx::Halation, 0.16f);
            enableGroup(Group::Blur, kBlurDepthFocus);
            setFx(Fx::DepthFocus, 0.14f);
            enableGroup(Group::Film, kFilmDust);
            setFx(Fx::DustFilm, 0.22f);
            break;
        }
        case Profile::Glitch: {
            setFx(Fx::Bloom, 0.64f, 0.26f, 6.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.12f, 0.14f, 0.0f);
            cg.mode = 1;
            enableGroup(Group::Retro, kRetroVhs);
            enableGroup(Group::Distort, kDistortAberration);
            setFx(Fx::ChromaticAberration, 0.0042f);
            enableGroup(Group::Film, kFilmGrain);
            setFx(Fx::FilmGrain, 0.16f);
            break;
        }
        case Profile::Rtx: {
            c.aa = 2;
            setFx(Fx::Cas, 0.32f);
            setFx(Fx::Bloom, 0.64f, 0.26f, 8.0f);
            setFx(Fx::CinematicLut, 0.58f);
            setFx(Fx::FakeHdr, 0.22f);
            setFx(Fx::AnamorphicStreak, 0.26f);
            enableGroup(Group::Light, kLightGodRays);
            setFx(Fx::GodRays, 0.32f);
            enableGroup(Group::Blur, kBlurDepthFocus);
            setFx(Fx::DepthFocus, 0.08f);
            enableGroup(Group::Distort, kDistortAberration);
            setFx(Fx::ChromaticAberration, 0.0014f);
            break;
        }
        case Profile::Nostalgic: {
            setFx(Fx::Cas, 0.18f);
            setFx(Fx::Bloom, 0.66f, 0.20f, 8.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.02f, -0.02f, -0.10f, 0.04f);
            cg.mode = 2;
            setFx(Fx::Fog, 0.10f);
            setFx(Fx::Halation, 0.28f);
            enableGroup(Group::Retro, kRetroVhs);
            enableGroup(Group::Film, kFilmPolaroid);
            setFx(Fx::Polaroid, 0.48f);
            break;
        }
        case Profile::DeepWater: {
            setFx(Fx::Cas, 0.24f);
            setFx(Fx::Bloom, 0.62f, 0.22f, 8.0f);
            setFx(Fx::CinematicLut, 0.48f);
            setFx(Fx::Fog, 0.20f);
            enableGroup(Group::Light, kLightCaustics);
            setFx(Fx::Caustics, 0.58f);
            enableGroup(Group::Distort, kDistortRaindrop);
            setFx(Fx::Raindrop, 0.28f);
            enableGroup(Group::Blur, kBlurRadial);
            setFx(Fx::RadialBlur, 0.0018f);
            break;
        }
        case Profile::Sunset: {
            c.aa = 2;
            setFx(Fx::Cas, 0.24f);
            setFx(Fx::Bloom, 0.66f, 0.22f, 8.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.04f, 0.06f, 0.03f);
            cg.mode = 5;
            setFx(Fx::Fog, 0.15f);
            setFx(Fx::Halation, 0.30f);
            enableGroup(Group::Light, kLightSunset);
            setFx(Fx::Sunset, 0.58f);
            setFx(Fx::Vignette, 0.18f);
            break;
        }
        case Profile::Synthwave: {
            setFx(Fx::Cas, 0.22f);
            setFx(Fx::Bloom, 0.54f, 0.38f, 8.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.08f, 0.20f, -0.05f);
            cg.mode = 1;
            setFx(Fx::AnamorphicStreak, 0.34f);
            enableGroup(Group::Retro, kRetroCrt);
            enableGroup(Group::Distort, kDistortAberration);
            setFx(Fx::ChromaticAberration, 0.0026f);
            break;
        }
        case Profile::Anime: {
            c.aa = 2;
            setFx(Fx::Cas, 0.32f);
            setFx(Fx::Bloom, 0.64f, 0.24f, 8.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.01f, 0.04f, 0.08f, 0.01f);
            cg.mode = 0;
            setFx(Fx::FakeHdr, 0.14f);
            setFx(Fx::Halation, 0.18f);
            break;
        }
        case Profile::Liminal: {
            setFx(Fx::Bloom, 0.66f, 0.20f, 7.5f);
            FxState& cg = setFx(Fx::ColorGrade, -0.01f, -0.04f, -0.28f, 0.06f);
            cg.mode = 2;
            setFx(Fx::Fog, 0.36f);
            enableGroup(Group::Retro, kRetroVhs);
            enableGroup(Group::Film, kFilmGrain);
            setFx(Fx::FilmGrain, 0.18f);
            setFx(Fx::Vignette, 0.30f);
            break;
        }
        case Profile::Matrix: {
            setFx(Fx::Cas, 0.14f);
            setFx(Fx::Bloom, 0.58f, 0.34f, 7.5f);
            enableGroup(Group::Stylize, kStylizeMatrixRain);
            setFx(Fx::MatrixRain, 0.85f);
            enableGroup(Group::Retro, kRetroCrt);
            c.aa = 0;
            break;
        }
        case Profile::Showcase: {
            c.aa = 2;
            setFx(Fx::Cas, 0.18f);
            setFx(Fx::Bloom, 0.86f, 0.09f, 5.5f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.02f, 0.03f, 0.0f);
            cg.mode = 5;
            break;
        }
        case Profile::Showcase4k: {
            c.aa = 3;
            setFx(Fx::Cas, 0.22f);
            setFx(Fx::Bloom, 0.88f, 0.08f, 6.0f);
            FxState& cg = setFx(Fx::ColorGrade, 0.0f, 0.02f, 0.04f, 0.0f);
            cg.mode = 5;
            break;
        }
        default:
            break;
    }

    c.profile = pi;
    saveSettings();
    skkbot2::Logger::get().info("ReShade: profile applied -> {}",
                                kProfileNames[pi]);
}

namespace {

using Clock = std::chrono::steady_clock;

double wallSeconds() {
    static const Clock::time_point s_start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - s_start).count();
}

std::atomic<bool> g_videoSceneCapture{false};
std::atomic<bool> g_inPass{false};

struct AttrState {
    GLint enabled = 0, buffer = 0, size = 4, stride = 0, type = GL_FLOAT, normalized = 0;
    void* pointer = nullptr;
};

struct SavedGlState {
    GLint program = 0;
    GLint activeTexture = GL_TEXTURE0;
    GLint textures[3] = {0, 0, 0};
    GLint arrayBuffer = 0;
    GLint elementArrayBuffer = 0;
    GLint vertexArray = 0;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint scissorBox[4] = {0, 0, 0, 0};
    GLfloat clearColor[4] = {0, 0, 0, 1};
    GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLboolean blend = GL_FALSE, depth = GL_FALSE, stencil = GL_FALSE,
              scissor = GL_FALSE, cull = GL_FALSE;
    GLint blendSrcRgb = GL_ONE, blendDstRgb = GL_ZERO;
    GLint blendSrcAlpha = GL_ONE, blendDstAlpha = GL_ZERO;
    GLint blendEqRgb = GL_FUNC_ADD, blendEqAlpha = GL_FUNC_ADD;
    GLint framebuffer = 0;
    GLint renderbuffer = 0;
    AttrState attr[3];

    SavedGlState() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int i = 0; i < 3; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
        }
        glActiveTexture(activeTexture);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elementArrayBuffer);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        blend = glIsEnabled(GL_BLEND);
        depth = glIsEnabled(GL_DEPTH_TEST);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        cull = glIsEnabled(GL_CULL_FACE);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqAlpha);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
        for (int i = 0; i < 3; ++i) {
            auto& a = attr[i];
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.normalized);
            glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
        }
    }

    ~SavedGlState() {
        ccGLBindVAO(static_cast<GLuint>(vertexArray));
        glBindVertexArray(static_cast<GLuint>(vertexArray));
        for (int i = 0; i < 3; ++i) {
            const auto& a = attr[i];
            if (vertexArray != 0 && a.buffer == 0 && a.pointer != nullptr) {
                continue;
            }
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(a.buffer));
            glVertexAttribPointer(i, a.size, static_cast<GLenum>(a.type),
                                  static_cast<GLboolean>(a.normalized), a.stride, a.pointer);
            if (a.enabled == GL_TRUE) glEnableVertexAttribArray(i);
            else glDisableVertexAttribArray(i);
        }
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuffer));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(elementArrayBuffer));
        for (int i = 0; i < 3; ++i) {
            ccGLBindTexture2DN(static_cast<GLuint>(i), static_cast<GLuint>(textures[i]));
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(textures[i]));
        }
        glActiveTexture(static_cast<GLenum>(activeTexture));
        ccGLUseProgram(static_cast<GLuint>(program));
        glUseProgram(static_cast<GLuint>(program));
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(framebuffer));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(renderbuffer));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        ccGLBlendFunc(static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb));
        glBlendFuncSeparate(static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb),
                            static_cast<GLenum>(blendSrcAlpha), static_cast<GLenum>(blendDstAlpha));
        glBlendEquationSeparate(static_cast<GLenum>(blendEqRgb), static_cast<GLenum>(blendEqAlpha));
        auto cap = [](GLenum e, GLboolean on) {
            if (on == GL_TRUE) glEnable(e);
            else glDisable(e);
        };
        cap(GL_BLEND, blend);
        cap(GL_DEPTH_TEST, depth);
        cap(GL_STENCIL_TEST, stencil);
        cap(GL_SCISSOR_TEST, scissor);
        cap(GL_CULL_FACE, cull);
    }
};

enum class Prog : int {
    Present = 0,
    Cas,
    Fxaa,
    BloomPrefilter,
    BloomBlur,
    BloomUp,
    BloomComposite,
    Grayscale,
    Pixelate,
    Invert,
    Flip,
    Dithering,
    Vhs,
    Crt,
    Aberration,
    Neon,
    RadialBlur,
    Vignette,
    Halftone,
    GodRays,
    Wobble,
    Parallax,
    SplitScreen,
    Sepia,
    Posterize,
    FilmGrain,
    DepthFocus,
    LensFlare,
    FakeHdr,
    Sunset,
    Ascii,
    CinematicLut,
    Ambient,
    MotionBlur,
    ColorGrade,
    ButterCamera,
    Raindrop,
    FilmPolaroid,
    Fog,
    DustFilm,
    Halation,
    AnamorphicStreak,
    Caustics,
    SpeedLines,
    MatrixRain,
    Cartoon,
    OverlayExclude,
    CompareMix,
    Count
};

constexpr int kProgCount = static_cast<int>(Prog::Count);

static const char* kProgNames[kProgCount] = {
    "Present", "CAS", "FXAA",
    "Bloom prefilter", "Bloom down", "Bloom up", "Bloom composite",
    "Grayscale", "Pixelate", "Invert", "Flip", "Dithering", "VHS", "CRT",
    "Aberration", "Neon", "Radial Blur", "Vignette", "Halftone", "God Rays",
    "Wobble", "Parallax", "Split Screen", "Sepia", "Posterize", "Film Grain",
    "Depth Focus", "Lens Flare", "Fake HDR", "Sunset", "ASCII", "Cinematic LUT",
    "Ambient", "Motion Blur", "Color Grade", "Butter Camera", "Raindrop",
    "Film Polaroid", "Fog", "Dust Film", "Halation", "Anamorphic Streak",
    "Caustics", "Speed Lines", "Matrix Rain", "Cartoon", "Exclude Player",
    "Compare Mix",
};

static const char* kProgSources[kProgCount] = {
    shaders::kPresent, shaders::kCas, shaders::kFxaa,
    shaders::kBloomPrefilter, shaders::kBloomBlur, shaders::kBloomUp, shaders::kBloomComposite,
    shaders::kGrayscale, shaders::kPixelate, shaders::kInvert, shaders::kFlip,
    shaders::kDithering, shaders::kVhs, shaders::kCrt,
    shaders::kAberration, shaders::kNeon, shaders::kRadialBlur, shaders::kVignette,
    shaders::kHalftone, shaders::kGodRays, shaders::kWobble, shaders::kParallax,
    shaders::kSplitScreen, shaders::kSepia, shaders::kPosterize, shaders::kFilmGrain,
    shaders::kDepthFocus, shaders::kLensFlare, shaders::kFakeHdr, shaders::kSunset,
    shaders::kAscii, shaders::kCinematicLut, shaders::kAmbient, shaders::kMotionBlur,
    shaders::kColorGrade, shaders::kButterCamera, shaders::kRaindrop,
    shaders::kFilmPolaroid, shaders::kFog, shaders::kDustFilm,
    shaders::kHalation, shaders::kAnamorphicStreak, shaders::kCaustics,
    shaders::kSpeedLines, shaders::kMatrixRain, shaders::kCartoon,
    shaders::kOverlayExclude, shaders::kCompareMix,
};

struct Program {
    GLuint id = 0;
    bool failed = false;
    const char* extraNames[12] = {};
    GLint extraLocs[12] = {};
    int extraCount = 0;

    GLint loc(const char* name) {
        for (int i = 0; i < extraCount; ++i) {
            if (std::strcmp(extraNames[i], name) == 0) return extraLocs[i];
        }
        if (id == 0 || extraCount >= 12) return -1;
        GLint l = glGetUniformLocation(id, name);
        extraNames[extraCount] = name;
        extraLocs[extraCount] = l;
        ++extraCount;
        return l;
    }
};

struct Target {
    unsigned fbo = 0, tex = 0;
    int w = 0, h = 0;
};

struct SmaaProgram {
    GLuint id = 0;
    GLint metrics = -1;
};

struct SmaaState {
    const bv::shaders::smaa::ShaderSet* shaders = nullptr;
    SmaaProgram prog[3];
    GLuint edgeTex = 0, weightTex = 0, areaTex = 0, searchTex = 0;
    GLuint fbo[2] = {0, 0};
    int w = 0, h = 0;
    bool failed = false;

    void destroy() {
        GLuint texs[4] = {edgeTex, weightTex, areaTex, searchTex};
        glDeleteTextures(4, texs);
        glDeleteFramebuffers(2, fbo);
        edgeTex = weightTex = areaTex = searchTex = 0;
        fbo[0] = fbo[1] = 0;
        for (int i = 0; i < 3; ++i) {
            if (prog[i].id) glDeleteProgram(prog[i].id);
            prog[i] = SmaaProgram{};
        }
        shaders = nullptr;
        w = h = 0;
        failed = false;
    }

    static void configureTex(GLuint tex) {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    static GLuint compileStage(const char* name, GLenum type,
                               const bv::shaders::smaa::ShaderSet& set,
                               std::string_view stageSrc,
                               std::string_view mainSrc) {
        static const char kPre[] = "#version 120\n";
        const GLchar* srcs[5] = {
            kPre,
            set.commonSource.data(),
            stageSrc.data(),
            set.algorithmSource.data(),
            mainSrc.data(),
        };
        const GLint lens[5] = {
            static_cast<GLint>(sizeof(kPre) - 1),
            static_cast<GLint>(set.commonSource.size()),
            static_cast<GLint>(stageSrc.size()),
            static_cast<GLint>(set.algorithmSource.size()),
            static_cast<GLint>(mainSrc.size()),
        };
        GLuint sh = glCreateShader(type);
        if (!sh) return 0;
        glShaderSource(sh, 5, srcs, lens);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE) {
            char log[1024] = {};
            GLsizei len = 0;
            glGetShaderInfoLog(sh, sizeof(log), &len, log);
            skkbot2::Logger::get().error("ReShade: SMAA {} shader compile failed: {}",
                                         name, len ? log : "?");
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    }

    bool ensure(bool ultra, int width, int height) {
        const auto& set = ultra ? bv::shaders::smaa::kSmaaUltraShaderSet
                                : bv::shaders::smaa::kSmaaHighShaderSet;
        if (shaders != &set) {
            destroy();
            shaders = &set;
        }
        if (failed) return false;
        if (prog[0].id == 0) {
            for (int i = 0; i < 3; ++i) {
                const auto& src = set.programs[i];
                const char* pname = (i == 0) ? "edges" : (i == 1) ? "weights" : "blend";
                GLuint vs = compileStage(pname, GL_VERTEX_SHADER, set,
                                         set.vertexStageSource, src.vertexMain);
                GLuint fs = compileStage(pname, GL_FRAGMENT_SHADER, set,
                                         set.fragmentStageSource, src.fragmentMain);
                if (!vs || !fs) {
                    if (vs) glDeleteShader(vs);
                    if (fs) glDeleteShader(fs);
                    destroy();
                    shaders = &set;
                    failed = true;
                    return false;
                }
                GLuint p = glCreateProgram();
                glAttachShader(p, vs);
                glAttachShader(p, fs);
                glBindAttribLocation(p, 0, "a_position");
                glBindAttribLocation(p, 1, "a_texCoord");
                glLinkProgram(p);
                glDeleteShader(vs);
                glDeleteShader(fs);
                GLint linked = GL_FALSE;
                if (p) glGetProgramiv(p, GL_LINK_STATUS, &linked);
                if (linked != GL_TRUE) {
                    char log[1024] = {};
                    GLsizei len = 0;
                    if (p) glGetProgramInfoLog(p, sizeof(log), &len, log);
                    skkbot2::Logger::get().error("ReShade: SMAA {} link failed: {}",
                                                 pname, len ? log : "?");
                    if (p) glDeleteProgram(p);
                    destroy();
                    shaders = &set;
                    failed = true;
                    return false;
                }
                prog[i].id = p;
                prog[i].metrics = glGetUniformLocation(p, "u_metrics");
            }
            glUseProgram(prog[0].id);
            glUniform1i(glGetUniformLocation(prog[0].id, "u_colorTexture"), 0);
            glUseProgram(prog[1].id);
            glUniform1i(glGetUniformLocation(prog[1].id, "u_edgesTexture"), 0);
            glUniform1i(glGetUniformLocation(prog[1].id, "u_areaTexture"), 1);
            glUniform1i(glGetUniformLocation(prog[1].id, "u_searchTexture"), 2);
            glUseProgram(prog[2].id);
            glUniform1i(glGetUniformLocation(prog[2].id, "u_colorTexture"), 0);
            glUniform1i(glGetUniformLocation(prog[2].id, "u_blendTexture"), 1);

            GLuint texs[4] = {};
            glGenTextures(4, texs);
            glGenFramebuffers(2, fbo);
            edgeTex = texs[0];
            weightTex = texs[1];
            areaTex = texs[2];
            searchTex = texs[3];
            if (!edgeTex || !weightTex || !areaTex || !searchTex || !fbo[0] || !fbo[1]) {
                destroy();
                shaders = &set;
                failed = true;
                return false;
            }
            for (GLuint t : texs) configureTex(t);

            GLint prevAlign = 4;
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, areaTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA,
                         static_cast<GLsizei>(bv::shaders::smaa::kAreaTextureWidth),
                         static_cast<GLsizei>(bv::shaders::smaa::kAreaTextureHeight),
                         0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE,
                         bv::shaders::smaa::kAreaTextureBytes.data());
            glBindTexture(GL_TEXTURE_2D, searchTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE,
                         static_cast<GLsizei>(bv::shaders::smaa::kSearchTextureWidth),
                         static_cast<GLsizei>(bv::shaders::smaa::kSearchTextureHeight),
                         0, GL_LUMINANCE, GL_UNSIGNED_BYTE,
                         bv::shaders::smaa::kSearchTextureBytes.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
            skkbot2::Logger::get().info("ReShade: SMAA {} initialized",
                                        ultra ? "Ultra" : "High");
        }
        if (w == width && h == height) return true;

        GLuint rtTexs[2] = {edgeTex, weightTex};
        for (int i = 0; i < 2; ++i) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, rtTexs[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_TEXTURE_2D, rtTexs[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                destroy();
                shaders = &set;
                failed = true;
                return false;
            }
        }
        for (int i = 0; i < 3; ++i) {
            glUseProgram(prog[i].id);
            if (prog[i].metrics >= 0) {
                glUniform4f(prog[i].metrics,
                            1.0f / static_cast<float>(width),
                            1.0f / static_cast<float>(height),
                            static_cast<float>(width),
                            static_cast<float>(height));
            }
        }
        w = width;
        h = height;
        return true;
    }
};

struct Engine {
    bool ready = false;
    Program programs[kProgCount];
    bool failed[kProgCount] = {};
    GLuint vao = 0;
    GLuint vbo = 0;
    Target ping[2];
    Target bloom[4];
    Target capture;
    Target captureFull;
    SmaaState smaa;
    unsigned pipeW = 0, pipeH = 0;
    bool loggedEnable = false;

    bool initQuad() {
        if (vbo != 0 && vao != 0) return true;
        static const float kQuad[] = {
            -1.f, -1.f, 0.f, 0.f,
             1.f, -1.f, 1.f, 0.f,
            -1.f,  1.f, 0.f, 1.f,
             1.f,  1.f, 1.f, 1.f,
        };
        if (vao == 0) glGenVertexArrays(1, &vao);
        if (vbo == 0) glGenBuffers(1, &vbo);
        if (vbo == 0 || vao == 0) return false;
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(0));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
        ccGLBindVAO(0);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        return true;
    }

    static bool makeTarget(Target& t, int w, int h) {
        if (t.tex != 0 && t.w == w && t.h == h) return true;
        destroyTarget(t);
        glGenTextures(1, &t.tex);
        glGenFramebuffers(1, &t.fbo);
        if (t.tex == 0 || t.fbo == 0) {
            destroyTarget(t);
            return false;
        }
        glBindTexture(GL_TEXTURE_2D, t.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            destroyTarget(t);
            return false;
        }
        t.w = w;
        t.h = h;
        return true;
    }

    static void destroyTarget(Target& t) {
        if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
        if (t.tex) glDeleteTextures(1, &t.tex);
        t = Target{};
    }

    bool ensurePipeline(unsigned w, unsigned h) {
        if (w == 0 || h == 0) return false;
        if (!initQuad()) return false;
        if (!makeTarget(ping[0], static_cast<int>(w), static_cast<int>(h)) ||
            !makeTarget(ping[1], static_cast<int>(w), static_cast<int>(h))) {
            return false;
        }
        const int bw = std::max(static_cast<int>((w + 1) / 2), 1);
        const int bh = std::max(static_cast<int>((h + 1) / 2), 1);
        const int qw = std::max((bw + 1) / 2, 1);
        const int qh = std::max((bh + 1) / 2, 1);
        const int ew = std::max((qw + 1) / 2, 1);
        const int eh = std::max((qh + 1) / 2, 1);
        if (!makeTarget(bloom[0], bw, bh) || !makeTarget(bloom[1], qw, qh) ||
            !makeTarget(bloom[2], ew, eh) || !makeTarget(bloom[3], qw, qh)) {
            return false;
        }
        pipeW = w;
        pipeH = h;
        return true;
    }

    Program* getProgram(Prog pid) {
        int i = static_cast<int>(pid);
        if (i < 0 || i >= kProgCount) return nullptr;
        if (failed[i]) return nullptr;
        Program& p = programs[i];
        if (p.id != 0) return &p;

        static const char kPre[] = "#version 120\n";
        auto compile = [&](GLenum type, const char* src) -> GLuint {
            GLuint sh = glCreateShader(type);
            if (!sh) return 0;
            const char* parts[2] = {kPre, src};
            glShaderSource(sh, 2, parts, nullptr);
            glCompileShader(sh);
            GLint ok = 0;
            glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
            if (ok != GL_TRUE) {
                char log[1024] = {};
                GLsizei len = 0;
                glGetShaderInfoLog(sh, sizeof(log), &len, log);
                skkbot2::Logger::get().error("ReShade: shader {} compile failed: {}",
                                             kProgNames[i], len ? log : "?");
                glDeleteShader(sh);
                return 0;
            }
            return sh;
        };
        GLuint vs = compile(GL_VERTEX_SHADER, shaders::kVertex);
        GLuint fs = compile(GL_FRAGMENT_SHADER, kProgSources[i]);
        if (!vs || !fs) {
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            failed[i] = true;
            p.failed = true;
            return nullptr;
        }
        GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "a_position");
        glBindAttribLocation(prog, 1, "a_texCoord");
        glLinkProgram(prog);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = GL_FALSE;
        if (prog) glGetProgramiv(prog, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[1024] = {};
            GLsizei len = 0;
            if (prog) glGetProgramInfoLog(prog, sizeof(log), &len, log);
            skkbot2::Logger::get().error("ReShade: program {} link failed: {}",
                                         kProgNames[i], len ? log : "?");
            if (prog) glDeleteProgram(prog);
            failed[i] = true;
            p.failed = true;
            return nullptr;
        }
        p.id = prog;
        glUseProgram(prog);
        GLint texLoc = glGetUniformLocation(prog, "u_texture");
        if (texLoc >= 0) glUniform1i(texLoc, 0);
        return &p;
    }

    void destroyAll() {
        for (int i = 0; i < kProgCount; ++i) {
            if (programs[i].id) glDeleteProgram(programs[i].id);
            programs[i] = Program{};
            failed[i] = false;
        }
        if (vbo) glDeleteBuffers(1, &vbo);
        vbo = 0;
        if (vao) glDeleteVertexArrays(1, &vao);
        vao = 0;
        destroyTarget(ping[0]);
        destroyTarget(ping[1]);
        destroyTarget(bloom[0]);
        destroyTarget(bloom[1]);
        destroyTarget(bloom[2]);
        destroyTarget(bloom[3]);
        destroyTarget(capture);
        destroyTarget(captureFull);
        smaa.destroy();
        pipeW = pipeH = 0;
        ready = false;
    }
};

Engine& engine() {
    static Engine e;
    return e;
}

struct Pipeline {
    Engine& e;
    int W = 0, H = 0;
    unsigned curTex = 0;
    int nextTgt = 0;
    double time = 0.0;
    bool ok = true;

    Pipeline(Engine& en, unsigned inputTex, int w, int h, double t)
        : e(en), W(w), H(h), curTex(inputTex), nextTgt(0), time(t) {}

    void bindQuad() {
        glBindVertexArray(e.vao);
    }

    void bindTex(int unit, unsigned tex) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, tex);
    }

    void setCommon(Program& p) {
        GLint inv = p.loc("u_invResolution");
        if (inv >= 0) {
            glUniform2f(inv, 1.0f / static_cast<float>(W), 1.0f / static_cast<float>(H));
        }
    }

    void draw() {
        bindQuad();
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        ccGLBindVAO(0);
        glBindVertexArray(0);
    }

    bool runTo(Prog pid, unsigned fbo, int tw, int th, unsigned src, int srcUnit,
               float setScalar, const char* scalarName) {
        Program* p = e.getProgram(pid);
        if (!p) {
            ok = false;
            return false;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, tw, th);
        glUseProgram(p->id);
        setCommon(*p);
        if (scalarName) {
            GLint l = p->loc(scalarName);
            if (l >= 0) glUniform1f(l, setScalar);
        }
        bindTex(srcUnit, src);
        glActiveTexture(GL_TEXTURE0);
        draw();
        return true;
    }

    bool simple(Prog pid, float scalar = 0.f, const char* scalarName = nullptr) {
        Target& tgt = e.ping[nextTgt];
        if (!runTo(pid, tgt.fbo, W, H, curTex, 0, scalar, scalarName)) return false;
        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool bloom(const FxState& s) {
        Engine& en = e;
        Program* pre = en.getProgram(Prog::BloomPrefilter);
        Program* down = en.getProgram(Prog::BloomBlur);
        Program* up = en.getProgram(Prog::BloomUp);
        Program* comp = en.getProgram(Prog::BloomComposite);
        if (!pre || !down || !up || !comp) {
            ok = false;
            return false;
        }
        const int bw = en.bloom[0].w, bh = en.bloom[0].h;
        const int qw = en.bloom[1].w, qh = en.bloom[1].h;
        const int ew = en.bloom[2].w, eh = en.bloom[2].h;

        glBindFramebuffer(GL_FRAMEBUFFER, en.bloom[0].fbo);
        glViewport(0, 0, bw, bh);
        glUseProgram(pre->id);
        setCommon(*pre);
        GLint thr = pre->loc("u_threshold");
        if (thr >= 0) glUniform1f(thr, std::clamp(s.p[0], 0.f, 1.f));
        bindTex(0, curTex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        const float spread = std::clamp(0.45f + s.p[2] * 0.12f, 0.45f, 1.85f);
        GLint dStep = down->loc("u_texelStep");
        GLint uStep = up->loc("u_texelStep");

        glBindFramebuffer(GL_FRAMEBUFFER, en.bloom[1].fbo);
        glViewport(0, 0, qw, qh);
        glUseProgram(down->id);
        if (dStep >= 0) glUniform2f(dStep, spread / static_cast<float>(bw), spread / static_cast<float>(bh));
        bindTex(0, en.bloom[0].tex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        glBindFramebuffer(GL_FRAMEBUFFER, en.bloom[2].fbo);
        glViewport(0, 0, ew, eh);
        if (dStep >= 0) glUniform2f(dStep, spread / static_cast<float>(qw), spread / static_cast<float>(qh));
        bindTex(0, en.bloom[1].tex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        glBindFramebuffer(GL_FRAMEBUFFER, en.bloom[3].fbo);
        glViewport(0, 0, qw, qh);
        glUseProgram(up->id);
        if (uStep >= 0) glUniform2f(uStep, spread / static_cast<float>(ew), spread / static_cast<float>(eh));
        bindTex(0, en.bloom[2].tex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        glBindFramebuffer(GL_FRAMEBUFFER, en.bloom[0].fbo);
        glViewport(0, 0, bw, bh);
        if (uStep >= 0) glUniform2f(uStep, spread / static_cast<float>(qw), spread / static_cast<float>(qh));
        bindTex(0, en.bloom[3].tex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        Target& tgt = en.ping[nextTgt];
        glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
        glViewport(0, 0, W, H);
        glUseProgram(comp->id);
        setCommon(*comp);
        GLint srcLoc = comp->loc("u_source");
        GLint bloomLoc = comp->loc("u_bloom");
        GLint intLoc = comp->loc("u_intensity");
        if (srcLoc >= 0) glUniform1i(srcLoc, 0);
        if (bloomLoc >= 0) glUniform1i(bloomLoc, 1);
        if (intLoc >= 0) glUniform1f(intLoc, s.p[1]);
        bindTex(0, curTex);
        bindTex(1, en.bloom[0].tex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool strength(Prog pid, float v) { return simple(pid, v, "u_strength"); }

    bool runFx(Fx fx, const FxState& s) {
        if (!s.on) return true;
        switch (fx) {
            case Fx::Cas:
                return simple(Prog::Cas, std::clamp(s.p[0], 0.f, 1.f), "u_sharpness");
            case Fx::Bloom:
                return bloom(s);
            case Fx::ColorGrade: {
                Program* p = e.getProgram(Prog::ColorGrade);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                auto u1 = [&](const char* n, float v) {
                    GLint l = p->loc(n);
                    if (l >= 0) glUniform1f(l, v);
                };
                u1("u_lut", static_cast<float>(std::clamp(s.mode, 0, 4)));
                u1("u_brightness", s.p[0]);
                u1("u_contrast", s.p[1]);
                u1("u_saturation", s.p[2]);
                u1("u_temperature", s.p[3]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::Vignette: return strength(Prog::Vignette, s.p[0]);
            case Fx::FilmGrain: {
                Program* p = e.getProgram(Prog::FilmGrain);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                GLint t = p->loc("u_time");
                if (t >= 0) glUniform1f(t, static_cast<float>(time));
                GLint st = p->loc("u_strength");
                if (st >= 0) glUniform1f(st, s.p[0]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::ChromaticAberration: return strength(Prog::Aberration, s.p[0]);
            case Fx::Grayscale: return simple(Prog::Grayscale);
            case Fx::Pixelate: return simple(Prog::Pixelate);
            case Fx::Invert: return simple(Prog::Invert);
            case Fx::Flip: return simple(Prog::Flip);
            case Fx::Dithering: return simple(Prog::Dithering);
            case Fx::Vhs: return simple(Prog::Vhs, static_cast<float>(time), "u_time");
            case Fx::Crt: return simple(Prog::Crt);
            case Fx::Sepia: return strength(Prog::Sepia, s.p[0]);
            case Fx::Posterize: return simple(Prog::Posterize, s.p[0], "u_levels");
            case Fx::Halftone: return simple(Prog::Halftone, s.p[0], "u_scale");
            case Fx::Neon:
                return simple(Prog::Neon, static_cast<float>(time * s.p[0]), "u_time");
            case Fx::GodRays: return strength(Prog::GodRays, s.p[0]);
            case Fx::LensFlare: return strength(Prog::LensFlare, s.p[0]);
            case Fx::Aurora: {
                Program* p = e.getProgram(Prog::Ambient);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                GLint t = p->loc("u_time");
                if (t >= 0) glUniform1f(t, static_cast<float>(time));
                GLint st = p->loc("u_strength");
                if (st >= 0) glUniform1f(st, s.p[0]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::Sunset: return strength(Prog::Sunset, s.p[0]);
            case Fx::FakeHdr: return strength(Prog::FakeHdr, s.p[0]);
            case Fx::Butter: return strength(Prog::ButterCamera, s.p[0]);
            case Fx::Raindrop: {
                Program* p = e.getProgram(Prog::Raindrop);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                GLint t = p->loc("u_time");
                if (t >= 0) glUniform1f(t, static_cast<float>(time));
                GLint st = p->loc("u_strength");
                if (st >= 0) glUniform1f(st, s.p[0]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::Fog: return timedStrength(Prog::Fog, s.p[0]);
            case Fx::DustFilm: return timedStrength(Prog::DustFilm, s.p[0]);
            case Fx::Polaroid: return timedStrength(Prog::FilmPolaroid, s.p[0]);
            case Fx::Wobble:
                return simple(Prog::Wobble, static_cast<float>(time * s.p[0]), "u_time");
            case Fx::MotionBlur: return strength(Prog::MotionBlur, s.p[0]);
            case Fx::RadialBlur: return strength(Prog::RadialBlur, s.p[0]);
            case Fx::DepthFocus: return strength(Prog::DepthFocus, s.p[0]);
            case Fx::Parallax: {
                Program* p = e.getProgram(Prog::Parallax);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                GLint t = p->loc("u_time");
                if (t >= 0) glUniform1f(t, static_cast<float>(time));
                GLint d = p->loc("u_depth");
                if (d >= 0) glUniform1f(d, s.p[0]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::Ascii: return simple(Prog::Ascii, s.p[0], "u_scale");
            case Fx::SplitScreen: {
                Program* p = e.getProgram(Prog::SplitScreen);
                if (!p) { ok = false; return false; }
                Target& tgt = e.ping[nextTgt];
                glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
                glViewport(0, 0, W, H);
                glUseProgram(p->id);
                setCommon(*p);
                GLint mo = p->loc("u_mode");
                if (mo >= 0) glUniform1f(mo, static_cast<float>(std::clamp(s.mode, 0, 2)));
                GLint bw = p->loc("u_borderWidth");
                if (bw >= 0) glUniform1f(bw, s.p[0]);
                bindTex(0, curTex);
                glActiveTexture(GL_TEXTURE0);
                draw();
                curTex = tgt.tex;
                nextTgt ^= 1;
                return true;
            }
            case Fx::CinematicLut: return strength(Prog::CinematicLut, s.p[0]);
            case Fx::Halation: return strength(Prog::Halation, s.p[0]);
            case Fx::AnamorphicStreak: return strength(Prog::AnamorphicStreak, s.p[0]);
            case Fx::Caustics: return timedStrength(Prog::Caustics, s.p[0]);
            case Fx::SpeedLines: return timedStrength(Prog::SpeedLines, s.p[0]);
            case Fx::MatrixRain: return timedStrength(Prog::MatrixRain, s.p[0]);
            case Fx::Cartoon: return strength(Prog::Cartoon, s.p[0]);
            default: return true;
        }
    }

    bool timedStrength(Prog pid, float v) {
        Program* p = e.getProgram(pid);
        if (!p) { ok = false; return false; }
        Target& tgt = e.ping[nextTgt];
        glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
        glViewport(0, 0, W, H);
        glUseProgram(p->id);
        setCommon(*p);
        GLint t = p->loc("u_time");
        if (t >= 0) glUniform1f(t, static_cast<float>(time));
        GLint st = p->loc("u_strength");
        if (st >= 0) glUniform1f(st, v);
        bindTex(0, curTex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool overlayExcludePlayer(unsigned fullTex, unsigned baseTex) {
        Program* p = e.getProgram(Prog::OverlayExclude);
        if (!p) { ok = false; return false; }
        Target& tgt = e.ping[nextTgt];
        glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
        glViewport(0, 0, W, H);
        glUseProgram(p->id);
        setCommon(*p);
        GLint lt = p->loc("u_texture");
        GLint lf = p->loc("u_full");
        GLint lb = p->loc("u_base");
        if (lt >= 0) glUniform1i(lt, 0);
        if (lf >= 0) glUniform1i(lf, 1);
        if (lb >= 0) glUniform1i(lb, 2);
        bindTex(0, curTex);
        bindTex(1, fullTex);
        bindTex(2, baseTex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool applyCompareMix(unsigned origTex, float strength, bool compare,
                         float comparePos, int compareShape, float compareAngle) {
        Program* p = e.getProgram(Prog::CompareMix);
        if (!p) { ok = false; return false; }
        Target& tgt = e.ping[nextTgt];
        glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
        glViewport(0, 0, W, H);
        glUseProgram(p->id);
        setCommon(*p);
        GLint lt = p->loc("u_texture");
        GLint lo = p->loc("u_orig");
        GLint ls = p->loc("u_strength");
        GLint lc = p->loc("u_compare");
        GLint lp = p->loc("u_comparePos");
        GLint lsh = p->loc("u_compareShape");
        GLint la = p->loc("u_compareAngle");
        if (lt >= 0) glUniform1i(lt, 0);
        if (lo >= 0) glUniform1i(lo, 1);
        if (ls >= 0) glUniform1f(ls, std::clamp(strength, 0.0f, 1.0f));
        if (lc >= 0) glUniform1f(lc, compare ? 1.0f : 0.0f);
        if (lp >= 0) glUniform1f(lp, std::clamp(comparePos, 0.05f, 0.95f));
        if (lsh >= 0) glUniform1f(lsh, static_cast<float>(std::clamp(compareShape, 0, 3)));
        if (la >= 0) glUniform1f(la, std::clamp(compareAngle, -180.0f, 180.0f));
        bindTex(0, curTex);
        bindTex(1, origTex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool presentTextureTo(unsigned tex, unsigned fbo, int x, int y, int w, int h) {
        Program* p = e.getProgram(Prog::Present);
        if (!p) { ok = false; return false; }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(x, y, w, h);
        glUseProgram(p->id);
        bindTex(0, tex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        return true;
    }

    bool presentTo(unsigned fbo, int x, int y, int w, int h) {
        return presentTextureTo(curTex, fbo, x, y, w, h);
    }

    bool copyCurTo(unsigned fbo, int tw, int th) {
        Program* p = e.getProgram(Prog::Present);
        if (!p) { ok = false; return false; }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, tw, th);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glUseProgram(p->id);
        bindTex(0, curTex);
        glActiveTexture(GL_TEXTURE0);
        draw();
        return true;
    }

    bool smaa(bool ultra) {
        SmaaState& s = e.smaa;
        if (!s.ensure(ultra, W, H)) return false;

        glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[0]);
        glViewport(0, 0, W, H);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(s.prog[0].id);
        bindTex(0, curTex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        glBindFramebuffer(GL_FRAMEBUFFER, s.fbo[1]);
        glViewport(0, 0, W, H);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(s.prog[1].id);
        bindTex(0, s.edgeTex);
        bindTex(1, s.areaTex);
        bindTex(2, s.searchTex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        Target& tgt = e.ping[nextTgt];
        glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
        glViewport(0, 0, W, H);
        glUseProgram(s.prog[2].id);
        bindTex(0, curTex);
        bindTex(1, s.weightTex);
        glActiveTexture(GL_TEXTURE0);
        draw();

        curTex = tgt.tex;
        nextTgt ^= 1;
        return true;
    }

    bool runChain(const Config& cfg) {
        if (cfg.aa == 1) {
            if (!simple(Prog::Fxaa)) return false;
        } else if (cfg.aa == 2 || cfg.aa == 3) {
            if (!smaa(cfg.aa == 3)) {
                if (!simple(Prog::Fxaa)) return false;
            }
        }
        static const Fx kOrder[] = {
            Fx::Flip, Fx::SplitScreen, Fx::Pixelate,
            Fx::Wobble, Fx::Parallax, Fx::Raindrop, Fx::ChromaticAberration,
            Fx::Bloom, Fx::AnamorphicStreak, Fx::Halation, Fx::GodRays,
            Fx::LensFlare, Fx::Aurora, Fx::Caustics, Fx::Fog,
            Fx::FakeHdr, Fx::ColorGrade, Fx::CinematicLut, Fx::Sunset, Fx::Butter,
            Fx::Sepia, Fx::Grayscale, Fx::Invert, Fx::Posterize, Fx::Neon,
            Fx::DepthFocus, Fx::MotionBlur, Fx::RadialBlur,
            Fx::Halftone, Fx::Ascii, Fx::MatrixRain, Fx::Cartoon,
            Fx::SpeedLines, Fx::Cas, Fx::Dithering, Fx::Vhs, Fx::Crt,
            Fx::Polaroid, Fx::DustFilm, Fx::FilmGrain, Fx::Vignette,
        };
        for (Fx fx : kOrder) {
            const int idx = static_cast<int>(fx);
            FxState st;
            if (isGroupedFx(fx)) {
                bool active = false;
                for (int g = 0; g < kGroupCount && !active; ++g) {
                    const GroupMeta& gm = kGroupMeta[g];
                    for (int m = 0; m < gm.count; ++m) {
                        if (gm.fx[m] == fx) {
                            active = cfg.group[g].on &&
                                     std::clamp(cfg.group[g].mode, 0, gm.count - 1) == m;
                            break;
                        }
                    }
                }
                if (!active) continue;
                st = cfg.fx[idx];
                st.on = true;
            } else {
                if (!cfg.fx[idx].on) continue;
                st = cfg.fx[idx];
            }
            if (!runFx(fx, st)) return false;
        }
        return ok;
    }
};

void preparePassesState() {
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

bool anyFxEnabled(const Config& c) {
    for (int i = 0; i < kFxCount; ++i) {
        if (!isGroupedFx(static_cast<Fx>(i)) && c.fx[i].on) return true;
    }
    for (int g = 0; g < kGroupCount; ++g) {
        if (c.group[g].on) return true;
    }
    return false;
}

}

bool anyVideoEffect(const Config& c) {
    return c.enabled && c.applyVideo && (anyFxEnabled(c) || c.aa != 0);
}

bool anyLiveEffect(const Config& c) {
    return c.enabled && c.applyLive && (anyFxEnabled(c) || c.aa != 0);
}

bool processVideo(unsigned inputTex, unsigned presentTex, unsigned presentFbo,
                  unsigned w, unsigned h, double timeSeconds,
                  unsigned fullSceneTex) {
    if (!inputTex || !presentTex || !presentFbo || w == 0 || h == 0) return false;
    const Config& c = config();
    if (!anyVideoEffect(c)) return false;

    Engine& e = engine();
    {
        SavedGlState prep;
        if (!e.ensurePipeline(w, h)) {
            skkbot2::Logger::get().warn("ReShade: cannot allocate video pipeline {}x{}", w, h);
            return false;
        }
    }

    SavedGlState guard;
    preparePassesState();

    Pipeline pl(e, inputTex, static_cast<int>(w), static_cast<int>(h), timeSeconds);
    if (!pl.runChain(c)) {
        static bool s_warned = false;
        if (!s_warned) {
            s_warned = true;
            skkbot2::Logger::get().warn("ReShade: video chain failed (disabled for this run)");
        }
        return false;
    }

    if (fullSceneTex != 0) {
        if (!pl.overlayExcludePlayer(fullSceneTex, inputTex)) return false;
    }

    if (c.strength < 0.999f || c.compare) {
        const unsigned refTex = (fullSceneTex != 0) ? fullSceneTex : inputTex;
        if (!pl.applyCompareMix(refTex, c.strength, c.compare, c.comparePos,
                                c.compareShape, c.compareAngle)) return false;
    }

    if (!pl.presentTo(presentFbo, 0, 0, static_cast<int>(w), static_cast<int>(h))) {
        return false;
    }
    if (!e.loggedEnable) {
        e.loggedEnable = true;
        skkbot2::Logger::get().info("ReShade: video chain active {}x{}", w, h);
    }
    return true;
}

void beginVideoSceneCapture() {
    g_videoSceneCapture.store(true, std::memory_order_relaxed);
}
void endVideoSceneCapture() {
    g_videoSceneCapture.store(false, std::memory_order_relaxed);
}
bool videoSceneCaptureActive() {
    return g_videoSceneCapture.load(std::memory_order_relaxed);
}

bool shouldWrapLive() {
    if (g_inPass.load(std::memory_order_relaxed)) return false;
    if (g_videoSceneCapture.load(std::memory_order_relaxed)) return false;
    return g_liveActiveCache.load(std::memory_order_relaxed);
}

bool shouldWrapScene() {
    if (!config().globalScene) return false;
    return shouldWrapLive();
}

namespace {

bool isDescendantOf(CCNode* node, CCNode* ancestor) {
    if (!node || !ancestor) return false;
    for (CCNode* p = node->getParent(); p; p = p->getParent()) {
        if (p == ancestor) return true;
    }
    return false;
}

void appendPlayerNodes(PlayerObject* p, std::vector<CCNode*>& out) {
    if (!p) return;
    auto add = [&](CCNode* n) {
        if (!n) return;
        for (CCNode* existing : out) {
            if (existing == n) return;
        }
        out.push_back(n);
    };
    add(p);
    add(p->m_regularTrail);
    add(p->m_shipStreak);
    add(p->m_waveTrail);
    add(p->m_ghostTrail);
    add(p->m_swingFireMiddle);
    add(p->m_swingFireBottom);
    add(p->m_swingFireTop);
    add(p->m_dashFireSprite);
    add(p->m_dashSpritesContainer);
    add(p->m_robotFire);
    add(p->m_playerGroundParticles);
    add(p->m_trailingParticles);
    add(p->m_shipClickParticles);
    add(p->m_vehicleGroundParticles);
    add(p->m_ufoClickParticles);
    add(p->m_robotBurstParticles);
    add(p->m_dashParticles);
    add(p->m_swingBurstParticles1);
    add(p->m_swingBurstParticles2);
    add(p->m_landParticles0);
    add(p->m_landParticles1);
    if (p->m_particleSystems) {
        const unsigned count = p->m_particleSystems->count();
        for (unsigned i = 0; i < count; ++i) {
            add(static_cast<CCNode*>(p->m_particleSystems->objectAtIndex(i)));
        }
    }
}

static void collectVisiblePlayerNodes(bool includeDescendants, std::vector<CCNode*>& result) {
    result.clear();
    auto* layer = GJBaseGameLayer::get();
    if (!layer) return;
    PlayerObject* ps[2] = {layer->m_player1, layer->m_player2};
    static std::vector<CCNode*> all;
    all.clear();
    for (int i = 0; i < 2; ++i) appendPlayerNodes(ps[i], all);
    for (CCNode* n : all) {
        if (!n || !n->getParent() || !n->isVisible()) continue;
        if (includeDescendants) {
            bool dup = false;
            for (CCNode* e : result) if (e == n) { dup = true; break; }
            if (!dup) result.push_back(n);
        } else {
            bool covered = false;
            for (int i = 0; i < 2 && !covered; ++i) {
                if (ps[i] && ps[i] != n && isDescendantOf(n, ps[i])) covered = true;
            }
            if (!covered) result.push_back(n);
        }
    }
}

std::vector<CCNode*> g_hiddenExtraNodes;
std::vector<CCNode*> g_collectScratch;

}

int hidePlayers() {
    auto* layer = GJBaseGameLayer::get();
    if (!layer) return 0;
    int mask = 0;
    PlayerObject* ps[2] = {layer->m_player1, layer->m_player2};
    g_hiddenExtraNodes.clear();
    for (int i = 0; i < 2; ++i) {
        if (ps[i] && ps[i]->getParent() && ps[i]->isVisible()) {
            ps[i]->setVisible(false);
            mask |= (1 << i);
        }
    }
    collectVisiblePlayerNodes(false, g_collectScratch);
    for (CCNode* n : g_collectScratch) {
        if (n->isVisible()) {
            n->setVisible(false);
            g_hiddenExtraNodes.push_back(n);
        }
    }
    return mask;
}

void restorePlayers(int mask) {
    if (!mask && g_hiddenExtraNodes.empty()) return;
    auto* layer = GJBaseGameLayer::get();
    if (layer) {
        PlayerObject* ps[2] = {layer->m_player1, layer->m_player2};
        for (int i = 0; i < 2; ++i) {
            if ((mask & (1 << i)) && ps[i]) ps[i]->setVisible(true);
        }
    }
    for (CCNode* n : g_hiddenExtraNodes) {
        if (n) n->setVisible(true);
    }
    g_hiddenExtraNodes.clear();
}

struct ExcludeCaptureEntry {
    CCNode* node = nullptr;
    kmMat4 modelview{};
    kmMat4 projection{};
};

static std::atomic<bool> g_excludeCaptureActive{false};
static std::vector<CCNode*> g_excludeSkipNodes;
static std::vector<ExcludeCaptureEntry> g_excludeCaptured;

static void beginExcludeCapture() {
    collectVisiblePlayerNodes(false, g_excludeSkipNodes);
    g_excludeCaptured.clear();
    g_excludeCaptureActive.store(true, std::memory_order_relaxed);
}

static void endExcludeCapture() {
    g_excludeCaptureActive.store(false, std::memory_order_relaxed);
    g_excludeSkipNodes.clear();
}

bool excludeCaptureIntercept(CCNode* node) {
    if (!g_excludeCaptureActive.load(std::memory_order_relaxed) || !node) return false;
    bool match = false;
    for (CCNode* target : g_excludeSkipNodes) {
        if (target == node) { match = true; break; }
    }
    if (!match) return false;
    ExcludeCaptureEntry entry;
    entry.node = node;
    kmGLGetMatrix(KM_GL_MODELVIEW, &entry.modelview);
    kmGLGetMatrix(KM_GL_PROJECTION, &entry.projection);
    g_excludeCaptured.push_back(entry);
    return true;
}

static void replayExcludeCaptured(unsigned fbo, int w, int h) {
    if (g_excludeCaptured.empty()) return;

    kmMat4 savedModelview{}, savedProjection{};
    kmGLGetMatrix(KM_GL_MODELVIEW, &savedModelview);
    kmGLGetMatrix(KM_GL_PROJECTION, &savedProjection);

    const kmMat4 proj = g_excludeCaptured.front().projection;
    kmGLMatrixMode(KM_GL_PROJECTION);
    kmGLLoadMatrix(&proj);

    ccGLBindVAO(0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    ccGLUseProgram(0);
    glUseProgram(0);
    for (int i = 0; i < 3; ++i) {
        ccGLBindTexture2DN(static_cast<GLuint>(i), 0);
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    for (const ExcludeCaptureEntry& entry : g_excludeCaptured) {
        if (!entry.node) continue;
        kmGLMatrixMode(KM_GL_PROJECTION);
        kmGLLoadMatrix(&entry.projection);
        kmGLMatrixMode(KM_GL_MODELVIEW);
        kmGLLoadMatrix(&entry.modelview);
        entry.node->visit();
    }

    kmGLMatrixMode(KM_GL_PROJECTION);
    kmGLLoadMatrix(&savedProjection);
    kmGLMatrixMode(KM_GL_MODELVIEW);
    kmGLLoadMatrix(&savedModelview);
}

bool ensureAuxTarget(unsigned w, unsigned h, unsigned* outFbo, unsigned* outTex) {
    SavedGlState guard;
    Engine& e = engine();
    if (!Engine::makeTarget(e.captureFull, static_cast<int>(w), static_cast<int>(h))) {
        return false;
    }
    if (outFbo) *outFbo = e.captureFull.fbo;
    if (outTex) *outTex = e.captureFull.tex;
    return true;
}

void renderLive(const std::function<void()>& visitNext) {
    const Config& c = config();
    if (!shouldWrapLive()) {
        visitNext();
        return;
    }

    SavedGlState guard;
    const GLint callerFbo = guard.framebuffer;
    const GLint callerVx = guard.viewport[0];
    const GLint callerVy = guard.viewport[1];
    const int fullW = guard.viewport[2];
    const int fullH = guard.viewport[3];
    if (fullW <= 0 || fullH <= 0) {
        visitNext();
        return;
    }

    const bool exclude = c.excludePlayer;

    Engine& e = engine();
    if (!e.ensurePipeline(static_cast<unsigned>(fullW), static_cast<unsigned>(fullH)) ||
        !Engine::makeTarget(e.capture, fullW, fullH) ||
        (exclude && !Engine::makeTarget(e.captureFull, fullW, fullH))) {
        skkbot2::Logger::get().warn("ReShade: cannot allocate live pipeline {}x{}", fullW, fullH);
        visitNext();
        return;
    }

    auto captureScene = [&](Target& t) {
        ccGLBindVAO(0);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        ccGLUseProgram(0);
        glUseProgram(0);
        for (int i = 0; i < 3; ++i) {
            ccGLBindTexture2DN(static_cast<GLuint>(i), 0);
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glViewport(0, 0, fullW, fullH);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        ccGLBlendFunc(static_cast<GLenum>(guard.blendSrcRgb),
                      static_cast<GLenum>(guard.blendDstRgb));
        glBlendFuncSeparate(static_cast<GLenum>(guard.blendSrcRgb),
                            static_cast<GLenum>(guard.blendDstRgb),
                            static_cast<GLenum>(guard.blendSrcAlpha),
                            static_cast<GLenum>(guard.blendDstAlpha));
        glBlendEquationSeparate(static_cast<GLenum>(guard.blendEqRgb),
                                static_cast<GLenum>(guard.blendEqAlpha));
        if (guard.blend == GL_TRUE) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);

        g_inPass.store(true, std::memory_order_relaxed);
        visitNext();
        g_inPass.store(false, std::memory_order_relaxed);
    };

    if (exclude) {
        captureScene(e.captureFull);
        beginExcludeCapture();
        captureScene(e.capture);
        endExcludeCapture();
        g_excludeCaptured.clear();
    } else {
        captureScene(e.capture);
    }

    preparePassesState();
    Pipeline pl(e, e.capture.tex, fullW, fullH, wallSeconds());
    if (!pl.runChain(c)) {
        static bool s_warned = false;
        if (!s_warned) {
            s_warned = true;
            skkbot2::Logger::get().warn("ReShade: live chain failed (presenting unprocessed frame)");
        }
        const unsigned fallbackTex = exclude ? e.captureFull.tex : e.capture.tex;
        Pipeline fallback(e, fallbackTex, fullW, fullH, wallSeconds());
        fallback.presentTo(static_cast<unsigned>(callerFbo), callerVx,
                           callerVy, fullW, fullH);
        return;
    }

    if (exclude) {
        if (!pl.overlayExcludePlayer(e.captureFull.tex, e.capture.tex)) {
            static bool s_overlayWarned = false;
            if (!s_overlayWarned) {
                s_overlayWarned = true;
                skkbot2::Logger::get().warn(
                    "ReShade: exclude-player diff composite failed (player left processed)");
            }
        }
    }

    if (c.strength < 0.999f || c.compare) {
        const unsigned refTex = exclude ? e.captureFull.tex : e.capture.tex;
        pl.applyCompareMix(refTex, c.strength, c.compare, c.comparePos,
                           c.compareShape, c.compareAngle);
    }

    if (!pl.presentTextureTo(pl.curTex, static_cast<unsigned>(callerFbo), callerVx,
                             callerVy, fullW, fullH)) {
        return;
    }

    if (!e.loggedEnable) {
        e.loggedEnable = true;
        skkbot2::Logger::get().info("ReShade: live chain active {}x{}", fullW, fullH);
    }
}

void resetResources() {
    SavedGlState guard;
    engine().destroyAll();
}

}
}
}
