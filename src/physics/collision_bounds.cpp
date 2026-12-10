#include "physics/collision_bounds.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstdint>
#include <cstring>

#include "logger/logger.hpp"
#include "version_offsets.hpp"
#include "core/memory_patch.hpp"

#ifdef GEODE_IS_WINDOWS
#include <Windows.h>

using namespace geode::prelude;

namespace skk {
namespace {
struct RawCodePatch {
    uintptr_t addr = 0;
    std::vector<uint8_t> original;
    std::vector<uint8_t> patched;
    bool installed = false;
};
static RawCodePatch g_collisionBoundsPatch;

constexpr size_t kPatchSize = 0x53;

constexpr std::array<uint8_t, 4> kMinXCode{0xF3, 0x0F, 0x10, 0x01};
constexpr std::array<uint8_t, 9> kMaxXCode{0xF3, 0x0F, 0x10, 0x41, 0x08, 0xF3, 0x0F, 0x58, 0x01};
constexpr std::array<uint8_t, 5> kMinYCode{0xF3, 0x0F, 0x10, 0x41, 0x04};
constexpr std::array<uint8_t, 10> kMaxYCode{0xF3, 0x0F, 0x10, 0x41, 0x0C, 0xF3, 0x0F, 0x58, 0x41, 0x04};

bool verifyGetterBytes(HMODULE cocosMod, const char* symbol, uintptr_t iatTarget,
                       const uint8_t* expected, size_t expectedLen) {
    FARPROC proc = GetProcAddress(cocosMod, symbol);
    if (!proc) return false;
    const uintptr_t procAddr = reinterpret_cast<uintptr_t>(proc);
    if (procAddr != iatTarget) return false;
    const auto* bytes = reinterpret_cast<const uint8_t*>(procAddr);
    return std::memcmp(bytes, expected, expectedLen) == 0 && bytes[expectedLen] == 0xC3;
}

uintptr_t readRipTarget(uintptr_t dispAddr) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(dispAddr), sizeof(disp));
    return dispAddr + 4 + static_cast<intptr_t>(disp);
}

std::array<uint8_t, kPatchSize> buildBoundsPatch(uintptr_t siteAddr, uintptr_t notTouchingAddr) {
    std::array<uint8_t, kPatchSize> patch{};
    patch.fill(0x90);
    size_t len = 0;

    auto append = [&](const uint8_t* data, size_t n) {
        std::memcpy(patch.data() + len, data, n);
        len += n;
    };
    auto jumpIfOutside = [&]() {
        const uint8_t jaOpcode[2]{0x0F, 0x87};
        append(jaOpcode, 2);
        const int32_t rel = static_cast<int32_t>(
            static_cast<intptr_t>(notTouchingAddr) -
            static_cast<intptr_t>(siteAddr + len + 4));
        std::memcpy(patch.data() + len, &rel, 4);
        len += 4;
    };

    const uint8_t leaRcx[5]{0x48, 0x8D, 0x4C, 0x24, 0x40};
    const uint8_t cmpXmm0Xmm7[3]{0x0F, 0x2F, 0xC7};
    const uint8_t cmpXmm8Xmm0[4]{0x44, 0x0F, 0x2F, 0xC0};
    const uint8_t cmpXmm0Xmm9[4]{0x41, 0x0F, 0x2F, 0xC1};
    const uint8_t cmpXmm10Xmm0[4]{0x44, 0x0F, 0x2F, 0xD0};

    append(leaRcx, sizeof(leaRcx));
    append(kMinXCode.data(), kMinXCode.size());
    append(cmpXmm0Xmm7, sizeof(cmpXmm0Xmm7));
    jumpIfOutside();

    append(kMaxXCode.data(), kMaxXCode.size());
    append(cmpXmm8Xmm0, sizeof(cmpXmm8Xmm0));
    jumpIfOutside();

    append(kMinYCode.data(), kMinYCode.size());
    append(cmpXmm0Xmm9, sizeof(cmpXmm0Xmm9));
    jumpIfOutside();

    append(kMaxYCode.data(), kMaxYCode.size());
    append(cmpXmm10Xmm0, sizeof(cmpXmm10Xmm0));
    jumpIfOutside();

    return patch;
}

}

