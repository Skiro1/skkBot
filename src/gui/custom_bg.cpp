#include "custom_bg.hpp"
#include "gif_decoder.hpp"

#include "../core/paths.hpp"
#include "../utils.hpp"
#include "../logger/logger.hpp"

#include <Geode/Geode.hpp>
#include <cocos2d.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

using namespace geode::prelude;

namespace skkbot2::gui::custom_bg {
namespace {

struct State {
    std::string selected;
    std::string loadedName;
    Ref<cocos2d::CCTexture2D> texture;
    float texW = 0.f;
    float texH = 0.f;
    bool triedLoad = false;
    FitMode mode = FitMode::Fill;
    AlignMode align = AlignMode::Center;
    float rotationDeg = 0.f;

    Ref<cocos2d::CCTexture2D> rotatedTexture;
    float rotTexW = 0.f;
    float rotTexH = 0.f;
    float rotCacheDeg = -9999.f;
    std::string rotCacheName;
    std::vector<unsigned char> sourcePixels;
    int srcW = 0;
    int srcH = 0;

    Ref<cocos2d::CCTexture2D> tiledTexture;
    int tiledBakeW = 0;
    int tiledBakeH = 0;
    float tiledCacheRot = -9999.f;
    AlignMode tiledCacheAlign = AlignMode::Center;
    std::string tiledCacheName;
    int tiledCacheDiv = 1;

    bool isGif = false;
    std::vector<gif::Frame> gifFrames;
    int gifLoop = -1;
    int gifCur = -1;
    int frameSerial = 0;
    double animStart = -1.0;
    size_t gifTexBudgetPx = 64ull * 1024ull * 1024ull;
    std::vector<Ref<cocos2d::CCTexture2D>> frameTex;

    const unsigned char* livePixels() const {
        if (isGif) {
            if (gifCur >= 0 && gifCur < (int)gifFrames.size())
                return gifFrames[(size_t)gifCur].rgba.data();
            return nullptr;
        }
        return sourcePixels.empty() ? nullptr : sourcePixels.data();
    }

