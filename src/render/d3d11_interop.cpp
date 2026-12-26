#include "d3d11_interop.hpp"

#ifdef GEODE_IS_WINDOWS

#include "../logger/logger.hpp"

#include <d3dcompiler.h>
#include <cstring>

namespace skkbot2 {
namespace render {

namespace {

#ifndef WGL_ACCESS_READ_WRITE_NV
#define WGL_ACCESS_READ_WRITE_NV 0x0001
#endif

typedef HANDLE (WINAPI *PFN_wglDXOpenDeviceNV)(void* dxDevice);
typedef BOOL   (WINAPI *PFN_wglDXCloseDeviceNV)(HANDLE hDevice);
typedef HANDLE (WINAPI *PFN_wglDXRegisterObjectNV)(HANDLE hDevice, void* dxObject,
                                                   GLuint name, GLenum type, GLenum access);
typedef BOOL   (WINAPI *PFN_wglDXUnregisterObjectNV)(HANDLE hDevice, HANDLE hObject);
typedef BOOL   (WINAPI *PFN_wglDXLockObjectsNV)(HANDLE hDevice, GLint count, HANDLE* hObjects);
typedef BOOL   (WINAPI *PFN_wglDXUnlockObjectsNV)(HANDLE hDevice, GLint count, HANDLE* hObjects);

struct WglDxFns {
    bool tried = false;
    bool loaded = false;
    PFN_wglDXOpenDeviceNV openDevice = nullptr;
    PFN_wglDXCloseDeviceNV closeDevice = nullptr;
    PFN_wglDXRegisterObjectNV registerObject = nullptr;
    PFN_wglDXUnregisterObjectNV unregisterObject = nullptr;
    PFN_wglDXLockObjectsNV lockObjects = nullptr;
    PFN_wglDXUnlockObjectsNV unlockObjects = nullptr;
};

static WglDxFns s_wglDx;

static bool loadWglDx() {
    if (s_wglDx.tried) return s_wglDx.loaded;
    s_wglDx.tried = true;
    auto gp = [](const char* name) -> PROC { return wglGetProcAddress(name); };
    s_wglDx.openDevice = reinterpret_cast<PFN_wglDXOpenDeviceNV>(gp("wglDXOpenDeviceNV"));
    s_wglDx.closeDevice = reinterpret_cast<PFN_wglDXCloseDeviceNV>(gp("wglDXCloseDeviceNV"));
    s_wglDx.registerObject = reinterpret_cast<PFN_wglDXRegisterObjectNV>(gp("wglDXRegisterObjectNV"));
    s_wglDx.unregisterObject = reinterpret_cast<PFN_wglDXUnregisterObjectNV>(gp("wglDXUnregisterObjectNV"));
    s_wglDx.lockObjects = reinterpret_cast<PFN_wglDXLockObjectsNV>(gp("wglDXLockObjectsNV"));
    s_wglDx.unlockObjects = reinterpret_cast<PFN_wglDXUnlockObjectsNV>(gp("wglDXUnlockObjectsNV"));
    s_wglDx.loaded = s_wglDx.openDevice && s_wglDx.closeDevice &&
                     s_wglDx.registerObject && s_wglDx.unregisterObject &&
                     s_wglDx.lockObjects && s_wglDx.unlockObjects;
    return s_wglDx.loaded;
}

typedef HRESULT (WINAPI *PFN_D3DCompile)(
    LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
    const D3D_SHADER_MACRO* pDefines, ID3DInclude* pInclude,
    LPCSTR pEntrypoint, LPCSTR pTarget, UINT Flags1, UINT Flags2,
    ID3DBlob** ppCode, ID3DBlob** ppErrorMsgs);

static PFN_D3DCompile loadD3DCompile() {
    static bool s_tried = false;
    static PFN_D3DCompile s_fn = nullptr;
    if (!s_tried) {
        s_tried = true;
        HMODULE mod = LoadLibraryA("d3dcompiler_47.dll");
        if (mod) {
            s_fn = reinterpret_cast<PFN_D3DCompile>(GetProcAddress(mod, "D3DCompile"));
        }
    }
    return s_fn;
}

static const char* kHlslSource = R"(
Texture2D<float4> gTex : register(t0);
SamplerState gSamp : register(s0);

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

VSOut VSMainFlipY(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = float2(uv.x, 1.0 - uv.y);
    return o;
}

float PSY(VSOut i) : SV_Target0 {
    float3 rgb = gTex.Sample(gSamp, i.uv).rgb;
    float y = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    return saturate(y * (219.0 / 255.0) + (16.0 / 255.0));
}

float2 PSUV(VSOut i) : SV_Target0 {
    float3 rgb = gTex.Sample(gSamp, i.uv).rgb;
    float u = dot(rgb, float3(-0.11457, -0.38543, 0.5)) + 0.5;
    float v = dot(rgb, float3(0.5, -0.45415, -0.04585)) + 0.5;
    u = u * (224.0 / 255.0) + (16.0 / 255.0);
    v = v * (224.0 / 255.0) + (16.0 / 255.0);
    return saturate(float2(u, v));
}
)";

template <typename T>
static void safeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

struct ScopedLock {
    void (*unlock)(void*) = nullptr;
    void* ctx = nullptr;
    ScopedLock(void (*lk)(void*), void (*unlk)(void*), void* c) : unlock(unlk), ctx(c) {
        if (lk) lk(ctx);
    }
    ~ScopedLock() {
        if (unlock) unlock(ctx);
    }
};

}

D3D11Interop& D3D11Interop::get() {
    static D3D11Interop inst;
    return inst;
}

bool D3D11Interop::initShaders() {
    auto compileFn = loadD3DCompile();
    if (!compileFn) {
        skkbot2::log::warn("[D3D11] d3dcompiler_47.dll unavailable");
        return false;
    }
    const SIZE_T srcLen = std::strlen(kHlslSource);

    auto compile = [&](const char* entry, const char* target, ID3DBlob** out) -> bool {
        ID3DBlob* err = nullptr;
        HRESULT hr = compileFn(kHlslSource, srcLen, "d3d11_nv12.hlsl",
                               nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
        if (FAILED(hr) || !*out) {
            const char* msg = err ? static_cast<const char*>(err->GetBufferPointer()) : "";
            skkbot2::log::warn("[D3D11] shader {} failed (hr={:#x}): {}",
                               entry, static_cast<unsigned>(hr), msg);
            safeRelease(err);
            return false;
        }
        safeRelease(err);
        return true;
    };

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* vsFlipBlob = nullptr;
    ID3DBlob* psYBlob = nullptr;
    ID3DBlob* psUvBlob = nullptr;
    const bool ok = compile("VSMain", "vs_4_0", &vsBlob) &&
                    compile("VSMainFlipY", "vs_4_0", &vsFlipBlob) &&
                    compile("PSY", "ps_4_0", &psYBlob) &&
                    compile("PSUV", "ps_4_0", &psUvBlob);
    if (ok) {
        HRESULT hr1 = m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vs);
        HRESULT hr1b = m_device->CreateVertexShader(vsFlipBlob->GetBufferPointer(), vsFlipBlob->GetBufferSize(), nullptr, &m_vsFlipY);
        HRESULT hr2 = m_device->CreatePixelShader(psYBlob->GetBufferPointer(), psYBlob->GetBufferSize(), nullptr, &m_psY);
        HRESULT hr3 = m_device->CreatePixelShader(psUvBlob->GetBufferPointer(), psUvBlob->GetBufferSize(), nullptr, &m_psUv);
        if (FAILED(hr1) || FAILED(hr1b) || FAILED(hr2) || FAILED(hr3)) {
            skkbot2::log::warn("[D3D11] CreateShader failed ({:#x},{:#x},{:#x},{:#x})",
                               static_cast<unsigned>(hr1), static_cast<unsigned>(hr1b),
                               static_cast<unsigned>(hr2), static_cast<unsigned>(hr3));
            safeRelease(vsBlob);
            safeRelease(vsFlipBlob);
            safeRelease(psYBlob);
            safeRelease(psUvBlob);
            return false;
        }
    }
    safeRelease(vsBlob);
    safeRelease(vsFlipBlob);
    safeRelease(psYBlob);
    safeRelease(psUvBlob);
    if (!ok) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_sampPoint))) return false;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_sampLinear))) return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(m_device->CreateRasterizerState(&rd, &m_rsNoCull))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.StencilEnable = FALSE;
    if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dsOff))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&bd, &m_bsOpaque))) return false;

    return true;
}

