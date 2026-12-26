#pragma once

#ifdef GEODE_IS_WINDOWS

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <gl/GL.h>

#include <array>
#include <vector>

namespace skkbot2 {
namespace render {

class D3D11Interop {
public:
    static constexpr int kPoolSize = 8;

    static D3D11Interop& get();

    bool init(ID3D11Device* device, ID3D11DeviceContext* ctx,
              unsigned int width, unsigned int height,
              void (*lockFn)(void*), void (*unlockFn)(void*), void* lockCtx);

    bool isInitialized() const { return m_initialized; }
    int poolSize() const { return m_poolSize; }
    GLuint sharedGlTex(int slot = 0) const {
        return (slot >= 0 && slot < m_poolSize) ? m_sharedGlTex[slot] : 0;
    }

    bool lockGlBatch();
    void unlockGlBatch();
    bool isGlBatchLocked() const { return m_glBatchLocked; }

    bool lockGl(int slot = 0);
    void unlockGl(int slot = 0);

    bool convertToNv12(ID3D11Texture2D* dstTex, unsigned int dstSlice,
                       bool flipY = false, int slot = 0);

    void flushAndReleaseViews();

    void destroy();

private:
    D3D11Interop() = default;
    ~D3D11Interop() { destroy(); }

    struct Nv12Views {
        ID3D11Texture2D* tex = nullptr;
        unsigned int slice = 0;
        ID3D11RenderTargetView* yRtv = nullptr;
        ID3D11RenderTargetView* uvRtv = nullptr;
    };

    bool getOrCreateNv12Views(ID3D11Texture2D* tex, unsigned int slice,
                              ID3D11RenderTargetView** outY,
                              ID3D11RenderTargetView** outUv);
    bool initShaders();
    void drainGpuLocked();

    bool m_initialized = false;
    bool m_glBatchLocked = false;
    int m_poolSize = 0;
    std::array<bool, kPoolSize> m_glSlotLocked{};
    unsigned int m_width = 0;
    unsigned int m_height = 0;

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    void (*m_lockFn)(void*) = nullptr;
    void (*m_unlockFn)(void*) = nullptr;
    void* m_lockCtx = nullptr;

    std::array<ID3D11Texture2D*, kPoolSize> m_sharedD3D11Tex{};
    std::array<ID3D11ShaderResourceView*, kPoolSize> m_sharedSrv{};
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11VertexShader* m_vsFlipY = nullptr;
    ID3D11PixelShader* m_psY = nullptr;
    ID3D11PixelShader* m_psUv = nullptr;
    ID3D11SamplerState* m_sampPoint = nullptr;
    ID3D11SamplerState* m_sampLinear = nullptr;
    ID3D11RasterizerState* m_rsNoCull = nullptr;
    ID3D11DepthStencilState* m_dsOff = nullptr;
    ID3D11BlendState* m_bsOpaque = nullptr;
    std::vector<Nv12Views> m_views;

    HANDLE m_glDevice = nullptr;
    std::array<HANDLE, kPoolSize> m_glObj{};
    std::array<GLuint, kPoolSize> m_sharedGlTex{};
};

}
}

#endif  // GEODE_IS_WINDOWS