    std::string cacheKey() const {
        return loadedName + "#" + std::to_string(frameSerial);
    }
};

State& s() {
    static State st;
    return st;
}

std::string lowerExt(std::filesystem::path const& p) {
    auto ext = skk::pathToUtf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

bool isImageExt(std::string const& ext) {
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
           ext == ".gif";
}

std::vector<cocos2d::CCTexture2D*> g_pendingRelease;
size_t g_releasedTotal = 0;

void scheduleRelease(cocos2d::CCTexture2D* t) {
    if (t) g_pendingRelease.push_back(t);
}

void flushPendingRelease() {
    if (g_pendingRelease.empty()) return;
    const size_t n = g_pendingRelease.size();
    g_releasedTotal += n;
    if (n >= 8) {
        skkbot2::log::info("Custom BG: released {} textures (total {})", n, g_releasedTotal);
    }
    for (auto* t : g_pendingRelease) t->release();
    g_pendingRelease.clear();
}

void dropMainTexture(State& st) {
    if (st.isGif) {
        st.texture = nullptr;
    } else {
        scheduleRelease(st.texture.take());
    }
}

void clearGifState(State& st) {
    st.isGif = false;
    st.gifFrames.clear();
    for (auto& t : st.frameTex) scheduleRelease(t.take());
    st.frameTex.clear();
    st.gifLoop = -1;
    st.gifCur = -1;
    st.animStart = -1.0;
    st.gifTexBudgetPx = 64ull * 1024ull * 1024ull;
    st.frameSerial++;
}

void unloadTexture() {
    auto& st = s();
    dropMainTexture(st);
    st.texW = 0.f;
    st.texH = 0.f;
    st.loadedName.clear();
    st.triedLoad = false;
    scheduleRelease(st.rotatedTexture.take());
    st.rotTexW = 0.f;
    st.rotTexH = 0.f;
    st.rotCacheDeg = -9999.f;
    st.rotCacheName.clear();
    st.sourcePixels.clear();
    st.srcW = 0;
    st.srcH = 0;
    scheduleRelease(st.tiledTexture.take());
    st.tiledBakeW = 0;
    st.tiledBakeH = 0;
    st.tiledCacheRot = -9999.f;
    st.tiledCacheName.clear();
    st.tiledCacheDiv = 1;
    clearGifState(st);
}

cocos2d::CCTexture2D* makeTexture(const unsigned char* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return nullptr;
    auto* tex = new cocos2d::CCTexture2D();
    if (tex && tex->initWithData(rgba,
                                 cocos2d::kCCTexture2DPixelFormat_RGBA8888,
                                 (unsigned int)w, (unsigned int)h,
                                 cocos2d::CCSize((float)w, (float)h))) {
        return tex;
    }
    CC_SAFE_DELETE(tex);
    return nullptr;
}

cocos2d::CCTexture2D* gifFrameTexture(State& st, int idx) {
    if (idx < 0 || idx >= (int)st.gifFrames.size()) return nullptr;
    auto& slot = st.frameTex[(size_t)idx];
    if (slot) return slot;
    if (st.srcW <= 0 || st.srcH <= 0) return nullptr;
    const auto& fr = st.gifFrames[(size_t)idx];
    if (fr.rgba.size() < (size_t)st.srcW * (size_t)st.srcH * 4) return nullptr;

    const size_t framePx = (size_t)st.srcW * (size_t)st.srcH;
    size_t maxCached = st.gifTexBudgetPx / std::max<size_t>(framePx, 1);
    if (maxCached < 1) maxCached = 1;
    size_t cached = 0;
    for (auto const& t : st.frameTex) if (t) ++cached;
    const bool evict = cached >= maxCached;

    auto* tex = makeTexture(fr.rgba.data(), st.srcW, st.srcH);
    if (!tex) {
        skkbot2::log::warn("Custom BG: failed to upload GIF frame {}", idx);
        return nullptr;
    }
    if (evict) {
        for (size_t i = 0; i < st.frameTex.size(); ++i) {
            if ((int)i == idx) continue;
            if (st.frameTex[i].data() == st.texture.data()) continue;
            scheduleRelease(st.frameTex[i].take());
        }
    }
    slot = tex;
    tex->release();
    return tex;
}

bool setFrame(State& st, int idx) {
    if (idx == st.gifCur) return true;
    auto* tex = gifFrameTexture(st, idx);
    if (!tex) return false;
    st.gifCur = idx;
    st.frameSerial++;
    st.texture = tex;
    st.texW = (float)st.srcW;
    st.texH = (float)st.srcH;
    return true;
}

void advanceGif(State& st) {
    if (!st.isGif || st.gifFrames.size() < 2) return;
    int totalMs = 0;
    for (auto const& f : st.gifFrames) totalMs += f.delayMs;
    if (totalMs <= 0) return;

    const double now = ImGui::GetTime();
    if (st.animStart < 0.0) st.animStart = now;
    const double raw = now - st.animStart;
    if (raw < 0.0) return;
    const double totalSec = totalMs / 1000.0;
    const int last = (int)st.gifFrames.size() - 1;

    int idx = 0;
    const int cycle = (int)(raw / totalSec);
    if (st.gifLoop > 0 && cycle >= st.gifLoop) {
        idx = last;
    } else {
        double t = raw - (double)cycle * totalSec;
        double acc = 0.0;
        for (int i = 0; i <= last; ++i) {
            acc += st.gifFrames[(size_t)i].delayMs / 1000.0;
            if (t < acc) {
                idx = i;
                break;
            }
            idx = i;
        }
    }
    if (idx != st.gifCur) setFrame(st, idx);
}

}

void init() {
    std::error_code ec;
    std::filesystem::create_directories(imagesDir(), ec);
}

void shutdown() {
    unloadTexture();
    s().selected.clear();
}

std::filesystem::path imagesDir() {
    return skkbot2::paths::backgrounds();
}

std::string const& selectedName() {
    return s().selected;
}

bool hasImage() {
    return static_cast<bool>(s().texture);
}

void setSelectedName(std::string const& name) {
    auto& st = s();
    if (st.selected == name) return;
    st.selected = name;
    unloadTexture();
}

char const* fitModeLabel(FitMode mode) {
    switch (mode) {
        case FitMode::Fill: return "Fill";
        case FitMode::Fit: return "Fit";
        case FitMode::Stretch: return "Stretch";
        case FitMode::Center: return "Center";
        case FitMode::Tile: return "Tile";
        default: return "Fill";
    }
}

std::string fitModeToString(FitMode mode) {
    return fitModeLabel(mode);
}

FitMode fitModeFromString(std::string const& v) {
    if (v == "Fit" || v == "Contain") return FitMode::Fit;
    if (v == "Stretch") return FitMode::Stretch;
    if (v == "Center") return FitMode::Center;
    if (v == "Tile") return FitMode::Tile;
    return FitMode::Fill;
}

void setFitMode(FitMode mode) { s().mode = mode; }
FitMode fitMode() { return s().mode; }

char const* alignModeLabel(AlignMode mode) {
    switch (mode) {
        case AlignMode::Center: return "C";
        case AlignMode::Top: return "T";
        case AlignMode::Bottom: return "B";
        case AlignMode::Left: return "L";
        case AlignMode::Right: return "R";
        case AlignMode::TopLeft: return "TL";
        case AlignMode::TopRight: return "TR";
        case AlignMode::BottomLeft: return "BL";
        case AlignMode::BottomRight: return "BR";
        default: return "C";
    }
}
std::string alignModeToString(AlignMode mode) {
    switch (mode) {
        case AlignMode::Center: return "Center";
        case AlignMode::Top: return "Top";
        case AlignMode::Bottom: return "Bottom";
        case AlignMode::Left: return "Left";
        case AlignMode::Right: return "Right";
        case AlignMode::TopLeft: return "TopLeft";
        case AlignMode::TopRight: return "TopRight";
        case AlignMode::BottomLeft: return "BottomLeft";
        case AlignMode::BottomRight: return "BottomRight";
        default: return "Center";
    }
}
AlignMode alignModeFromString(std::string const& v) {
    if (v == "Top") return AlignMode::Top;
    if (v == "Bottom") return AlignMode::Bottom;
    if (v == "Left") return AlignMode::Left;
    if (v == "Right") return AlignMode::Right;
    if (v == "TopLeft") return AlignMode::TopLeft;
    if (v == "TopRight") return AlignMode::TopRight;
    if (v == "BottomLeft") return AlignMode::BottomLeft;
    if (v == "BottomRight") return AlignMode::BottomRight;
    return AlignMode::Center;
}
void setAlignMode(AlignMode mode) { s().align = mode; }
AlignMode alignMode() { return s().align; }

void setRotationDeg(float deg) {
    while (deg >= 360.f) deg -= 360.f;
    while (deg < 0.f) deg += 360.f;
    s().rotationDeg = deg;
}
float rotationDeg() { return s().rotationDeg; }

std::vector<std::string> listImages() {
    std::vector<std::string> out;
    std::error_code ec;
    auto dir = imagesDir();
    std::filesystem::create_directories(dir, ec);
    if (!std::filesystem::exists(dir, ec)) return out;
    for (auto const& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        if (!isImageExt(lowerExt(entry.path()))) continue;
        out.push_back(skk::pathToUtf8(entry.path().filename()));
    }
    std::sort(out.begin(), out.end(), [](std::string const& a, std::string const& b) {
        auto la = a; auto lb = b;
        std::transform(la.begin(), la.end(), la.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        std::transform(lb.begin(), lb.end(), lb.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        if (la != lb) return la < lb;
        return a < b;
    });
    return out;
}

void reloadIfNeeded() {
    auto& st = s();
    if (st.selected.empty() && st.texture) unloadTexture();
}

static void ensureRotatedTexture(State& st) {
    float rot = st.rotationDeg;
    while (rot >= 360.f) rot -= 360.f;
    while (rot < 0.f) rot += 360.f;
    if (std::fabs(rot) < 0.01f) {
        scheduleRelease(st.rotatedTexture.take());
        st.rotCacheDeg = 0.f;
        st.rotCacheName = st.cacheKey();
        st.rotTexW = st.texW;
        st.rotTexH = st.texH;
        return;
    }
    if (st.rotatedTexture && std::fabs(st.rotCacheDeg - rot) < 0.01f &&
        st.rotCacheName == st.cacheKey()) {
        return;
    }
    const unsigned char* px = st.livePixels();
    if (!px || st.srcW <= 0 || st.srcH <= 0) return;

    const float rad = rot * 3.14159265358979323846f / 180.0f;
    float ca = std::cos(rad);
    float sa = std::sin(rad);
    if (std::fabs(ca) < 1e-3f) ca = 0.f;
    if (std::fabs(sa) < 1e-3f) sa = 0.f;
    if (std::fabs(std::fabs(ca) - 1.f) < 1e-3f) ca = (ca >= 0.f ? 1.f : -1.f);
    if (std::fabs(std::fabs(sa) - 1.f) < 1e-3f) sa = (sa >= 0.f ? 1.f : -1.f);
    const int sw = st.srcW;
    const int sh = st.srcH;
    const float hw = sw * 0.5f;
    const float hh = sh * 0.5f;

    auto rotCorner = [&](float x, float y) {
        return std::pair<float, float>(x * ca - y * sa, x * sa + y * ca);
    };
    auto c0 = rotCorner(-hw, -hh);
    auto c1 = rotCorner(hw, -hh);
    auto c2 = rotCorner(hw, hh);
    auto c3 = rotCorner(-hw, hh);
    float minx = std::min(std::min(c0.first, c1.first), std::min(c2.first, c3.first));
    float maxx = std::max(std::max(c0.first, c1.first), std::max(c2.first, c3.first));
    float miny = std::min(std::min(c0.second, c1.second), std::min(c2.second, c3.second));
    float maxy = std::max(std::max(c0.second, c1.second), std::max(c2.second, c3.second));
    int dw = std::max(1, (int)std::ceil(maxx - minx));
    int dh = std::max(1, (int)std::ceil(maxy - miny));
    if (st.isGif && st.gifFrames.size() > 1) {
        dw = std::max(1, dw / 2);
        dh = std::max(1, dh / 2);
    }
    if ((long long)dw * (long long)dh > 4096LL * 4096LL) {
        scheduleRelease(st.rotatedTexture.take());
        return;
    }

    std::vector<unsigned char> out((size_t)dw * (size_t)dh * 4, 0);
    const float boundW = maxx - minx;
    const float boundH = maxy - miny;
    const float ica = ca;
    const float isa = -sa;
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            float dx = ((x + 0.5f) / (float)dw - 0.5f) * boundW;
            float dy = ((y + 0.5f) / (float)dh - 0.5f) * boundH;
            float sx = dx * ica - dy * isa + hw;
            float sy = dx * isa + dy * ica + hh;
            int ix = (int)std::floor(sx);
            int iy = (int)std::floor(sy);
            if (ix >= 0 && ix < sw && iy >= 0 && iy < sh) {
                size_t si = ((size_t)iy * (size_t)sw + (size_t)ix) * 4;
                size_t di = ((size_t)y * (size_t)dw + (size_t)x) * 4;
                out[di + 0] = px[si + 0];
                out[di + 1] = px[si + 1];
                out[di + 2] = px[si + 2];
                out[di + 3] = px[si + 3];
            }
        }
    }

    auto* tex = new cocos2d::CCTexture2D();
    if (tex && tex->initWithData(out.data(),
                                 cocos2d::kCCTexture2DPixelFormat_RGBA8888,
                                 (unsigned int)dw, (unsigned int)dh,
                                 cocos2d::CCSize((float)dw, (float)dh))) {
        st.rotatedTexture = tex;
        tex->release();
        st.rotTexW = (float)dw;
        st.rotTexH = (float)dh;
        st.rotCacheDeg = rot;
        st.rotCacheName = st.cacheKey();
    } else {
        CC_SAFE_DELETE(tex);
        scheduleRelease(st.rotatedTexture.take());
        st.rotCacheDeg = -9999.f;
    }
}

static void ensureTiledTexture(State& st, int panelW, int panelH, float rot, AlignMode align) {
    const unsigned char* tile = st.livePixels();
    if (!tile || st.srcW <= 0 || st.srcH <= 0) return;
    if (panelW <= 0 || panelH <= 0) return;

    float nr = rot;
    while (nr >= 360.f) nr -= 360.f;
    while (nr < 0.f) nr += 360.f;

    const int capW = 1600, capH = 1600;
    const int fullW = panelW > capW ? capW : panelW;
    const int fullH = panelH > capH ? capH : panelH;
    const int div = (st.isGif && st.gifFrames.size() > 1) ? 2 : 1;
    int bw = std::max(1, fullW / div);
    int bh = std::max(1, fullH / div);

    if (st.tiledTexture && st.tiledBakeW == bw && st.tiledBakeH == bh &&
        std::fabs(st.tiledCacheRot - nr) < 0.01f && st.tiledCacheAlign == align &&
        st.tiledCacheDiv == div && st.tiledCacheName == st.cacheKey()) {
        return;
    }

    const int tw = st.srcW;
    const int th = st.srcH;

    const float rad = nr * 3.14159265358979323846f / 180.0f;
    float c = std::cos(rad);
    float s = std::sin(rad);
    if (std::fabs(c) < 1e-3f) c = 0.f;
    if (std::fabs(s) < 1e-3f) s = 0.f;
    if (std::fabs(std::fabs(c) - 1.f) < 1e-3f) c = (c >= 0.f ? 1.f : -1.f);
    if (std::fabs(std::fabs(s) - 1.f) < 1e-3f) s = (s >= 0.f ? 1.f : -1.f);
    const float ica = c;
    const float isa = -s;

    float ax = 0.5f, ay = 0.5f;
    switch (align) {
        case AlignMode::Top: ax = 0.5f; ay = 0.0f; break;
        case AlignMode::Bottom: ax = 0.5f; ay = 1.0f; break;
        case AlignMode::Left: ax = 0.0f; ay = 0.5f; break;
        case AlignMode::Right: ax = 1.0f; ay = 0.5f; break;
        case AlignMode::TopLeft: ax = 0.0f; ay = 0.0f; break;
        case AlignMode::TopRight: ax = 1.0f; ay = 0.0f; break;
        case AlignMode::BottomLeft: ax = 0.0f; ay = 1.0f; break;
        case AlignMode::BottomRight: ax = 1.0f; ay = 1.0f; break;
        default: ax = 0.5f; ay = 0.5f; break;
    }
    const float anchorX = ax * (float)fullW;
    const float anchorY = ay * (float)fullH;

    std::vector<unsigned char> buf((size_t)bw * (size_t)bh * 4, 0);
    for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
            const float fx = ((float)x + 0.5f) * (float)div - 0.5f;
            const float fy = ((float)y + 0.5f) * (float)div - 0.5f;
            float dx = fx - anchorX;
            float dy = fy - anchorY;
            float lx = dx * ica - dy * isa;
            float ly = dx * isa + dy * ica;
            int tx = ((int)std::floor(lx)) % tw;
            int ty = ((int)std::floor(ly)) % th;
            if (tx < 0) tx += tw;
            if (ty < 0) ty += th;
            size_t si = ((size_t)ty * (size_t)tw + (size_t)tx) * 4;
            size_t di = ((size_t)y * (size_t)bw + (size_t)x) * 4;
            buf[di + 0] = tile[si + 0];
            buf[di + 1] = tile[si + 1];
            buf[di + 2] = tile[si + 2];
            buf[di + 3] = tile[si + 3];
        }
    }