bool D3D11Interop::init(ID3D11Device* device, ID3D11DeviceContext* ctx,
                        unsigned int width, unsigned int height,
                        void (*lockFn)(void*), void (*unlockFn)(void*), void* lockCtx) {
    destroy();
    if (!device || !ctx || width == 0 || height == 0) return false;
    if (!loadWglDx()) {
        skkbot2::log::info("[D3D11] WGL_NV_DX_interop2 unavailable");
        return false;
    }

    m_device = device;
    m_ctx = ctx;
    m_width = width & ~1u;
    m_height = height & ~1u;
    m_lockFn = lockFn;
    m_unlockFn = unlockFn;
    m_lockCtx = lockCtx;

    if (!initShaders()) {
        destroy();
        return false;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_width;
    td.Height = m_height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    m_glDevice = s_wglDx.openDevice(m_device);
    if (!m_glDevice) {
        skkbot2::log::info("[D3D11] wglDXOpenDeviceNV failed (err={})", GetLastError());
        destroy();
        return false;
    }

    m_poolSize = 0;
    for (int i = 0; i < kPoolSize; ++i) {
        HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_sharedD3D11Tex[i]);
        if (FAILED(hr) || !m_sharedD3D11Tex[i]) {
            skkbot2::log::info("[D3D11] CreateTexture2D(RGBA8 #{}) failed (hr={:#x})",
                               i, static_cast<unsigned>(hr));
            break;
        }
        hr = m_device->CreateShaderResourceView(m_sharedD3D11Tex[i], nullptr, &m_sharedSrv[i]);
        if (FAILED(hr) || !m_sharedSrv[i]) {
            skkbot2::log::info("[D3D11] CreateShaderResourceView #{} failed (hr={:#x})",
                               i, static_cast<unsigned>(hr));
            safeRelease(m_sharedD3D11Tex[i]);
            break;
        }
        glGenTextures(1, &m_sharedGlTex[i]);
        if (!m_sharedGlTex[i]) {
            safeRelease(m_sharedSrv[i]);
            safeRelease(m_sharedD3D11Tex[i]);
            break;
        }
        m_glObj[i] = s_wglDx.registerObject(m_glDevice, m_sharedD3D11Tex[i], m_sharedGlTex[i],
                                            GL_TEXTURE_2D, WGL_ACCESS_READ_WRITE_NV);
        if (!m_glObj[i]) {
            skkbot2::log::info("[D3D11] wglDXRegisterObjectNV #{} failed (err={})", i, GetLastError());
            glDeleteTextures(1, &m_sharedGlTex[i]);
            m_sharedGlTex[i] = 0;
            safeRelease(m_sharedSrv[i]);
            safeRelease(m_sharedD3D11Tex[i]);
            break;
        }
        ++m_poolSize;
    }
    if (m_poolSize == 0) {
        destroy();
        return false;
    }

    m_initialized = true;
    skkbot2::log::info("[D3D11] WGL_NV_DX_interop2 + HLSL NV12 shaders initialized ({}x{}, pool={})",
                       m_width, m_height, m_poolSize);
    return true;
}

