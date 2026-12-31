
#include <Geode/Geode.hpp>
#include "logger/logger.hpp"
#include "version_offsets.hpp"

#ifdef GEODE_IS_WINDOWS
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

using namespace geode::prelude;

namespace {

constexpr size_t kUpdateColorSize = 0xD3;
constexpr uint64_t kUpdateColorHash = 0xedc7e94f912bb1d2ull;

static_assert(offsetof(CCSprite, _displayedOpacity) == 0x148);
static_assert(offsetof(CCSprite, _displayedColor) == 0x14a);
static_assert(offsetof(CCSprite, m_sQuad) == 0x1cc);
static_assert(offsetof(CCSprite, m_bOpacityModifyRGB) == 0x22c);

uint64_t fnv1a64(std::span<const uint8_t> bytes) {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint8_t b : bytes) {
        hash = (hash ^ b) * 0x100000001b3ull;
    }
    return hash;
}

void fastUpdateColor(CCSprite* sprite) {
    const uint8_t a = sprite->_displayedOpacity;
    const auto rgb = sprite->_displayedColor;
    ccColor4B color{rgb.r, rgb.g, rgb.b, a};
    if (sprite->m_bOpacityModifyRGB && a != 255) {
        color.r = static_cast<uint8_t>(rgb.r * a / 255);
        color.g = static_cast<uint8_t>(rgb.g * a / 255);
        color.b = static_cast<uint8_t>(rgb.b * a / 255);
    }
    auto& quad = sprite->m_sQuad;
    quad.bl.colors = quad.br.colors = quad.tl.colors = quad.tr.colors = color;
    if (!sprite->m_pobBatchNode) return;
    if (sprite->m_uAtlasIndex == UINT_MAX) {
        sprite->setDirty(true);
    } else {
        sprite->m_pobTextureAtlas->updateQuad(&quad, sprite->m_uAtlasIndex);
    }
}

void installUpdateColorFastPath() {
    auto* cocosBase = reinterpret_cast<uint8_t*>(geode::base::getCocos());
    const size_t cocosSize = skk::offsets::moduleSizeOf(cocosBase);
    if (!cocosBase || cocosSize == 0) {
        skkbot2::log::warn("[OPT] CCSprite::updateColor skipped: libcocos2d.dll base/size unavailable");
        return;
    }
    auto const off = skk::offsets::rvaOf(skk::offsets::kCocosSpriteUpdateColor, cocosBase, cocosSize);
    if (!off || *off + kUpdateColorSize > cocosSize) {
        geode::log::warn("[OPT] CCSprite::updateColor skipped: signature mismatch");
        skkbot2::log::warn("[OPT] CCSprite::updateColor skipped: signature mismatch");
        return;
    }
    uint8_t* target = cocosBase + *off;
    const uint64_t hash = fnv1a64(std::span<const uint8_t>(target, kUpdateColorSize));
    if (hash != kUpdateColorHash) {
        skkbot2::log::warn("[OPT] CCSprite::updateColor skipped: FNV-1a mismatch (got {:#x})", hash);
        return;
    }

    std::array<uint8_t, 14> jmpBytes{0xff, 0x25, 0, 0, 0, 0};
    const auto dest = reinterpret_cast<uintptr_t>(&fastUpdateColor);
    std::memcpy(jmpBytes.data() + 6, &dest, sizeof(dest));

    auto res = Mod::get()->patch(target, jmpBytes);
    if (res.isOk()) {
        geode::log::info("[OPT] CCSprite::updateColor fast-path installed (Feather GPL-3.0)");
        skkbot2::log::info("[OPT] CCSprite::updateColor fast-path installed (Feather GPL-3.0)");
    } else {
        geode::log::warn("[OPT] CCSprite::updateColor patch failed: {}", res.unwrapErr());
        skkbot2::log::warn("[OPT] CCSprite::updateColor patch failed: {}", res.unwrapErr());
    }
}

}

$on_mod(Loaded) {
    installUpdateColorFastPath();
}

#endif // GEODE_IS_WINDOWS
