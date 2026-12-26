#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace skkbot2 {
namespace render {

struct GrabResult {
    const uint8_t* data = nullptr;
    int slot = -1;
    bool preCopied = false;
    bool cudaTextureDirect = false;
    int64_t pts = -1;
};


class FboCapture {
   public:
    FboCapture() = default;
    ~FboCapture() { destroy(); }

    bool init(unsigned width, unsigned height, bool deferStorage = false);
    bool initPbos();
    bool initCudaTextures(int count);
    void destroy();

    bool grab(int64_t pts, GrabResult* out);
    bool captureToSharedD3D11(unsigned sharedGlTex, int64_t pts, GrabResult* out, int slot = 0);
    bool d3d11DirectFlipY() const { return m_d3d11DirectFlipY; }

    void releaseSlot(int slot);

    void releaseTexSlot(int slot);

    bool hasFreeSlot() const;

    void releaseSync();

    void setFade(float fade) { m_fade = fade; }
    float fade() const { return m_fade; }

    void setVideoTime(double seconds) { m_videoTime = seconds; }
    double videoTime() const { return m_videoTime; }

    void displayPreview(float winW, float winH, bool blackOnly = false);

    unsigned sceneTexture() const { return m_sceneTex; }

    void setCudaMode(bool enabled) { m_cudaMode = enabled; }
    bool isCudaMode() const { return m_cudaMode; }
    void setCudaTextureDirect(bool enabled) { m_cudaTextureDirect = enabled; }
    bool isCudaTextureDirect() const { return m_cudaTextureDirect; }
    unsigned pboId(int slot) const { return (slot >= 0 && slot < PBO_COUNT) ? m_pbo[slot] : 0; }
    unsigned yTex(int slot = 0) const {
        if (!m_yTexPool.empty() && slot >= 0 && slot < static_cast<int>(m_yTexPool.size())) {
            return m_yTexPool[slot];
        }
        return m_yTex;
    }
    unsigned uvTex(int slot = 0) const {
        if (!m_uvTexPool.empty() && slot >= 0 && slot < static_cast<int>(m_uvTexPool.size())) {
            return m_uvTexPool[slot];
        }
        return m_uvTex;
    }
    int cudaTexCount() const { return static_cast<int>(m_yTexPool.size()); }
    static constexpr int pboCount() { return PBO_COUNT; }

    unsigned m_width = 0;
    unsigned m_height = 0;
    size_t m_nv12Size = 0;

   private:
    bool initShaders();
    void issueReadback(int64_t pts, int texSlot = 0);
    void syncReadback(uint8_t* dst);

    void unmapReturnedSlots();

    bool pickIssueSlot(int* slot) const;

    bool pickHarvestSlot(int* slot) const;

    unsigned m_sceneFbo = 0;
    unsigned m_sceneTex = 0;
    unsigned m_yFbo = 0;
    unsigned m_yTex = 0;
    unsigned m_uvFbo = 0;
    unsigned m_uvTex = 0;
    std::vector<unsigned> m_yTexPool;
    std::vector<unsigned> m_yFboPool;
    std::vector<unsigned> m_uvTexPool;
    std::vector<unsigned> m_uvFboPool;
    std::unique_ptr<std::atomic<bool>[]> m_texBusy;
    int m_texBusyCount = 0;
    unsigned m_texCursor = 0;
    unsigned m_vao = 0;
    unsigned m_vbo = 0;
    unsigned m_progY = 0;
    unsigned m_progUV = 0;
    unsigned m_progRgba = 0;
    unsigned m_sharedD3D11Fbos[8] = {};
    unsigned m_sharedD3D11AttachedTex[8] = {};
    bool m_d3d11DirectFlipY = false;
    int m_uTexY = -1;
    int m_uTexUV = -1;
    int m_uTexRgba = -1;
    int m_uFadeY = -1;
    int m_uFadeUV = -1;
    int m_uFadeRgba = -1;
    float m_fade = 1.0f;
    double m_videoTime = 0.0;

    static constexpr int PBO_COUNT = 12;
    unsigned m_pbo[PBO_COUNT] = {};
    uintptr_t m_fence[PBO_COUNT] = {};
    int64_t m_pts[PBO_COUNT] = {};
    unsigned m_issued = 0;

    uint8_t* m_mapped[PBO_COUNT] = {};
    std::atomic<bool> m_encBusy[PBO_COUNT];
    unsigned m_seq[PBO_COUNT] = {};

    std::vector<uint8_t> m_syncBuf;
    std::atomic<bool> m_syncBusy{false};
    unsigned m_syncBusySkips = 0;
    bool m_cudaMode = false;
    bool m_cudaTextureDirect = false;
    bool m_heldInCuda[PBO_COUNT] = {};

    double m_visitMs = 0.0;
    unsigned m_visitN = 0;

   public:
    double visitMs() const { return m_visitMs; }
    unsigned visitN() const { return m_visitN; }
};

}
}