bool D3D11Interop::lockGlBatch() {
    if (!m_initialized || m_poolSize <= 0) return false;
    if (m_glBatchLocked) return true;
    if (!s_wglDx.lockObjects(m_glDevice, m_poolSize, m_glObj.data())) {
        return false;
    }
    m_glBatchLocked = true;
    m_glSlotLocked.fill(false);
    return true;
}

void D3D11Interop::unlockGlBatch() {
    if (!m_initialized || !m_glBatchLocked) return;
    s_wglDx.unlockObjects(m_glDevice, m_poolSize, m_glObj.data());
    m_glBatchLocked = false;
    m_glSlotLocked.fill(false);
}

bool D3D11Interop::lockGl(int slot) {
    if (!m_initialized || slot < 0 || slot >= m_poolSize) return false;
    if (m_glBatchLocked) return true;
    if (m_glSlotLocked[slot]) return true;
    if (!s_wglDx.lockObjects(m_glDevice, 1, &m_glObj[slot])) {
        return false;
    }
    m_glSlotLocked[slot] = true;
    return true;
}

void D3D11Interop::unlockGl(int slot) {
    if (!m_initialized || m_glBatchLocked) return;
    if (slot < 0 || slot >= m_poolSize || !m_glSlotLocked[slot]) return;
    s_wglDx.unlockObjects(m_glDevice, 1, &m_glObj[slot]);
    m_glSlotLocked[slot] = false;
}

