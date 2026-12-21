#include "core/rng_lock.hpp"
#include "version_offsets.hpp"
#include "skkBot.hpp"
#include "skc/skc_bot.hpp"
#include "skc/skc_rng.hpp"

#include <Geode/Geode.hpp>
#include <logger/logger.hpp>

#ifdef GEODE_IS_WINDOWS
#include <safetyhook.hpp>
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace skk {


uint64_t* gdPrimaryRng() {
    return reinterpret_cast<uint64_t*>(
        geode::base::get() + skk::offsets::kRngPrimaryGlobalRva);
}

uint64_t* gdTeleportRng() {
    return reinterpret_cast<uint64_t*>(
        geode::base::get() + skk::offsets::kRngTeleportGlobalRva);
}

#ifdef GEODE_IS_WINDOWS
namespace {
template <typename T>
T* resolveRipGlobalFromSite(const skk::offsets::Site& site, size_t dispOffset,
                            size_t instrEndOffset, uintptr_t expectedRva) {
    auto* base = reinterpret_cast<uint8_t*>(geode::base::get());
    const size_t size = skk::offsets::moduleSizeOf(base);
    if (!base || size == 0) return nullptr;
    auto addr = skk::offsets::resolve(site, base, size);
    if (!addr) {
        skkbot2::log::warn("[RNG] '{}' signature not found — guard disabled", site.name);
        return nullptr;
    }
    const size_t off = *addr - reinterpret_cast<uintptr_t>(base);
    if (off + instrEndOffset > size || dispOffset + 4 > instrEndOffset) return nullptr;
    int32_t rel = 0;
    std::memcpy(&rel, base + off + dispOffset, sizeof(rel));
    const uintptr_t targetRva = static_cast<uintptr_t>(
        static_cast<intptr_t>(off + instrEndOffset) + rel);
    if (targetRva + sizeof(T) > size) return nullptr;
    if (targetRva != expectedRva) {
        skkbot2::log::warn(
            "[RNG] '{}' target moved: 0x{:X} (expected 0x{:X})",
            site.name, targetRva, expectedRva);
    }
    return reinterpret_cast<T*>(base + targetRva);
}
}
#endif

int32_t* gdUniqueIdCounter() {
#ifdef GEODE_IS_WINDOWS
    static int32_t* const ptr = resolveRipGlobalFromSite<int32_t>(
        skk::offsets::kUniqueIdCounterSite, 5, 9,
        skk::offsets::kUniqueIdCounterGlobalRva);
    return ptr;
#else
    return nullptr;
#endif
}

uint64_t* gdVarianceGenerator() {
#ifdef GEODE_IS_WINDOWS
    static uint64_t* const ptr = resolveRipGlobalFromSite<uint64_t>(
        skk::offsets::kVarianceGeneratorSite, 10, 18,
        skk::offsets::kVarianceGeneratorGlobalRva);
    return ptr;
#else
    return nullptr;
#endif
}


TripleRngState captureTripleRng() {
    TripleRngState s;
    s.primary   = *gdPrimaryRng();
    s.teleport  = *gdTeleportRng();
    return s;
}

void restoreTripleRng(TripleRngState const& state) {
    *gdPrimaryRng()   = state.primary;
    *gdTeleportRng()  = state.teleport;
    pinTripleSeedAtReset(state.primary, state.teleport);
}


uint64_t currentAttemptSeed() {
    auto& bot = skk::skc::Bot::get();
    if (bot.isRecording() || bot.isPlaying()) {
        if (bot.getMacro().rngSeed != 0) {
            return bot.getMacro().rngSeed;
        }
        return skk::skc::kSkcLayerSeed;
    }
    if (auto* engine = ReplayEngine::get()) {
        return engine->macroSetupSeed();
    }
    return skk::skc::kSkcLayerSeed;
}

namespace {
    std::vector<AdvRandEntry> g_advRandom;
}

void advRandomRegister(uint64_t* statePtr, int uniqueID) {
    if (!statePtr) return;
    for (auto const& e : g_advRandom) {
        if (e.statePtr == statePtr) return;
    }
    g_advRandom.push_back({statePtr, uniqueID});
}

void advRandomReseed(uint64_t seedBase) {
    skkbot2::log::info("[RNG] advRandomReseed seedBase={:#x} entries={}", seedBase, g_advRandom.size());
    for (auto& e : g_advRandom) {
        if (e.statePtr) {
            *e.statePtr = seedBase ^ (static_cast<uint64_t>(e.uniqueID) * 2137ULL);
        }
    }
}

void advRandomRestore(std::vector<uint64_t> const& savedStates) {
    size_t count = std::min(g_advRandom.size(), savedStates.size());
    skkbot2::log::info("[RNG] advRandomRestore saved={} registered={} applied={}", savedStates.size(), g_advRandom.size(), count);
    for (size_t i = 0; i < count; ++i) {
        if (g_advRandom[i].statePtr) {
            *g_advRandom[i].statePtr = savedStates[i];
        }
    }
}

std::vector<uint64_t> advRandomCapture() {
    std::vector<uint64_t> result;
    result.reserve(g_advRandom.size());
    for (auto const& e : g_advRandom) {
        result.push_back(e.statePtr ? *e.statePtr : 0);
    }
    return result;
}

void advRandomClear() {
    g_advRandom.clear();
}

uint64_t advRandomBase(uint32_t seedSalt, int currentProgress) {
    std::mt19937 mixer(static_cast<unsigned>(seedSalt + currentProgress));
    std::uniform_int_distribution<uint64_t> dist(10000, 999999999);
    return static_cast<uint32_t>(dist(mixer));
}

void advRandomReseedAt(uint32_t seedSalt, int currentProgress) {
    advRandomReseed(advRandomBase(seedSalt, currentProgress));
}

void regenerateVarianceFromSeed(uint64_t seed, float* table, size_t count) {
    uint64_t s = seed;
    for (size_t i = 0; i < count; ++i) {
        table[i] = static_cast<float>(s & 0xFFFF) / 32768.0f - 1.0f;
        s = lcgAdvance(s);
    }
}


#ifdef GEODE_IS_WINDOWS

namespace {
    SafetyHookMid g_teleportHook;
    SafetyHookMid g_shakeHooks[4];
    bool g_rngHooksInstalled = false;

    uint64_t g_teleportState = 0;

    uint64_t g_shakeState = 0;

    void teleportMidhook(safetyhook::Context& ctx) {
        g_teleportState = lcgAdvance(g_teleportState);
        ctx.rax = static_cast<uintptr_t>(lcgOutput(g_teleportState));
    }

    void shakeRandomMidhook(safetyhook::Context& ctx) {
        g_shakeState = lcgAdvance(g_shakeState);
        ctx.rax = static_cast<uintptr_t>(lcgOutput(g_shakeState));
        ctx.rip += 6;
    }

    void syncMidhookFromGlobals() {
        g_teleportState = *gdTeleportRng();
    }

    void syncGlobalsFromMidhook() {
        *gdTeleportRng() = g_teleportState;
    }
}

bool installRngMidhooks() {
    if (g_rngHooksInstalled) return true;

    auto* base = reinterpret_cast<uint8_t*>(geode::base::get());
    if (!base) {
        skkbot2::log::warn("rng midhooks: base address unavailable");
        return false;
    }
#ifdef GEODE_IS_WINDOWS
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const size_t moduleSize = static_cast<size_t>(nt->OptionalHeader.SizeOfImage);
#else
    const size_t moduleSize = 0;
#endif

    auto tryHook = [&](const skk::offsets::Site& site,
                       SafetyHookMid& hook,
                       void (*callback)(safetyhook::Context&)) -> bool {
#ifdef GEODE_IS_WINDOWS
        auto addr = skk::offsets::resolve(site, base, moduleSize);
        if (!addr) {
            skkbot2::log::warn("rng midhooks: {} не резолвится (RVA 0x{:X}, сигнатура не совпала) - пропущен",
                               site.name, site.rva);
            return false;
        }
        try {
            hook = safetyhook::create_mid(*addr, callback);
        } catch (...) {
            skkbot2::log::warn("rng midhooks: {} at +0x{:X} threw", site.name, site.rva);
            return false;
        }
        if (!hook) {
            skkbot2::log::warn("rng midhooks: {} at +0x{:X} failed", site.name, site.rva);
            return false;
        }
        return true;
#else
        (void)site; (void)hook; (void)callback;
        return false;
#endif
    };

    bool ok = true;
    ok &= tryHook(skk::offsets::kRngTeleport, g_teleportHook, teleportMidhook);

    ok &= tryHook(skk::offsets::kRngShake1, g_shakeHooks[0], shakeRandomMidhook);
    ok &= tryHook(skk::offsets::kRngShake2, g_shakeHooks[1], shakeRandomMidhook);
    ok &= tryHook(skk::offsets::kRngShake3, g_shakeHooks[2], shakeRandomMidhook);
    ok &= tryHook(skk::offsets::kRngShake4, g_shakeHooks[3], shakeRandomMidhook);

    if (!ok) {
        skkbot2::log::warn("rng midhooks: some hooks failed - teleport lock degraded");
    }

    g_rngHooksInstalled = true;
    skkbot2::log::info("rng midhooks installed: teleport + 4 shake rand() sites (SKK and SKC)");
    return ok;
}

void pinTripleSeedAtReset(uint64_t primary, uint64_t teleport) {
    *gdPrimaryRng()   = primary;
    *gdTeleportRng()  = teleport;

    g_teleportState = teleport;
    g_shakeState = primary & 0x7FFFULL;
}

void applyRngBoundaryReseed(uint64_t primary, uint64_t teleport,
                            uint32_t seedSalt, int progress,
                            std::vector<uint64_t> const& advRandStates) {
    pinTripleSeedAtReset(primary, teleport);

    if (!advRandStates.empty()) {
        advRandomRestore(advRandStates);
    } else if (progress >= 0) {
        advRandomReseedAt(seedSalt, progress);
    }
}

void syncMidhookFromGlobals();
void syncGlobalsFromMidhook();

uint64_t shakeStateGet() { return g_shakeState; }
void shakeStateSet(uint64_t state) { g_shakeState = state; }

#else
bool installRngMidhooks() { return false; }
void pinTripleSeedAtReset(uint64_t primary, uint64_t teleport) {
    *gdPrimaryRng()   = primary;
    *gdTeleportRng()  = teleport;
}
void applyRngBoundaryReseed(uint64_t primary, uint64_t teleport,
                            uint32_t seedSalt, int progress,
                            std::vector<uint64_t> const& advRandStates) {
    pinTripleSeedAtReset(primary, teleport);
    if (!advRandStates.empty()) {
        advRandomRestore(advRandStates);
    } else if (progress >= 0) {
        advRandomReseedAt(seedSalt, progress);
    }
}
uint64_t shakeStateGet() { return 0; }
void shakeStateSet(uint64_t) {}
#endif
}