bool installCollisionBoundsOpt() {
    auto* gdBase = reinterpret_cast<uint8_t*>(geode::base::get());
    if (!gdBase) return false;
    const size_t gdSize = skk::offsets::moduleSizeOf(gdBase);
    auto resolved = skk::offsets::resolve(skk::offsets::kCollisionBoundsCheckSite, gdBase, gdSize);
    if (!resolved) {
        skkbot2::log::warn("[PHYS] collision_bounds: сайт 0x{:X} не резолвится — оптимизация отключена",
                           skk::offsets::kCollisionBoundsCheckSite.rva);
        return false;
    }

    HMODULE cocosMod = reinterpret_cast<HMODULE>(geode::base::getCocos());
    if (!cocosMod) {
        skkbot2::log::warn("[PHYS] collision_bounds: libcocos2d.dll недоступен");
        return false;
    }

    const uintptr_t site = *resolved;
    const uintptr_t iatMinX = *reinterpret_cast<const uintptr_t*>(readRipTarget(site + 7));
    const uintptr_t iatMaxX = *reinterpret_cast<const uintptr_t*>(readRipTarget(site + 27));
    const uintptr_t iatMinY = *reinterpret_cast<const uintptr_t*>(readRipTarget(site + 48));
    const uintptr_t iatMaxY = *reinterpret_cast<const uintptr_t*>(readRipTarget(site + 69));

    if (!verifyGetterBytes(cocosMod, "?getMinX@CCRect@cocos2d@@QEBAMXZ", iatMinX, kMinXCode.data(), kMinXCode.size()) ||
        !verifyGetterBytes(cocosMod, "?getMaxX@CCRect@cocos2d@@QEBAMXZ", iatMaxX, kMaxXCode.data(), kMaxXCode.size()) ||
        !verifyGetterBytes(cocosMod, "?getMinY@CCRect@cocos2d@@QEBAMXZ", iatMinY, kMinYCode.data(), kMinYCode.size()) ||
        !verifyGetterBytes(cocosMod, "?getMaxY@CCRect@cocos2d@@QEBAMXZ", iatMaxY, kMaxYCode.data(), kMaxYCode.size())) {
        skkbot2::log::warn("[PHYS] collision_bounds: байты/IAT CCRect-геттеров изменены — оптимизация отключена");
        return false;
    }

    const uintptr_t notTouching = readRipTarget(site + 16);
    const auto bytes = buildBoundsPatch(site, notTouching);
    g_collisionBoundsPatch.addr = site;
    g_collisionBoundsPatch.original.resize(bytes.size());
    std::memcpy(g_collisionBoundsPatch.original.data(), reinterpret_cast<void*>(site), bytes.size());
    g_collisionBoundsPatch.patched.assign(bytes.begin(), bytes.end());
    if (!skk::mem::patchBytes(site, bytes.data(), bytes.size())) {
        skkbot2::log::warn("[PHYS] collision_bounds: raw byte patch failed (VirtualProtect/memcpy)");
        g_collisionBoundsPatch.original.clear();
        g_collisionBoundsPatch.patched.clear();
        return false;
    }
    g_collisionBoundsPatch.installed = true;
    skkbot2::log::info("[PHYS] collision_bounds inline patch enabled (site=+0x{:X} -> +0x{:X})",
                       site - reinterpret_cast<uintptr_t>(gdBase),
                       notTouching - reinterpret_cast<uintptr_t>(gdBase));
    return true;
}

void restoreCollisionBoundsOpt() {
    if (!g_collisionBoundsPatch.installed) return;
    (void)skk::mem::patchBytes(g_collisionBoundsPatch.addr,
                               g_collisionBoundsPatch.original.data(),
                               g_collisionBoundsPatch.original.size());
    g_collisionBoundsPatch.installed = false;
}

}

#else
namespace skk {
bool installCollisionBoundsOpt() { return false; }
void restoreCollisionBoundsOpt() {}
}
#endif