bool D3D11Interop::getOrCreateNv12Views(ID3D11Texture2D* tex, unsigned int slice,
                                        ID3D11RenderTargetView** outY,
                                        ID3D11RenderTargetView** outUv) {
    for (const auto& e : m_views) {
        if (e.tex == tex && e.slice == slice) {
            *outY = e.yRtv;
            *outUv = e.uvRtv;
            return true;
        }
    }
    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);

    D3D11_RENDER_TARGET_VIEW_DESC yDesc{};
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    D3D11_RENDER_TARGET_VIEW_DESC uvDesc{};
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    if (td.ArraySize > 1) {
        yDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        yDesc.Texture2DArray.MipSlice = 0;
        yDesc.Texture2DArray.FirstArraySlice = slice;
        yDesc.Texture2DArray.ArraySize = 1;
        uvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        uvDesc.Texture2DArray.MipSlice = 0;
        uvDesc.Texture2DArray.FirstArraySlice = slice;
        uvDesc.Texture2DArray.ArraySize = 1;
    } else {
        yDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        yDesc.Texture2D.MipSlice = 0;
        uvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        uvDesc.Texture2D.MipSlice = 0;
    }

    ID3D11RenderTargetView* yRtv = nullptr;
    ID3D11RenderTargetView* uvRtv = nullptr;
    HRESULT hr1 = m_device->CreateRenderTargetView(tex, &yDesc, &yRtv);
    HRESULT hr2 = m_device->CreateRenderTargetView(tex, &uvDesc, &uvRtv);
    if (FAILED(hr1) || FAILED(hr2) || !yRtv || !uvRtv) {
        static bool s_loggedErr = false;
        if (!s_loggedErr) {
            s_loggedErr = true;
            skkbot2::log::error("[D3D11] CreateRenderTargetView(NV12 R8/RG8) failed (hr1={:#x} hr2={:#x} fmt={} arr={} bind={:#x})",
                static_cast<unsigned>(hr1), static_cast<unsigned>(hr2),
                static_cast<unsigned>(td.Format), td.ArraySize,
                static_cast<unsigned>(td.BindFlags));
        }
        safeRelease(yRtv);
        safeRelease(uvRtv);
        return false;
    }

    m_views.push_back(Nv12Views{tex, slice, yRtv, uvRtv});
    *outY = yRtv;
    *outUv = uvRtv;
    return true;
}