    auto* tex = new cocos2d::CCTexture2D();
    if (tex && tex->initWithData(buf.data(),
                                 cocos2d::kCCTexture2DPixelFormat_RGBA8888,
                                 (unsigned int)bw, (unsigned int)bh,
                                 cocos2d::CCSize((float)bw, (float)bh))) {
        st.tiledTexture = tex;
        tex->release();
        st.tiledBakeW = bw;
        st.tiledBakeH = bh;
        st.tiledCacheRot = nr;
        st.tiledCacheAlign = align;
        st.tiledCacheDiv = div;
        st.tiledCacheName = st.cacheKey();
    } else {
        CC_SAFE_DELETE(tex);
        scheduleRelease(st.tiledTexture.take());
    }
}

void draw(ImDrawList* draw, ImVec2 min, ImVec2 max, float alphaMul, float rounding) {
    flushPendingRelease();
    auto& st = s();
    if (st.selected.empty() || !draw) return;

    if (!st.texture || st.loadedName != st.selected) {
        if (!(st.triedLoad && st.loadedName == st.selected)) {
            st.triedLoad = true;
            st.loadedName = st.selected;
            dropMainTexture(st);
            clearGifState(st);
            st.texW = st.texH = 0.f;

            auto path = imagesDir() / skk::stringToPath(st.selected);
            std::error_code ec;
            if (std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec)) {
                std::ifstream in(path, std::ios::binary);
                std::vector<unsigned char> bytes;
                if (in) {
                    in.seekg(0, std::ios::end);
                    auto sz = in.tellg();
                    if (sz > 0 && static_cast<unsigned long long>(sz) <= 64ull * 1024ull * 1024ull) {
                        bytes.resize(static_cast<size_t>(sz));
                        in.seekg(0, std::ios::beg);
                        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                        if (!in) bytes.clear();
                    }
                    in.close();
                }

                bool gifHandled = false;
                if (gif::looksLikeGif(bytes.data(), bytes.size())) {
                    auto res = gif::decode(bytes.data(), bytes.size());
                    if (res.ok && !res.frames.empty()) {
                        st.isGif = true;
                        int totalMs = 0;
                        for (auto const& f : res.frames) totalMs += f.delayMs;
                        st.gifFrames = std::move(res.frames);
                        st.gifLoop = res.loop;
                        st.srcW = res.width;
                        st.srcH = res.height;
                        st.texW = (float)res.width;
                        st.texH = (float)res.height;
                        st.sourcePixels.clear();
                        scheduleRelease(st.rotatedTexture.take());
                        st.rotCacheDeg = -9999.f;
                        st.rotCacheName.clear();
                        scheduleRelease(st.tiledTexture.take());
                        st.frameTex.assign(st.gifFrames.size(), nullptr);
                        st.gifCur = -1;
                        st.animStart = -1.0;
                        const bool firstOk = setFrame(st, 0);
                        st.animStart = -1.0;
                        gifHandled = true;
                        skkbot2::log::info(
                            "Custom BG: loaded GIF '{}' {}x{} frames={} loop={} cycle={}ms{}{}",
                            st.selected, res.width, res.height, st.gifFrames.size(),
                            res.loop, totalMs, res.truncated ? " (truncated)" : "",
                            firstOk ? "" : " [first frame upload FAILED]");
                    } else {
                        skkbot2::log::warn("Custom BG: GIF decode failed '{}' ({})",
                                           st.selected, res.error);
                        gifHandled = true;
                    }
                }

                bool ok = false;
                auto* img = new cocos2d::CCImage();
                if (!gifHandled && !bytes.empty() && img) {
                    ok = img->initWithImageData(bytes.data(), static_cast<int>(bytes.size()));
                }
                if (gifHandled) {
                } else if (ok) {
                    auto* tex = new cocos2d::CCTexture2D();
                    if (tex && tex->initWithImage(img)) {
                        st.texture = tex;
                        tex->release();
                        st.texW = static_cast<float>(tex->getPixelsWide());
                        st.texH = static_cast<float>(tex->getPixelsHigh());
                        st.srcW = img->getWidth();
                        st.srcH = img->getHeight();
                        st.sourcePixels.clear();
                        scheduleRelease(st.rotatedTexture.take());
                        st.rotCacheDeg = -9999.f;
                        st.rotCacheName.clear();
                        const unsigned char* src = img->getData();
                        const int len = img->getDataLen();
                        if (src && len > 0 && st.srcW > 0 && st.srcH > 0) {
                            const bool hasAlpha = img->hasAlpha();
                            const int bpp = hasAlpha ? 4 : 3;
                            const size_t total = static_cast<size_t>(st.srcW) * static_cast<size_t>(st.srcH);
                            if (static_cast<size_t>(len) >= total * static_cast<size_t>(bpp)) {
                                st.sourcePixels.assign(total * 4, 255);
                                for (size_t i = 0; i < total; ++i) {
                                    size_t si = i * static_cast<size_t>(bpp);
                                    size_t di = i * 4;
                                    st.sourcePixels[di + 0] = src[si + 0];
                                    st.sourcePixels[di + 1] = src[si + 1];
                                    st.sourcePixels[di + 2] = src[si + 2];
                                    st.sourcePixels[di + 3] = hasAlpha ? src[si + 3] : 255;
                                }
                            }
                        }
                        skkbot2::log::info("Custom BG: loaded '{}' ({}x{}, {} bytes)", st.selected, (int)st.texW, (int)st.texH, bytes.size());
                    } else {
                        CC_SAFE_DELETE(tex);
                        skkbot2::log::warn("Custom BG: failed to create texture for '{}'", st.selected);
                        ok = false;
                    }
                } else {
                    skkbot2::log::warn("Custom BG: failed to decode image '{}' (bytes={})", st.selected, bytes.size());
                }
                CC_SAFE_DELETE(img);
            } else {
                skkbot2::log::warn("Custom BG: file not found '{}'", st.selected);
            }
        }
    }

    if (!st.texture || st.texW <= 0.f || st.texH <= 0.f) return;

    advanceGif(st);
    if (!st.texture || st.texW <= 0.f || st.texH <= 0.f) return;

    float w = max.x - min.x;
    float h = max.y - min.y;
    if (w <= 0.f || h <= 0.f) return;

    const float cx = min.x + w * 0.5f;
    const float cy = min.y + h * 0.5f;
    const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(std::clamp(alphaMul, 0.f, 1.f) * 255.f));
    ImTextureID texId = (ImTextureID)(uintptr_t)st.texture->getName();
    float texW = st.texW;
    float texH = st.texH;

    float rot = st.rotationDeg;
    while (rot >= 360.f) rot -= 360.f;
    while (rot < 0.f) rot += 360.f;
    bool rotated = std::fabs(rot) > 0.01f;

    if (rotated && st.mode != FitMode::Tile) {
        ensureRotatedTexture(st);
        if (st.rotatedTexture) {
            texId = (ImTextureID)(uintptr_t)st.rotatedTexture->getName();
            texW = st.rotTexW;
            texH = st.rotTexH;
            rot = 0.f;
            rotated = false;
        }
    }

    auto alignFactors = [&]() -> std::pair<float,float> {
        switch (st.align) {
            case AlignMode::Top: return {0.5f, 0.0f};
            case AlignMode::Bottom: return {0.5f, 1.0f};
            case AlignMode::Left: return {0.0f, 0.5f};
            case AlignMode::Right: return {1.0f, 0.5f};
            case AlignMode::TopLeft: return {0.0f, 0.0f};
            case AlignMode::TopRight: return {1.0f, 0.0f};
            case AlignMode::BottomLeft: return {0.0f, 1.0f};
            case AlignMode::BottomRight: return {1.0f, 1.0f};
            case AlignMode::Center:
            default: return {0.5f, 0.5f};
        }
    };
    auto [ax, ay] = alignFactors();

    draw->PushClipRect(min, max, true);

    auto drawQuadRotated = [&](float drawW, float drawH, float imgCx, float imgCy, ImVec2 uv0, ImVec2 uv1) {
        const float hw = drawW * 0.5f;
        const float hh = drawH * 0.5f;
        if (!rotated) {
            ImVec2 p0(imgCx - hw, imgCy - hh);
            ImVec2 p1(imgCx + hw, imgCy + hh);
            const bool fillsPanel = (p0.x <= min.x + 0.5f && p0.y <= min.y + 0.5f && p1.x >= max.x - 0.5f && p1.y >= max.y - 0.5f);
            if (rounding > 0.0f && fillsPanel) {
                float u0 = (min.x - p0.x) / drawW * (uv1.x - uv0.x) + uv0.x;
                float v0 = (min.y - p0.y) / drawH * (uv1.y - uv0.y) + uv0.y;
                float u1 = (max.x - p0.x) / drawW * (uv1.x - uv0.x) + uv0.x;
                float v1 = (max.y - p0.y) / drawH * (uv1.y - uv0.y) + uv0.y;
                draw->AddImageRounded(texId, min, max, ImVec2(u0, v0), ImVec2(u1, v1), tint, rounding, 0xF);
            } else {
                draw->AddImage(texId, p0, p1, uv0, uv1, tint);
            }
            return;
        }
        const float rad = rot * 3.14159265358979323846f / 180.0f;
        const float c = std::cos(rad);
        const float sn = std::sin(rad);
        auto rotPt = [&](float x, float y) -> ImVec2 {
            return ImVec2(imgCx + x * c - y * sn, imgCy + x * sn + y * c);
        };
        ImVec2 q0 = rotPt(-hw, -hh);
        ImVec2 q1 = rotPt( hw, -hh);
        ImVec2 q2 = rotPt( hw,  hh);
        ImVec2 q3 = rotPt(-hw,  hh);
        draw->AddImageQuad(texId, q0, q1, q2, q3,
                           ImVec2(uv0.x, uv0.y), ImVec2(uv1.x, uv0.y),
                           ImVec2(uv1.x, uv1.y), ImVec2(uv0.x, uv1.y), tint);
    };

    auto rotatedCoverScale = [&](float baseW, float baseH) -> std::pair<float,float> {
        if (!rotated) return {baseW, baseH};
        const float rad = rot * 3.14159265358979323846f / 180.0f;
        const float ca = std::fabs(std::cos(rad));
        const float sa = std::fabs(std::sin(rad));
        const float boundW = baseW * ca + baseH * sa;
        const float boundH = baseW * sa + baseH * ca;
        const float s = std::max(w / std::max(boundW, 0.001f), h / std::max(boundH, 0.001f));
        return {baseW * s, baseH * s};
    };

    switch (st.mode) {
        case FitMode::Fill: {
            float scale = std::max(w / texW, h / texH);
            float drawW = texW * scale;
            float drawH = texH * scale;
            if (rotated) {
                auto [rw, rh] = rotatedCoverScale(drawW, drawH);
                drawW = rw; drawH = rh;
                drawQuadRotated(drawW, drawH, cx, cy, ImVec2(0, 0), ImVec2(1, 1));
            } else {
                float imgX0 = min.x + (w - drawW) * ax;
                float imgY0 = min.y + (h - drawH) * ay;
                float visU0 = (min.x - imgX0) / drawW;
                float visV0 = (min.y - imgY0) / drawH;
                float visU1 = (max.x - imgX0) / drawW;
                float visV1 = (max.y - imgY0) / drawH;
                draw->AddImageRounded(texId, min, max, ImVec2(visU0, visV0), ImVec2(visU1, visV1), tint, rounding, 0xF);
            }
            break;
        }
        case FitMode::Fit: {
            float scale = std::min(w / texW, h / texH);
            float drawW = texW * scale;
            float drawH = texH * scale;
            if (rotated) {
                const float rad = rot * 3.14159265358979323846f / 180.0f;
                const float ca = std::fabs(std::cos(rad));
                const float sa = std::fabs(std::sin(rad));
                const float boundW = drawW * ca + drawH * sa;
                const float boundH = drawW * sa + drawH * ca;
                const float s2 = std::min(w / std::max(boundW, 0.001f), h / std::max(boundH, 0.001f));
                drawW *= s2; drawH *= s2;
                drawQuadRotated(drawW, drawH, cx, cy, ImVec2(0, 0), ImVec2(1, 1));
            } else {
                float x0 = min.x + (w - drawW) * ax;
                float y0 = min.y + (h - drawH) * ay;
                draw->AddImageRounded(texId, ImVec2(x0, y0), ImVec2(x0 + drawW, y0 + drawH),
                                      ImVec2(0, 0), ImVec2(1, 1), tint, rounding, 0xF);
            }
            break;
        }
        case FitMode::Stretch: {
            if (!rotated) {
                draw->AddImageRounded(texId, min, max, ImVec2(0, 0), ImVec2(1, 1), tint, rounding, 0xF);
            } else {
                auto [rw, rh] = rotatedCoverScale(w, h);
                drawQuadRotated(rw, rh, cx, cy, ImVec2(0, 0), ImVec2(1, 1));
            }
            break;
        }
        case FitMode::Center: {
            float drawW = texW;
            float drawH = texH;
            if (!rotated) {
                float x0 = min.x + (w - drawW) * ax;
                float y0 = min.y + (h - drawH) * ay;
                float x1 = x0 + drawW;
                float y1 = y0 + drawH;
                ImVec2 p0(std::max(x0, min.x), std::max(y0, min.y));
                ImVec2 p1(std::min(x1, max.x), std::min(y1, max.y));
                if (p1.x > p0.x && p1.y > p0.y) {
                    float u0 = (p0.x - x0) / drawW;
                    float v0 = (p0.y - y0) / drawH;
                    float u1 = (p1.x - x0) / drawW;
                    float v1 = (p1.y - y0) / drawH;
                    const bool covers = (p0.x <= min.x + 0.5f && p0.y <= min.y + 0.5f && p1.x >= max.x - 0.5f && p1.y >= max.y - 0.5f);
                    if (covers && rounding > 0.0f)
                        draw->AddImageRounded(texId, min, max, ImVec2(u0, v0), ImVec2(u1, v1), tint, rounding, 0xF);
                    else
                        draw->AddImageRounded(texId, p0, p1, ImVec2(u0, v0), ImVec2(u1, v1), tint, rounding, 0xF);
                }
            } else {
                drawQuadRotated(drawW, drawH, cx, cy, ImVec2(0, 0), ImVec2(1, 1));
            }
            break;
        }
        case FitMode::Tile: {
            const float tileW = texW;
            const float tileH = texH;
            if (tileW <= 0.f || tileH <= 0.f) break;
            ensureTiledTexture(st, (int)std::ceil(w), (int)std::ceil(h), st.rotationDeg, st.align);
            if (st.tiledTexture) {
                ImTextureID tiledId = (ImTextureID)(uintptr_t)st.tiledTexture->getName();
                draw->AddImageRounded(tiledId, min, max, ImVec2(0, 0), ImVec2(1, 1), tint, rounding, 0xF);
            } else {
                draw->AddImageRounded(texId, min, max, ImVec2(0, 0), ImVec2(1, 1), tint, rounding, 0xF);
            }
            break;
        }
        default:
            break;
    }
    draw->PopClipRect();
}

}