bool D3D11Interop::convertToNv12(ID3D11Texture2D* dstTex, unsigned int dstSlice, bool flipY, int slot) {
    if (!m_initialized || !dstTex || slot < 0 || slot >= m_poolSize) return false;
    if (m_glBatchLocked) unlockGlBatch();
    if (m_glSlotLocked[slot]) unlockGl(slot);

    ScopedLock lk(m_lockFn, m_unlockFn, m_lockCtx);

    ID3D11RenderTargetView* yRtv = nullptr;
    ID3D11RenderTargetView* uvRtv = nullptr;
    if (!getOrCreateNv12Views(dstTex, dstSlice, &yRtv, &uvRtv)) {
        return false;
    }

    m_ctx->IASetInputLayout(nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(flipY ? m_vsFlipY : m_vs, nullptr, 0);
    m_ctx->RSSetState(m_rsNoCull);
    m_ctx->OMSetDepthStencilState(m_dsOff, 0);
    const float blendFactor[4] = {};
    m_ctx->OMSetBlendState(m_bsOpaque, blendFactor, 0xffffffff);
    m_ctx->PSSetShaderResources(0, 1, &m_sharedSrv[slot]);

    D3D11_VIEWPORT vpY{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
    m_ctx->RSSetViewports(1, &vpY);
    m_ctx->OMSetRenderTargets(1, &yRtv, nullptr);
    m_ctx->PSSetShader(m_psY, nullptr, 0);
    m_ctx->PSSetSamplers(0, 1, &m_sampPoint);
    m_ctx->Draw(3, 0);

    D3D11_VIEWPORT vpUv{0.0f, 0.0f, static_cast<float>(m_width / 2), static_cast<float>(m_height / 2), 0.0f, 1.0f};
    m_ctx->RSSetViewports(1, &vpUv);
    m_ctx->OMSetRenderTargets(1, &uvRtv, nullptr);
    m_ctx->PSSetShader(m_psUv, nullptr, 0);
    m_ctx->PSSetSamplers(0, 1, &m_sampLinear);
    m_ctx->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ID3D11RenderTargetView* nullRtv = nullptr;
    m_ctx->PSSetShaderResources(0, 1, &nullSrv);
    m_ctx->OMSetRenderTargets(1, &nullRtv, nullptr);
    m_ctx->Flush();
    return true;
}

void D3D11Interop::drainGpuLocked() {
    if (!m_ctx || !m_device) return;
    m_ctx->ClearState();
    m_ctx->Flush();
    D3D11_QUERY_DESC qd{};
    qd.Query = D3D11_QUERY_EVENT;
    ID3D11Query* q = nullptr;
    if (SUCCEEDED(m_device->CreateQuery(&qd, &q)) && q) {
        m_ctx->End(q);
        m_ctx->Flush();
        BOOL done = FALSE;
        for (int i = 0; i < 500; ++i) {
            if (m_ctx->GetData(q, &done, sizeof(done), 0) == S_OK && done) {
                break;
            }
            Sleep(1);
        }
        q->Release();
    }
}

void D3D11Interop::flushAndReleaseViews() {
    if (!m_initialized) return;
    ScopedLock lk(m_lockFn, m_unlockFn, m_lockCtx);
    drainGpuLocked();
    for (auto& e : m_views) {
        safeRelease(e.yRtv);
        safeRelease(e.uvRtv);
    }
    m_views.clear();
}

void D3D11Interop::destroy() {
    if (m_glBatchLocked && m_glDevice && m_poolSize > 0) {
        s_wglDx.unlockObjects(m_glDevice, m_poolSize, m_glObj.data());
        m_glBatchLocked = false;
    }
    for (int i = 0; i < kPoolSize; ++i) {
        if (m_glSlotLocked[i] && m_glDevice && m_glObj[i]) {
            s_wglDx.unlockObjects(m_glDevice, 1, &m_glObj[i]);
            m_glSlotLocked[i] = false;
        }
        if (m_glObj[i] && m_glDevice) {
            s_wglDx.unregisterObject(m_glDevice, m_glObj[i]);
            m_glObj[i] = nullptr;
        }
        if (m_sharedGlTex[i]) {
            glDeleteTextures(1, &m_sharedGlTex[i]);
            m_sharedGlTex[i] = 0;
        }
    }
    if (m_glDevice) {
        s_wglDx.closeDevice(m_glDevice);
        m_glDevice = nullptr;
    }
    {
        ScopedLock lk(m_lockFn, m_unlockFn, m_lockCtx);
        drainGpuLocked();
        for (auto& e : m_views) {
            safeRelease(e.yRtv);
            safeRelease(e.uvRtv);
        }
        m_views.clear();
        for (int i = 0; i < kPoolSize; ++i) {
            safeRelease(m_sharedSrv[i]);
            safeRelease(m_sharedD3D11Tex[i]);
        }
        safeRelease(m_bsOpaque);
        safeRelease(m_dsOff);
        safeRelease(m_rsNoCull);
        safeRelease(m_sampLinear);
        safeRelease(m_sampPoint);
        safeRelease(m_psUv);
        safeRelease(m_psY);
        safeRelease(m_vsFlipY);
        safeRelease(m_vs);
    }
    m_poolSize = 0;
    m_device = nullptr;
    m_ctx = nullptr;
    m_lockFn = nullptr;
    m_unlockFn = nullptr;
    m_lockCtx = nullptr;
    m_width = m_height = 0;
    m_initialized = false;
}

}
}

#endif  // GEODE_IS_WINDOWS
