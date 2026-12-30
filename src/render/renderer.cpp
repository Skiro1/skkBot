#include "renderer.hpp"

#include "core/hotpath.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <Geode/Geode.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/ShaderLayer.hpp>
#include <Geode/cocos/shaders/CCShaderCache.h>
#include <Geode/cocos/shaders/ccGLStateCache.h>

#include "../skkBot.hpp"
#include "../core/paths.hpp"
#include "../logger/logger.hpp"
#include "audiocap.hpp"
#include "hwprobe.hpp"
#include "cuda_interop.hpp"
#include "d3d11_interop.hpp"
#include "../hacks/physicsbypass.hpp"

#ifdef GEODE_IS_WINDOWS
#include <timeapi.h>
#include <dxgi.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_cuda.h>
#include <libavutil/hwcontext_d3d11va.h>
#endif

using namespace geode::prelude;
using namespace cocos2d;

namespace skkbot2 {
namespace render {

namespace {

#ifdef GEODE_IS_WINDOWS
struct FfHwFns {
    decltype(av_hwdevice_ctx_create)* hwdevice_ctx_create = nullptr;
    decltype(av_hwframe_ctx_alloc)* hwframe_ctx_alloc = nullptr;
    decltype(av_hwframe_ctx_init)* hwframe_ctx_init = nullptr;
    decltype(av_hwframe_get_buffer)* hwframe_get_buffer = nullptr;
    decltype(av_buffer_ref)* buffer_ref = nullptr;
    decltype(av_buffer_unref)* buffer_unref = nullptr;
    bool loaded = false;
};

static FfHwFns s_ffHw;

static bool loadFfHw(const std::filesystem::path& dir, FfHwFns& out) {
    if (out.loaded) return true;
    std::filesystem::path p = dir / "avutil-61.dll";
    HMODULE avutil = LoadLibraryW(p.wstring().c_str());
    if (!avutil) return false;

    out.hwdevice_ctx_create = reinterpret_cast<decltype(out.hwdevice_ctx_create)>(
        GetProcAddress(avutil, "av_hwdevice_ctx_create"));
    out.hwframe_ctx_alloc = reinterpret_cast<decltype(out.hwframe_ctx_alloc)>(
        GetProcAddress(avutil, "av_hwframe_ctx_alloc"));
    out.hwframe_ctx_init = reinterpret_cast<decltype(out.hwframe_ctx_init)>(
        GetProcAddress(avutil, "av_hwframe_ctx_init"));
    out.hwframe_get_buffer = reinterpret_cast<decltype(out.hwframe_get_buffer)>(
        GetProcAddress(avutil, "av_hwframe_get_buffer"));
    out.buffer_ref = reinterpret_cast<decltype(out.buffer_ref)>(
        GetProcAddress(avutil, "av_buffer_ref"));
    out.buffer_unref = reinterpret_cast<decltype(out.buffer_unref)>(
        GetProcAddress(avutil, "av_buffer_unref"));

    out.loaded = (out.hwdevice_ctx_create && out.hwframe_ctx_alloc && out.hwframe_ctx_init &&
                  out.hwframe_get_buffer && out.buffer_ref && out.buffer_unref);
    return out.loaded;
}
#endif
inline double nowS() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

#ifdef GEODE_IS_WINDOWS
typedef BOOL(WINAPI* PFNWGLSWAPINTERVALEXTPROC)(int interval);
typedef int(WINAPI* PFNWGLGETSWAPINTERVALEXTPROC)(void);

static PFNWGLSWAPINTERVALEXTPROC s_wglSwapIntervalEXT = nullptr;
static PFNWGLGETSWAPINTERVALEXTPROC s_wglGetSwapIntervalEXT = nullptr;
static int s_savedSwapInterval = 1;
static bool s_swapIntervalSaved = false;

static void disableVsyncForRender() {
    if (!s_wglSwapIntervalEXT) {
        s_wglSwapIntervalEXT = reinterpret_cast<PFNWGLSWAPINTERVALEXTPROC>(
            wglGetProcAddress("wglSwapIntervalEXT"));
        s_wglGetSwapIntervalEXT = reinterpret_cast<PFNWGLGETSWAPINTERVALEXTPROC>(
            wglGetProcAddress("wglGetSwapIntervalEXT"));
    }
    if (s_wglSwapIntervalEXT) {
        if (s_wglGetSwapIntervalEXT) {
            s_savedSwapInterval = s_wglGetSwapIntervalEXT();
            s_swapIntervalSaved = true;
        }
        s_wglSwapIntervalEXT(0);
        skkbot2::log::info("[RENDER] VSync disabled during render (prior interval={})",
                           s_savedSwapInterval);
    }
}

static void restoreVsyncAfterRender() {
    if (s_wglSwapIntervalEXT && s_swapIntervalSaved) {
        s_wglSwapIntervalEXT(s_savedSwapInterval);
        skkbot2::log::info("[RENDER] VSync restored to {}", s_savedSwapInterval);
        s_swapIntervalSaved = false;
    }
}
#else
static void disableVsyncForRender() {}
static void restoreVsyncAfterRender() {}
#endif

static uint64_t computeRenderFrame(GJBaseGameLayer* layer, double tps) {
    if (!layer) {
        return 1;
    }
    double lt = layer->m_gameState.m_levelTime;
    if (lt < 0.0) {
        lt = 0.0;
    }
    return static_cast<uint64_t>(std::floor(lt * tps)) + 1;
}

static PauseLayer* findOpenPauseLayerRecursive(CCNode* node) {
    if (!node) {
        return nullptr;
    }
    if (auto* pauseLayer = node->getChildByType<PauseLayer>(0)) {
        return pauseLayer;
    }
    auto* children = node->getChildren();
    if (!children) {
        return nullptr;
    }
    for (unsigned i = 0; i < children->count(); i++) {
        auto* child = static_cast<CCNode*>(children->objectAtIndex(i));
        if (auto* found = findOpenPauseLayerRecursive(child)) {
            return found;
        }
    }
    return nullptr;
}

constexpr double kTrailerHold = 2.0 / 60.0;

#ifdef GEODE_IS_WINDOWS
struct GpuVendorPresence {
    bool nvidia = false;
    bool amd = false;
    bool intel = false;
    bool queried = false;
};

static GpuVendorPresence detectGpuVendors() {
    GpuVendorPresence out;
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi) {
        return out;
    }
    using PfnCreateFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto createFactory1 = reinterpret_cast<PfnCreateFactory1>(
        GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!createFactory1) {
        FreeLibrary(dxgi);
        return out;
    }
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(createFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
        out.queried = true;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT idx = 0; factory->EnumAdapters1(idx, &adapter) != DXGI_ERROR_NOT_FOUND; ++idx) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
                    if (desc.VendorId == 0x10DE) out.nvidia = true;
                    else if (desc.VendorId == 0x1002) out.amd = true;
                    else if (desc.VendorId == 0x8086) out.intel = true;
                }
            }
            adapter->Release();
        }
        factory->Release();
    }
    FreeLibrary(dxgi);
    return out;
}
#endif

void silentChangeSize(CCSize size) {
    if (size.width <= 0.0f || size.height <= 0.0f) {
        skkbot2::log::warn("[RENDER] silentChangeSize({}, {}) rejected - "
                           "refusing to zero the cocos view",
                           size.width, size.height);
        return;
    }
    auto director = CCDirector::sharedDirector();
    auto view = CCEGLView::sharedOpenGLView();
    view->CCEGLViewProtocol::setFrameSize(size.width, size.height);
    director->updateScreenScale(size);
    director->setViewport();
    director->setProjection(kCCDirectorProjection2D);
    glViewport(0, 0, size.width, size.height);
}

void resizeShaderLayer(CCSize size, float scale = 1.0f) {
    auto* gjbgl = GJBaseGameLayer::get();
    if (!gjbgl || !gjbgl->m_shaderLayer) {
        return;
    }
    ShaderLayer* sh = gjbgl->m_shaderLayer;
    scale = std::clamp(scale, 0.25f, 1.0f);
    const CCSize scaledSize(
        std::max(2.0f, std::round(size.width * scale * 0.5f) * 2.0f),
        std::max(2.0f, std::round(size.height * scale * 0.5f) * 2.0f));
    const float invScaleX = size.width / scaledSize.width;
    const float invScaleY = size.height / scaledSize.height;
    const bool scaleMatches = !sh->m_sprite ||
        (std::fabs(sh->m_sprite->getScaleX() - invScaleX) < 0.001f &&
         std::fabs(sh->m_sprite->getScaleY() - invScaleY) < 0.001f);
    if (sh->m_renderTexture && sh->m_screenSize.equals(scaledSize) &&
        sh->m_targetTextureSize.equals(scaledSize) && scaleMatches) {
        return;
    }
    auto winSize = CCDirector::get()->getWinSize();

    sh->m_screenSize = scaledSize;
    sh->m_scaleFactor = scaledSize.height / winSize.height;
    sh->m_aspectRatio = size.width / size.height;

    float csf = CCDirector::get()->getContentScaleFactor();
    CCDirector::get()->setContentScaleFactor(1.0f);
    if (sh->m_renderTexture) {
        sh->m_renderTexture->release();
    }
    sh->m_renderTexture = CCRenderTexture::create(
        static_cast<int>(scaledSize.width),
        static_cast<int>(scaledSize.height),
        kCCTexture2DPixelFormat_RGBA8888);
    sh->m_renderTexture->retain();
    CCDirector::get()->setContentScaleFactor(csf);

    if (sh->m_sprite) {
        sh->m_sprite->setTexture(sh->m_renderTexture->getSprite()->getTexture());
        sh->m_textureContentSize = sh->m_sprite->getTexture()->getContentSize();
        sh->m_targetTextureSize = scaledSize;
        sh->m_targetTextureSizeExtra = CCSize(0.0f, 0.0f);
        sh->m_sprite->setTextureRect(
            {-1.0f, -1.0f, scaledSize.width + 2.0f, scaledSize.height + 2.0f});
        sh->m_sprite->setPosition({0.0f, 0.0f});
        sh->m_sprite->setAnchorPoint({0.0f, 0.0f});
        sh->m_sprite->setScaleX(invScaleX);
        sh->m_sprite->setScaleY(invScaleY);
    }
    sh->m_state.m_textureScaleX = 1.0f;
    sh->m_state.m_textureScaleY = 1.0f;
    if (sh->m_sprite && sh->m_sprite->getShaderProgram()) {
        sh->m_state.m_prevTime = -1.0;
        sh->performCalculations();
    }
}

static CCSize getWindowFramebufferSize() {
    HDC deviceContext = wglGetCurrentDC();
    if (!deviceContext) {
        return CCSize(0.0f, 0.0f);
    }

    HWND window = WindowFromDC(deviceContext);
    RECT clientRect{};
    if (!window || !GetClientRect(window, &clientRect)) {
        return CCSize(0.0f, 0.0f);
    }

    const int width = clientRect.right - clientRect.left;
    const int height = clientRect.bottom - clientRect.top;
    if (width <= 0 || height <= 0) {
        return CCSize(0.0f, 0.0f);
    }

    return CCSize(static_cast<float>(width), static_cast<float>(height));
}

}

void Renderer::acquireView() {
    const CCSize renderSize(static_cast<float>(mWidth),
                            static_cast<float>(mHeight));
    if (m_viewResized) {
        silentChangeSize(renderSize);
        resizeShaderLayer(renderSize, m_shaderScale);
        return;
    }

    auto view = CCDirector::get()->getOpenGLView();
    m_windowW = view->getFrameSize().width;
    m_windowH = view->getFrameSize().height;
    CCSize fb = getWindowFramebufferSize();
    if (fb.width > 0.0f && fb.height > 0.0f) {
        m_windowFbW = fb.width;
        m_windowFbH = fb.height;
    } else {
        m_windowFbW = m_windowW;
        m_windowFbH = m_windowH;
    }
    if (m_windowW <= 0.0f || m_windowH <= 0.0f) {
        m_windowW = m_windowFbW;
        m_windowH = m_windowFbH;
    }
    m_viewToFbScaleX = m_windowFbW > 0.0f ? m_windowW / m_windowFbW : 1.0f;
    m_viewToFbScaleY = m_windowFbH > 0.0f ? m_windowH / m_windowFbH : 1.0f;
    m_viewResized = true;

    silentChangeSize(renderSize);
    resizeShaderLayer(renderSize, m_shaderScale);
    skkbot2::log::info(
        "[RENDER] window captured {}x{} (fb {}x{}) -> output view {}x{} "
        "held for whole render",
        m_windowW, m_windowH, m_windowFbW, m_windowFbH, mWidth, mHeight);
}

void Renderer::restoreView() {
    if (!m_viewResized) {
        return;
    }
    m_viewResized = false;
    silentChangeSize(CCSize(m_windowW, m_windowH));
    resizeShaderLayer(CCSize(m_windowW, m_windowH), 1.0f);
}

void Renderer::useWindowViewForUi() {
    if (!mRecording.load()) {
        return;
    }
    if (!m_viewResized || m_windowW <= 0.0f || m_windowH <= 0.0f) {
        return;
    }
    silentChangeSize(CCSize(m_windowW, m_windowH));
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (auto* other = CCShaderCache::sharedShaderCache()->programForKey(
            kCCShader_PositionColor)) {
        other->use();
    }
}

void Renderer::storeWindowFbSize(float fbW, float fbH) {
    m_windowFbW = fbW;
    m_windowFbH = fbH;
    m_windowW = fbW * m_viewToFbScaleX;
    m_windowH = fbH * m_viewToFbScaleY;
}

bool Renderer::handleFrameSizeChange(float width, float height) {
    if (!m_viewResized) {
        return false;
    }
    auto fb = getWindowFramebufferSize();
    if (fb.width > 0.0f && fb.height > 0.0f) {
        storeWindowFbSize(fb.width, fb.height);
    } else {
        m_windowW = width;
        m_windowH = height;
    }
    return true;
}

bool Renderer::handleFramebufferSizeChange(int width, int height) {
    if (!m_viewResized) {
        return false;
    }
    storeWindowFbSize(static_cast<float>(width), static_cast<float>(height));
    return true;
}

bool Renderer::handleWindowSizeChange() {
    if (!m_viewResized) {
        return false;
    }
    auto fb = getWindowFramebufferSize();
    if (fb.width > 0.0f && fb.height > 0.0f) {
        storeWindowFbSize(fb.width, fb.height);
    }
    return true;
}

Renderer::~Renderer() {
    if (!mRecording.load() && !m_encThread.joinable()) {
        return;
    }
    {
        std::lock_guard lk(m_qMu);
        m_qClosed = true;
    }
    m_qCv.notify_all();
    {
        std::lock_guard lk(m_audioQMu);
        m_audioQClosed = true;
    }
    m_audioQCv.notify_all();
    {
        std::lock_guard lk(m_muxMu);
        m_muxClosed = true;
    }
    m_muxCv.notify_all();
    if (m_encThread.joinable()) {
        m_encThread.detach();
    }
    if (m_audioThread.joinable()) {
        m_audioThread.detach();
    }
    if (m_muxThread.joinable()) {
        m_muxThread.detach();
    }
    mRecording.store(false);
}

std::vector<std::filesystem::path> Renderer::ffmpegSearchPaths() {
    return skkbot2::paths::ffmpegSearchPaths();
}

std::filesystem::path Renderer::preferredFfmpegDir() {
    return skkbot2::paths::ffmpeg();
}

void Renderer::prepareFfmpegDropIn() {
    std::error_code ec;
    const auto dir = preferredFfmpegDir();
    std::filesystem::create_directories(dir, ec);
    const auto note = dir / "README.txt";
    if (std::filesystem::exists(note, ec)) {
        return;
    }
    std::ofstream out(note, std::ios::trunc);
    if (!out) {
        return;
    }
    out << "FFmpeg DLLs for the skkBot renderer\n"
           "==================================\n\n"
           "Target folder for the 7 FFmpeg DLLs:\n"
           "  avutil-61.dll\n"
           "  swresample-7.dll\n"
           "  swscale-10.dll\n"
           "  avcodec-63.dll\n"
           "  avformat-63.dll\n"
           "  avfilter-12.dll\n"
           "  avdevice-63.dll\n\n"
           "You can download them automatically in the RENDER tab (press DOWNLOAD FFMPEG),\n"
           "or download dll.zip manually and extract the files directly here.\n\n"
           "Download mirror:\n"           "  - GitHub: https://github.com/Skiro1/skkBot/releases/download/ffmpeg/dll.zip\n\n"
           "After placing the files, click RELOAD FFMPEG in the RENDER tab.\n";
}

bool Renderer::loadFFmpeg() {
    if (m_ffLoaded) {
        return true;
    }
    prepareFfmpegDropIn();
    std::string lastError;
    for (auto const& dir : ffmpegSearchPaths()) {
        if (!ffLoadFunctions(&m_ff, dir, lastError)) {
            skkbot2::log::info("[RENDER] FFmpeg not in {}: {}", skk::pathToUtf8(dir),
                               lastError);
            continue;
        }
        m_ffLoaded = true;
        m_ffDir = dir;
        skkbot2::log::info("[RENDER] FFmpeg loaded from {}", skk::pathToUtf8(dir));
        break;
    }
    if (!m_ffLoaded) {
        m_error = lastError.empty() ? std::string("FFmpeg not found")
                                    : lastError;
        skkbot2::log::error("[RENDER] {}", m_error);
        return false;
    }

    const HwProbe hwProbe = probeHwFrames(m_ffDir);
    skkbot2::log::info("[RENDER] hw probe: {}", hwProbeLine(hwProbe));

    const char* kCurated[] = {
        "libx264",
        "libx265",
        "h264_nvenc",
        "hevc_nvenc",
        "av1_nvenc",
        "h264_amf",
        "hevc_amf",
        "h264_qsv",
        "hevc_qsv",
        "h264_mf",
        "hevc_mf",
        "libsvtav1",
        "libvpx-vp9",
    };
#ifdef GEODE_IS_WINDOWS
    const GpuVendorPresence gpus = detectGpuVendors();
    skkbot2::log::info(
        "[RENDER] DXGI GPUs: queried={} nvidia={} amd={} intel={}",
        gpus.queried ? 1 : 0, gpus.nvidia ? 1 : 0, gpus.amd ? 1 : 0, gpus.intel ? 1 : 0);
    auto canProbeOpenCodec = [&](const AVCodec* codec, AVPixelFormat pixFmt, bool probeSendFrame) -> bool {
        if (!codec) return false;
        AVCodecContext* ctx = m_ff.avcodec_alloc_context3(codec);
        if (!ctx) return false;
        ctx->codec_id = codec->id;
        ctx->width = 256;
        ctx->height = 256;
        ctx->pix_fmt = pixFmt;
        ctx->time_base = AVRational{1, 60};
        ctx->framerate = AVRational{60, 1};
        ctx->bit_rate = 4000000;
        clearLastFfLogMsg();
        ffSetLogQuiet(true);
        if (m_ff.av_log_set_level) m_ff.av_log_set_level(AV_LOG_QUIET);
        int r = m_ff.avcodec_open2(ctx, codec, nullptr);
        if (r >= 0 && probeSendFrame) {
            if (AVFrame* pf = m_ff.av_frame_alloc()) {
                pf->format = pixFmt;
                pf->width = 256;
                pf->height = 256;
                if (m_ff.av_frame_get_buffer(pf, 32) >= 0) {
                    const size_t yBytes = 256u * 256u;
                    std::memset(pf->data[0], 16, yBytes);
                    std::memset(pf->data[1], 128, yBytes / 2);
                    pf->pts = 0;
                    const int sret = m_ff.avcodec_send_frame(ctx, pf);
                    if (sret < 0 && sret != AVERROR(EAGAIN)) {
                        r = sret;
                    }
                }
                m_ff.av_frame_free(&pf);
            }
        }
        if (m_ff.av_log_set_level) m_ff.av_log_set_level(AV_LOG_INFO);
        ffSetLogQuiet(false);
        clearLastFfLogMsg();
        m_ff.avcodec_free_context(&ctx);
        return r >= 0;
    };
#endif

    m_encoderNames.clear();
    const AVCodec* c = nullptr;
    void* it = nullptr;
    while ((c = m_ff.av_codec_iterate(&it)) != nullptr) {
        if (m_ff.av_codec_is_encoder(c) && c->name) {
            const std::string n = c->name;
            bool wanted = false;
            for (const char* want : kCurated) {
                if (n == want) {
                    wanted = true;
                    break;
                }
            }
            if (!wanted) continue;
#ifdef GEODE_IS_WINDOWS
            if (n.find("nvenc") != std::string::npos) {
                if ((gpus.queried && !gpus.nvidia) || !hwProbe.cudaDriver) continue;
                if (n == "av1_nvenc" && !canProbeOpenCodec(c, AV_PIX_FMT_NV12, false)) continue;
            } else if (n.find("_amf") != std::string::npos) {
                if (gpus.queried && !gpus.amd) continue;
            } else if (n.find("_qsv") != std::string::npos) {
                if (gpus.queried && !gpus.intel) continue;
            } else if (n == "h264_mf" || n == "hevc_mf") {
                if (!canProbeOpenCodec(c, AV_PIX_FMT_NV12, true)) continue;
            }
#endif
            m_encoderNames.push_back(n);
        }
    }
    std::string encList;
    for (size_t i = 0; i < m_encoderNames.size(); ++i) {
        if (i > 0) encList += ", ";
        encList += m_encoderNames[i];
    }
    skkbot2::log::info("[RENDER] {} encoder(s) available: [{}]", m_encoderNames.size(), encList);
    return true;
}

bool Renderer::startEncoder(const std::string& outPath) {
    if (!m_ffLoaded) {
        return false;
    }
    int ret = m_ff.avformat_alloc_output_context2(&mFmt, nullptr,
                                                  nullptr, outPath.c_str());
    if (ret < 0 || !mFmt) {
        m_error = "avformat_alloc_output_context2: " + ffErrString(&m_ff, ret);
        return false;
    }

    if (m_encoderSel.empty()) {
        m_error = "no video encoder selected";
        return false;
    }
    mCodec = m_ff.avcodec_find_encoder_by_name(m_encoderSel.c_str());
    if (!mCodec) {
        m_error = "video encoder not found in FFmpeg: " + m_encoderSel;
        return false;
    }
    mCtx = m_ff.avcodec_alloc_context3(mCodec);
    if (!mCtx) {
        m_error = "avcodec_alloc_context3 failed: " + m_encoderSel;
        return false;
    }
    std::string cname = mCodec->name ? mCodec->name : "";
    bool isNvenc = (cname.find("nvenc") != std::string::npos);
    const bool isQsv = (cname.find("_qsv") != std::string::npos);
    const bool isAmf = (cname.find("_amf") != std::string::npos);
    const bool isMf = (cname.size() >= 3 && cname.compare(cname.size() - 3, 3, "_mf") == 0);
    const bool isSvtAv1 = (cname == "libsvtav1");

    m_usingCudaZeroCopy = false;
    m_usingCudaTextureDirect = false;
    m_usingD3D11ZeroCopy = false;
    static constexpr int kCudaTexPoolCount = static_cast<int>(RING_SIZE) + 2;
#ifdef GEODE_IS_WINDOWS
    if (isNvenc && m_cudaZeroCopy && loadFfHw(m_ffDir, s_ffHw)) {
        ret = s_ffHw.hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0);
        if (ret >= 0 && m_hwDeviceCtx) {
            auto* devCtx = reinterpret_cast<AVHWDeviceContext*>(m_hwDeviceCtx->data);
            auto* d3dDev = devCtx ? reinterpret_cast<AVD3D11VADeviceContext*>(devCtx->hwctx) : nullptr;
            if (d3dDev && d3dDev->device) {
                UINT nv12Supp = 0;
                d3dDev->device->CheckFormatSupport(DXGI_FORMAT_NV12, &nv12Supp);
                skkbot2::log::info("[D3D11] device fl={:#x} devBind={:#x} devMisc={:#x} nv12Supp={:#x}",
                    static_cast<unsigned>(d3dDev->device->GetFeatureLevel()),
                    static_cast<unsigned>(d3dDev->BindFlags),
                    static_cast<unsigned>(d3dDev->MiscFlags),
                    static_cast<unsigned>(nv12Supp));
            }
            struct D3D11FramesAttempt {
                const char* label;
                int poolSize;
                UINT bindFlags;
            };
            const D3D11FramesAttempt attempts[] = {
                {"dyn+RT",    0,  D3D11_BIND_RENDER_TARGET},
                {"arr+DEC36", 36, D3D11_BIND_DECODER},
                {"dyn+SR",    0,  D3D11_BIND_SHADER_RESOURCE},
            };
            for (const auto& a : attempts) {
                if (m_hwFramesCtx) {
                    s_ffHw.buffer_unref(&m_hwFramesCtx);
                    m_hwFramesCtx = nullptr;
                }
                m_hwFramesCtx = s_ffHw.hwframe_ctx_alloc(m_hwDeviceCtx);
                if (!m_hwFramesCtx) break;
                AVHWFramesContext* frames = reinterpret_cast<AVHWFramesContext*>(m_hwFramesCtx->data);
                frames->format = AV_PIX_FMT_D3D11;
                frames->sw_format = AV_PIX_FMT_NV12;
                frames->width = static_cast<int>(mWidth & ~1);
                frames->height = static_cast<int>(mHeight & ~1);
                frames->initial_pool_size = a.poolSize;
                if (auto* d3dFrames = reinterpret_cast<AVD3D11VAFramesContext*>(frames->hwctx)) {
                    d3dFrames->BindFlags = a.bindFlags;
                    d3dFrames->MiscFlags = 0;
                }
                ret = s_ffHw.hwframe_ctx_init(m_hwFramesCtx);
                if (ret >= 0) {
                    skkbot2::log::info("[D3D11] hwframe_ctx_init OK ({}, pool={}, bind={:#x})",
                        a.label, a.poolSize, static_cast<unsigned>(a.bindFlags));
                    break;
                }
                skkbot2::log::warn("[D3D11] hwframe_ctx_init failed ({}, pool={}, bind={:#x}): {}",
                    a.label, a.poolSize, static_cast<unsigned>(a.bindFlags), ret);
            }
            if (ret >= 0 && m_hwFramesCtx) {
                if (d3dDev && D3D11Interop::get().init(
                        d3dDev->device, d3dDev->device_context,
                        mWidth, mHeight,
                        d3dDev->lock, d3dDev->unlock, d3dDev->lock_ctx)) {
                    for (size_t i = 0; i < RING_SIZE + 2; ++i) {
                        if (AVFrame* f = m_ff.av_frame_alloc()) {
                            m_cudaFramePool.push_back(f);
                        }
                    }
                    m_usingD3D11ZeroCopy = true;
                    skkbot2::log::info("[RENDER] D3D11 Zero-Copy (WGL_NV_DX_interop2 -> HLSL NV12 -> NVENC) initialized");
                }
            }
            if (!m_usingD3D11ZeroCopy) {
                D3D11Interop::get().destroy();
                if (m_hwFramesCtx) {
                    s_ffHw.buffer_unref(&m_hwFramesCtx);
                    m_hwFramesCtx = nullptr;
                }
                if (m_hwDeviceCtx) {
                    s_ffHw.buffer_unref(&m_hwDeviceCtx);
                    m_hwDeviceCtx = nullptr;
                }
                skkbot2::log::info("[RENDER] D3D11 Zero-Copy unavailable - falling back to CUDA Zero-Copy");
            }
        } else {
            if (m_hwDeviceCtx) {
                s_ffHw.buffer_unref(&m_hwDeviceCtx);
                m_hwDeviceCtx = nullptr;
            }
        }
    }

    if (isNvenc && m_cudaZeroCopy && !m_usingD3D11ZeroCopy) {
        if (loadFfHw(m_ffDir, s_ffHw)) {
            ret = s_ffHw.hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0);
            if (ret >= 0 && m_hwDeviceCtx) {
                m_hwFramesCtx = s_ffHw.hwframe_ctx_alloc(m_hwDeviceCtx);
                if (m_hwFramesCtx) {
                    AVHWFramesContext* frames = reinterpret_cast<AVHWFramesContext*>(m_hwFramesCtx->data);
                    frames->format = AV_PIX_FMT_CUDA;
                    frames->sw_format = AV_PIX_FMT_NV12;
                    frames->width = static_cast<int>(mWidth & ~1);
                    frames->height = static_cast<int>(mHeight & ~1);
                    frames->initial_pool_size = RING_SIZE;
                    ret = s_ffHw.hwframe_ctx_init(m_hwFramesCtx);
                    if (ret >= 0) {
                        AVHWDeviceContext* devCtx = reinterpret_cast<AVHWDeviceContext*>(m_hwFramesCtx ? m_hwDeviceCtx->data : nullptr);
                        AVCUDADeviceContext* cudaDev = devCtx ? reinterpret_cast<AVCUDADeviceContext*>(devCtx->hwctx) : nullptr;
                        if (cudaDev && CudaInterop::get().initContext(cudaDev->cuda_ctx, cudaDev->stream)) {
                            bool regOk = false;
                            bool texDirect = false;
                            if (CudaInterop::get().hasTextureInterop() && mCapture.initCudaTextures(kCudaTexPoolCount)) {
                                bool texOk = true;
                                for (int s = 0; s < mCapture.cudaTexCount(); ++s) {
                                    if (!CudaInterop::get().registerGlTexture(s * 2, mCapture.yTex(s)) ||
                                        !CudaInterop::get().registerGlTexture(s * 2 + 1, mCapture.uvTex(s))) {
                                        texOk = false;
                                        break;
                                    }
                                }
                                if (texOk) {
                                    regOk = true;
                                    texDirect = true;
                                    skkbot2::log::info("[RENDER] CUDA texture-direct interop registered ({} Y/UV pairs, zero PBO alloc)",
                                                       mCapture.cudaTexCount());
                                } else {
                                    skkbot2::log::warn("[RENDER] CUDA texture pool registration failed, falling back to PBO interop");
                                    CudaInterop::get().unregisterAll();
                                }
                            }
                            if (!regOk && mCapture.initPbos()) {
                                regOk = true;
                                for (int s = 0; s < mCapture.pboCount(); ++s) {
                                    if (!CudaInterop::get().registerGlBuffer(s, mCapture.pboId(s))) {
                                        regOk = false;
                                        break;
                                    }
                                }
                            }
                            if (regOk) {
                                for (size_t i = 0; i < RING_SIZE + 2; ++i) {
                                    if (AVFrame* f = m_ff.av_frame_alloc()) {
                                        m_cudaFramePool.push_back(f);
                                    }
                                }
                                m_usingCudaZeroCopy = true;
                                m_usingCudaTextureDirect = texDirect;
                                mCapture.setCudaMode(true);
                                mCapture.setCudaTextureDirect(texDirect);
                                skkbot2::log::info("[RENDER] CUDA Zero-Copy (GPU VRAM -> NVENC) initialized ({})",
                                                   texDirect ? "multi-texture direct, no PBO readback" : "PBO copy");
                            } else {
                                skkbot2::log::warn("[RENDER] CUDA interop registration failed - falling back to CPU readback");
                                CudaInterop::get().destroy();
                            }
                        }
                    }
                }
            }
        }
    }
#endif

    if (!m_usingD3D11ZeroCopy && !m_usingCudaTextureDirect && !mCapture.initPbos()) {
        m_error = "failed to initialize PBO capture buffers";
        return false;
    }

    auto fillContext = [&](bool cbr, AVPixelFormat forcePixFmt = AV_PIX_FMT_NONE) {
        mCtx->codec_id = mCodec->id;
        mCtx->width = static_cast<int>(mWidth & ~1);
        mCtx->height = static_cast<int>(mHeight & ~1);
        if (forcePixFmt != AV_PIX_FMT_NONE) {
            mCtx->pix_fmt = forcePixFmt;
        } else if (m_usingD3D11ZeroCopy) {
            mCtx->pix_fmt = AV_PIX_FMT_D3D11;
#ifdef GEODE_IS_WINDOWS
            mCtx->hw_frames_ctx = s_ffHw.buffer_ref(m_hwFramesCtx);
#endif
        } else if (m_usingCudaZeroCopy) {
            mCtx->pix_fmt = AV_PIX_FMT_CUDA;
#ifdef GEODE_IS_WINDOWS
            mCtx->hw_frames_ctx = s_ffHw.buffer_ref(m_hwFramesCtx);
#endif
        } else if (isSvtAv1) {
            mCtx->pix_fmt = AV_PIX_FMT_YUV420P;
        } else {
            mCtx->pix_fmt = AV_PIX_FMT_NV12;
        }
        mCtx->time_base = AVRational{1, mFps};
        mCtx->framerate = AVRational{mFps, 1};
        if (!isSvtAv1) {
            mCtx->max_b_frames = 0;
        }
        mCtx->gop_size = isNvenc ? (mFps * 4) : mFps;
        mCtx->bit_rate = static_cast<int64_t>(mBitrateMbps) * 1000000LL;
        if (isSvtAv1 && mCtx->bit_rate > 100000000LL) {
            mCtx->bit_rate = 100000000LL;
            skkbot2::log::warn("[RENDER] libsvtav1 bitrate clamped {} -> 100 Mbps (codec limit)",
                               mBitrateMbps);
        }
        if (!isSvtAv1 && !isMf) {
            if (cbr) {
                mCtx->rc_max_rate = mCtx->bit_rate;
                mCtx->rc_buffer_size = static_cast<int>(mCtx->bit_rate);
            } else {
                mCtx->rc_max_rate = mCtx->bit_rate * 12 / 10;
                mCtx->rc_buffer_size = static_cast<int>(mCtx->bit_rate);
            }
        }
        mCtx->color_primaries = AVCOL_PRI_BT709;
        mCtx->color_trc = AVCOL_TRC_BT709;
        mCtx->colorspace = AVCOL_SPC_BT709;
        mCtx->color_range = AVCOL_RANGE_MPEG;
        if (mFmt->oformat->flags & AVFMT_GLOBALHEADER) {
            mCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
    };

    if (isNvenc) {
        struct NvencOpt {
            const char* preset;
            bool cbr;
            bool gpuAny;
        };
        const NvencOpt attempts[] = {
            { "p1",      true,  true },
            { "p4",      true,  true },
            { "medium",  true,  true },
            { "default", false, true },
            { nullptr,   false, false }
        };

        bool opened = false;
        std::string lastErr;
        for (size_t att = 0; att < sizeof(attempts) / sizeof(attempts[0]); ++att) {
            if (att > 0) {
                m_ff.avcodec_free_context(&mCtx);
                mCtx = m_ff.avcodec_alloc_context3(mCodec);
                if (!mCtx) break;
            }
            fillContext(attempts[att].cbr);
            AVDictionary* opts = nullptr;
            if (attempts[att].preset) {
                m_ff.av_dict_set(&opts, "preset", attempts[att].preset, 0);
            }
            if (attempts[att].gpuAny) {
                m_ff.av_dict_set(&opts, "gpu", "any", 0);
            }
            if (att == 0) {
                m_ff.av_dict_set(&opts, "rc-lookahead", "0", 0);
                m_ff.av_dict_set(&opts, "bf", "0", 0);
                m_ff.av_dict_set(&opts, "multipass", "disabled", 0);
                m_ff.av_dict_set(&opts, "spatial-aq", "0", 0);
                m_ff.av_dict_set(&opts, "temporal-aq", "0", 0);
                m_ff.av_dict_set(&opts, "b_ref_mode", "disabled", 0);
                m_ff.av_dict_set(&opts, "surfaces", "32", 0);
                const bool isHevc = m_encoderSel.find("hevc") != std::string::npos
                                 || m_encoderSel.find("265") != std::string::npos;
                if (isHevc) m_ff.av_dict_set(&opts, "tier", "high", 0);
            }
            clearLastFfLogMsg();
            ret = m_ff.avcodec_open2(mCtx, mCodec, &opts);
            m_ff.av_dict_free(&opts);
            if (ret >= 0) {
                opened = true;
                if (att > 0) {
                    skkbot2::log::info("[RENDER] NVENC initialized on fallback attempt {} (preset={})",
                                       att + 1, attempts[att].preset ? attempts[att].preset : "barebones");
                }
                break;
            }
            std::string ffMsg = getLastFfLogMsg();
            lastErr = !ffMsg.empty() ? ffMsg : ffErrString(&m_ff, ret);
            skkbot2::log::warn("[RENDER] NVENC init attempt {} (preset={}, cbr={}) failed: {} (ret={})",
                               att + 1, attempts[att].preset ? attempts[att].preset : "none",
                               attempts[att].cbr, lastErr, ret);
        }

        if (!opened) {
            if (m_usingD3D11ZeroCopy) {
                D3D11Interop::get().destroy();
                for (auto* f : m_cudaFramePool) {
                    if (f) m_ff.av_frame_free(&f);
                }
                m_cudaFramePool.clear();
#ifdef GEODE_IS_WINDOWS
                if (m_hwFramesCtx) {
                    s_ffHw.buffer_unref(&m_hwFramesCtx);
                    m_hwFramesCtx = nullptr;
                }
                if (m_hwDeviceCtx) {
                    s_ffHw.buffer_unref(&m_hwDeviceCtx);
                    m_hwDeviceCtx = nullptr;
                }
#endif
                m_usingD3D11ZeroCopy = false;
            }
            if (m_usingCudaZeroCopy) {
                CudaInterop::get().destroy();
                for (auto* f : m_cudaFramePool) {
                    if (f) m_ff.av_frame_free(&f);
                }
                m_cudaFramePool.clear();
#ifdef GEODE_IS_WINDOWS
                if (m_hwFramesCtx) {
                    s_ffHw.buffer_unref(&m_hwFramesCtx);
                    m_hwFramesCtx = nullptr;
                }
                if (m_hwDeviceCtx) {
                    s_ffHw.buffer_unref(&m_hwDeviceCtx);
                    m_hwDeviceCtx = nullptr;
                }
#endif
                mCapture.setCudaMode(false);
                mCapture.setCudaTextureDirect(false);
                m_usingCudaZeroCopy = false;
                m_usingCudaTextureDirect = false;
            }
            m_ff.avcodec_free_context(&mCtx);
            mCtx = nullptr;
            mCodec = nullptr;
            m_error = "NVENC (" + m_encoderSel + ") failed to initialize: " + lastErr;
            if (m_encoderSel == "hevc_nvenc") {
                m_error += " [Try h264_nvenc or libx264]";
            }
            skkbot2::log::error("[RENDER] {}", m_error);
            return false;
        }
    } else {
        auto applyCodecOpts = [&](AVDictionary** dict) {
            if (isQsv) {
                m_ff.av_dict_set(dict, "preset", "veryfast", 0);
                m_ff.av_dict_set(dict, "async_depth", "4", 0);
            } else if (isAmf) {
                m_ff.av_dict_set(dict, "quality", "speed", 0);
                m_ff.av_dict_set(dict, "usage", "lowlatency", 0);
            } else if (isSvtAv1) {
                m_ff.av_dict_set(dict, "preset", "8", 0);
            } else if (cname == "libvpx-vp9") {
                m_ff.av_dict_set(dict, "deadline", "good", 0);
                m_ff.av_dict_set(dict, "cpu-used", "4", 0);
                m_ff.av_dict_set(dict, "row-mt", "1", 0);
                m_ff.av_dict_set(dict, "threads", "8", 0);
            } else if (cname == "libx264" || cname == "libx265") {
                m_ff.av_dict_set(dict, "preset", "veryfast", 0);
                m_ff.av_dict_set(dict, "threads", "8", 0);
            }
        };

        auto allocSwsIfNeeded = [&]() -> bool {
            if (mCtx->pix_fmt != AV_PIX_FMT_YUV420P) {
                return true;
            }
            m_sws = m_ff.sws_getContext(
                static_cast<int>(mWidth), static_cast<int>(mHeight), AV_PIX_FMT_NV12,
                static_cast<int>(mWidth), static_cast<int>(mHeight), AV_PIX_FMT_YUV420P,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!m_sws) {
                m_error = "sws_getContext failed (NV12 -> YUV420P)";
                m_ff.avcodec_free_context(&mCtx);
                mCtx = nullptr;
                mCodec = nullptr;
                return false;
            }
            m_convFrame = m_ff.av_frame_alloc();
            if (!m_convFrame) {
                m_error = "av_frame_alloc failed for YUV420P conversion frame";
                m_ff.avcodec_free_context(&mCtx);
                mCtx = nullptr;
                mCodec = nullptr;
                return false;
            }
            m_convFrame->format = AV_PIX_FMT_YUV420P;
            m_convFrame->width = static_cast<int>(mWidth);
            m_convFrame->height = static_cast<int>(mHeight);
            const int bret = m_ff.av_frame_get_buffer(m_convFrame, 32);
            if (bret < 0) {
                m_error = "av_frame_get_buffer failed: " + ffErrString(&m_ff, bret);
                m_ff.av_frame_free(&m_convFrame);
                m_convFrame = nullptr;
                m_ff.avcodec_free_context(&mCtx);
                mCtx = nullptr;
                mCodec = nullptr;
                return false;
            }
            return true;
        };

#ifdef GEODE_IS_WINDOWS
        if (isQsv && loadFfHw(m_ffDir, s_ffHw)) {
            if (s_ffHw.hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_QSV, nullptr, nullptr, 0) < 0) {
                m_hwDeviceCtx = nullptr;
            }
        }
#endif

        fillContext(false);
#ifdef GEODE_IS_WINDOWS
        if (isQsv && m_hwDeviceCtx) {
            mCtx->hw_device_ctx = s_ffHw.buffer_ref(m_hwDeviceCtx);
        }
#endif
        AVDictionary* opts = nullptr;
        applyCodecOpts(&opts);
        clearLastFfLogMsg();
        ret = m_ff.avcodec_open2(mCtx, mCodec, &opts);
        m_ff.av_dict_free(&opts);
        std::string firstErr = ret < 0 ? getLastFfLogMsg() : std::string();
        if (ret < 0) {
            AVDictionary* bareOpts = nullptr;
            if (cname == "libx264" || cname == "libx265") {
                m_ff.av_dict_set(&bareOpts, "threads", "8", 0);
            }
            clearLastFfLogMsg();
            ret = m_ff.avcodec_open2(mCtx, mCodec, &bareOpts);
            m_ff.av_dict_free(&bareOpts);
            if (ret < 0 && firstErr.empty()) {
                firstErr = getLastFfLogMsg();
            }
        }
        if (ret < 0 && !isQsv && !isAmf && !isMf && !isSvtAv1) {
            m_ff.avcodec_free_context(&mCtx);
            mCtx = m_ff.avcodec_alloc_context3(mCodec);
            if (!mCtx) {
                m_error = "avcodec_alloc_context3 failed: " + m_encoderSel;
                return false;
            }
            fillContext(false, AV_PIX_FMT_YUV420P);
            AVDictionary* opts2 = nullptr;
            applyCodecOpts(&opts2);
            clearLastFfLogMsg();
            ret = m_ff.avcodec_open2(mCtx, mCodec, &opts2);
            m_ff.av_dict_free(&opts2);
            if (ret < 0) {
                AVDictionary* bareOpts2 = nullptr;
                if (cname == "libx264" || cname == "libx265") {
                    m_ff.av_dict_set(&bareOpts2, "threads", "8", 0);
                }
                clearLastFfLogMsg();
                ret = m_ff.avcodec_open2(mCtx, mCodec, &bareOpts2);
                m_ff.av_dict_free(&bareOpts2);
            }
        }
        if (ret < 0) {
            std::string ffMsg = getLastFfLogMsg();
            if (ffMsg.empty()) ffMsg = firstErr;
            std::string err = !ffMsg.empty() ? ffMsg : ffErrString(&m_ff, ret);
            if (isQsv) {
                err += " [Intel GPU / QSV driver required]";
            } else if (isAmf) {
                err += " [AMD GPU / AMF driver required]";
            }
            m_ff.avcodec_free_context(&mCtx);
            mCtx = nullptr;
            mCodec = nullptr;
#ifdef GEODE_IS_WINDOWS
            if (m_hwDeviceCtx) {
                s_ffHw.buffer_unref(&m_hwDeviceCtx);
                m_hwDeviceCtx = nullptr;
            }
#endif
            m_error = "encoder failed to initialize: " + m_encoderSel + " (" + err + ")";
            return false;
        }
        if (!allocSwsIfNeeded()) {
            return false;
        }
    }
    const bool isHwCodec = isNvenc || isQsv || isAmf || isMf;
    mUsingNvenc = isHwCodec;
    m_encoderUsed = cname;
    skkbot2::log::info("[RENDER] encoder: {} ({})", m_encoderUsed,
                       isHwCodec ? "hardware" : "software");

    AVStream* vs = m_ff.avformat_new_stream(mFmt, mCodec);
    if (!vs) {
        m_error = "avformat_new_stream";
        return false;
    }
    ret = m_ff.avcodec_parameters_from_context(vs->codecpar, mCtx);
    if (ret < 0) {
        m_error = "avcodec_parameters_from_context";
        return false;
    }
    vs->time_base = mCtx->time_base;

    if (m_audioEnabled && AudioCapture::get().active()) {
        if (!setupAudioStream()) {
            skkbot2::log::warn("[RENDER] audio stream disabled: {}",
                               m_error);
            m_audioEnabled = false;
        }
    }

    clearLastFfLogMsg();
    ret = m_ff.avio_open(&mFmt->pb, outPath.c_str(), AVIO_FLAG_WRITE);
    if (ret < 0) {
        std::string ffMsg = getLastFfLogMsg();
        m_error = "avio_open: " + (!ffMsg.empty() ? ffMsg : ffErrString(&m_ff, ret));
        skkbot2::log::error("[RENDER] avio_open failed for '{}': {} (ret={})", outPath, m_error, ret);
        return false;
    }

    ret = m_ff.avformat_write_header(mFmt, nullptr);
    if (ret < 0) {
        m_error = "avformat_write_header: " + ffErrString(&m_ff, ret);
        return false;
    }
    skkbot2::log::info(
        "[RENDER DIAG] tb: codec={}/{} stream={}/{} fps={} nvenc={}",
        mCtx->time_base.num, mCtx->time_base.den,
        mFmt->streams[0]->time_base.num, mFmt->streams[0]->time_base.den,
        mFps, mUsingNvenc ? 1 : 0);

    mPkt = m_ff.av_packet_alloc();
    if (!mPkt) {
        m_error = "packet alloc";
        return false;
    }
    m_yuvIdx = 0;
    if (!m_usingCudaZeroCopy) {
        for (auto& f : mYuvFrames) {
            f = m_ff.av_frame_alloc();
            if (!f) {
                m_error = "frame alloc";
                return false;
            }
            f->format = AV_PIX_FMT_NV12;
            f->width = static_cast<int>(mWidth);
            f->height = static_cast<int>(mHeight);
            f->linesize[0] = static_cast<int>(mWidth);
            f->linesize[1] = static_cast<int>(mWidth);
            if (m_ff.av_frame_get_buffer(f, 32) < 0) {
                m_error = "frame buffer alloc";
                return false;
            }
        }
    }

    return true;
}

void Renderer::encodeOneFrame(const uint8_t* nv12, int64_t pts, bool alreadyOwned, int slot) {
    if (!mPkt || !mCtx || !mFmt) {
        if (slot >= 0) mCapture.releaseSlot(slot);
        else if (alreadyOwned) mCapture.releaseSync();
        return;
    }

    auto drainPackets = [this]() {
        const double drainT0 = nowS();
        while (true) {
            int ret = m_ff.avcodec_receive_packet(mCtx, mPkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            if (ret < 0) {
                break;
            }
            const int64_t rawPts = mPkt->pts;
            const int64_t rawDts = mPkt->dts;
            m_ff.av_packet_rescale_ts(mPkt, mCtx->time_base,
                                      mFmt->streams[0]->time_base);
            if (m_diagPackets < 10) {
                skkbot2::log::info(
                    "[RENDER DIAG] pkt#{} sent={} raw pts={} dts={} "
                    "dur={} -> resc pts={} dts={}",
                    m_diagPackets++, m_lastSentPts, rawPts, rawDts,
                    mPkt->duration, mPkt->pts, mPkt->dts);
            }
            mPkt->stream_index = 0;
            enqueueMuxPacket(mPkt);
            if (!mPkt) break;
        }
        m_encDrainMs += (nowS() - drainT0) * 1e3;
    };

    const size_t ySize = static_cast<size_t>(mWidth) * mHeight;
    AVFrame* f = mYuvFrames[m_yuvIdx];
    m_yuvIdx = (m_yuvIdx + 1) % ENC_FRAMES;
    if (!f) {
        if (slot >= 0) mCapture.releaseSlot(slot);
        else if (alreadyOwned) mCapture.releaseSync();
        return;
    }
    if (m_ff.av_frame_make_writable(f) < 0) {
        skkbot2::log::error("[RENDER] av_frame_make_writable failed — frame dropped");
        if (slot >= 0) mCapture.releaseSlot(slot);
        else if (alreadyOwned) mCapture.releaseSync();
        return;
    }
    const double copyT0 = nowS();
    if (f->linesize[0] == static_cast<int>(mWidth) &&
        f->linesize[1] == static_cast<int>(mWidth)) {
        std::memcpy(f->data[0], nv12, ySize);
        std::memcpy(f->data[1], nv12 + ySize, ySize / 2);
    } else {
        for (int r = 0; r < static_cast<int>(mHeight); r++) {
            std::memcpy(f->data[0] + static_cast<size_t>(r) * f->linesize[0],
                        nv12 + static_cast<size_t>(r) * mWidth, mWidth);
        }
        for (int r = 0; r < static_cast<int>(mHeight) / 2; r++) {
            std::memcpy(f->data[1] + static_cast<size_t>(r) * f->linesize[1],
                        nv12 + ySize + static_cast<size_t>(r) * mWidth, mWidth);
        }
    }
    if (!alreadyOwned) {
        m_encCopyMs += (nowS() - copyT0) * 1e3;
    }

    if (slot >= 0) {
        mCapture.releaseSlot(slot);
        m_qCv.notify_one();
    } else if (alreadyOwned) {
        mCapture.releaseSync();
    }
    const int64_t sentPts = m_videoPts++;
    f->pts = sentPts;
    m_lastSentPts = sentPts;

    AVFrame* sendF = f;
    if (m_sws && m_convFrame) {
        if (m_ff.av_frame_make_writable(m_convFrame) < 0) {
            skkbot2::log::error("[RENDER] av_frame_make_writable(convFrame) failed — frame dropped");
            return;
        }
        const double swsT0 = nowS();
        m_ff.sws_scale(m_sws,
                       reinterpret_cast<const uint8_t* const*>(f->data),
                       f->linesize, 0, static_cast<int>(mHeight),
                       m_convFrame->data, m_convFrame->linesize);
        m_encSwsMs += (nowS() - swsT0) * 1e3;
        m_convFrame->pts = sentPts;
        sendF = m_convFrame;
    }

    drainPackets();
    int sendRet = 0;
    const double sendT0 = nowS();
    const double drainBefore = m_encDrainMs;
    for (int attempt = 0; attempt < 500; attempt++) {
        sendRet = m_ff.avcodec_send_frame(mCtx, sendF);
        if (sendRet == 0) {
            break;
        }
        if (sendRet == AVERROR(EAGAIN)) {
            m_encEagain++;
            drainPackets();
            continue;
        }
        skkbot2::log::error("[RENDER] send_frame: {}", ffErrString(&m_ff, sendRet));
        m_encSendMs += (nowS() - sendT0) * 1e3 - (m_encDrainMs - drainBefore);
        return;
    }
    m_encSendMs += (nowS() - sendT0) * 1e3 - (m_encDrainMs - drainBefore);
    if (sendRet == AVERROR(EAGAIN)) {
        skkbot2::log::error("[RENDER] send_frame stayed EAGAIN вЂ” frame dropped");
        return;
    }
    drainPackets();
    mEncodedFrames.fetch_add(1, std::memory_order_release);
}

void Renderer::encodeCudaFrame(AVFrame* hwFrame, int64_t pts, int slot) {
    if (!mPkt || !mCtx || !mFmt || !hwFrame) {
        if (slot >= 0) {
            if (m_usingCudaTextureDirect) {
                mCapture.releaseTexSlot(slot);
            } else {
                mCapture.releaseSlot(slot);
            }
        }
        if (hwFrame) m_ff.av_frame_unref(hwFrame);
        return;
    }

    if (slot >= 0) {
        if (m_usingCudaTextureDirect) {
            mCapture.releaseTexSlot(slot);
        } else {
            mCapture.releaseSlot(slot);
        }
        m_qCv.notify_one();
    }

    auto drainPackets = [this]() {
        const double drainT0 = nowS();
        while (true) {
            int ret = m_ff.avcodec_receive_packet(mCtx, mPkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            if (ret < 0) {
                break;
            }
            m_ff.av_packet_rescale_ts(mPkt, mCtx->time_base, mFmt->streams[0]->time_base);
            mPkt->stream_index = 0;
            enqueueMuxPacket(mPkt);
            if (!mPkt) break;
        }
        m_encDrainMs += (nowS() - drainT0) * 1e3;
    };

    const int64_t sentPts = m_videoPts++;
    hwFrame->pts = sentPts;
    m_lastSentPts = sentPts;

    drainPackets();
    const double sendT0 = nowS();
    int sendRet = 0;
    for (int attempt = 0; attempt < 500; attempt++) {
        sendRet = m_ff.avcodec_send_frame(mCtx, hwFrame);
        if (sendRet == 0) {
            break;
        }
        if (sendRet == AVERROR(EAGAIN)) {
            m_encEagain++;
            drainPackets();
            continue;
        }
        skkbot2::log::error("[RENDER] send_frame(CUDA): {}", ffErrString(&m_ff, sendRet));
        break;
    }
    m_encSendMs += (nowS() - sendT0) * 1e3;
    drainPackets();
    mEncodedFrames.fetch_add(1, std::memory_order_release);

    m_ff.av_frame_unref(hwFrame);
    {
        std::lock_guard lk(m_qMu);
        m_cudaFramePool.push_back(hwFrame);
    }
}

void Renderer::flush() {
    if (!mFmt || !mCtx) {
        return;
    }
    m_ff.avcodec_send_frame(mCtx, nullptr);
    while (true) {
        int ret = m_ff.avcodec_receive_packet(mCtx, mPkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            break;
        }
        m_ff.av_packet_rescale_ts(mPkt, mCtx->time_base,
                                  mFmt->streams[0]->time_base);
        mPkt->stream_index = 0;
        enqueueMuxPacket(mPkt);
        if (!mPkt) break;
    }
    if (m_audioThread.joinable()) {
        {
            std::lock_guard lk(m_audioQMu);
            m_audioQClosed = true;
        }
        m_audioQCv.notify_all();
        m_audioThread.join();
    } else {
        flushAudio();
    }
    if (m_muxThread.joinable()) {
        {
            std::lock_guard lk(m_muxMu);
            m_muxClosed = true;
        }
        m_muxCv.notify_all();
        m_muxThread.join();
    }
    {
        int ret = m_ff.av_write_trailer(mFmt);
        if (ret < 0) {
            skkbot2::log::error("[RENDER] av_write_trailer: {}",
                                ffErrString(&m_ff, ret));
        }
    }
}

void Renderer::freeEncoder() {
    if (mPkt) {
        m_ff.av_packet_free(&mPkt);
        mPkt = nullptr;
    }
    {
        std::lock_guard<std::mutex> lk(m_muxMu);
        for (AVPacket* p : m_muxQueue) {
            if (p) m_ff.av_packet_free(&p);
        }
        m_muxQueue.clear();
        for (AVPacket* p : m_muxPool) {
            if (p) m_ff.av_packet_free(&p);
        }
        m_muxPool.clear();
    }
    if (m_usingD3D11ZeroCopy) {
        D3D11Interop::get().flushAndReleaseViews();
    }
    if (mCtx) {
        m_ff.avcodec_free_context(&mCtx);
        mCtx = nullptr;
    }
    if (m_sws) {
        m_ff.sws_freeContext(m_sws);
        m_sws = nullptr;
    }
    if (m_convFrame) {
        m_ff.av_frame_free(&m_convFrame);
        m_convFrame = nullptr;
    }
    for (auto& f : mYuvFrames) {
        if (f) {
            m_ff.av_frame_free(&f);
            f = nullptr;
        }
    }
    {
        std::lock_guard<std::mutex> lk(m_qMu);
        for (AVFrame* f : m_cudaFramePool) {
            if (f) m_ff.av_frame_free(&f);
        }
        m_cudaFramePool.clear();
    }
    if (mFmt) {
        if (mFmt->pb) {
            m_ff.avio_close(mFmt->pb);
        }
        m_ff.avformat_free_context(mFmt);
        mFmt = nullptr;
    }
    mCodec = nullptr;
    freeAudio();
}

void Renderer::applySettings(const RenderSettings& s) {
    mWidth = s.width;
    mHeight = s.height;
    mFps = s.fps;
    if (mFps < 1) mFps = 1;
    if (mFps > 240) mFps = 240;
    mBitrateMbps = s.bitrateMbps;
    if (mBitrateMbps < 1) mBitrateMbps = 1;
    if (mBitrateMbps > 300) mBitrateMbps = 300;
    m_audioWanted = s.audioEnabled;
    m_audioEnabled = s.audioEnabled;
    m_audioCodecSel = s.audioCodec.empty() ? std::string("aac") : s.audioCodec;
    m_audioBitrate = s.audioBitrate;
    if (m_audioBitrate < 32) m_audioBitrate = 32;
    if (m_audioBitrate > 1024) m_audioBitrate = 1024;
    m_musicVolume = std::clamp(s.musicVolume, 0.0f, 1.0f);
    m_sfxVolume = std::clamp(s.sfxVolume, 0.0f, 1.0f);
    m_fadeInSeconds = s.fadeInSeconds;
    if (m_fadeInSeconds < 0.0) m_fadeInSeconds = 0.0;
    if (m_fadeInSeconds > 10.0) m_fadeInSeconds = 10.0;
    m_fadeOutSeconds = s.fadeOutSeconds;
    if (m_fadeOutSeconds < 0.0) m_fadeOutSeconds = 0.0;
    if (m_fadeOutSeconds > 10.0) m_fadeOutSeconds = 10.0;
    m_audioFadeInSec = s.audioFadeInSec;
    if (m_audioFadeInSec < 0.0) m_audioFadeInSec = 0.0;
    if (m_audioFadeInSec > 10.0) m_audioFadeInSec = 10.0;
    m_audioFadeOutSec = s.audioFadeOutSec;
    if (m_audioFadeOutSec < 0.0) m_audioFadeOutSec = 0.0;
    if (m_audioFadeOutSec > 10.0) m_audioFadeOutSec = 10.0;
    m_cudaZeroCopy = s.cudaZeroCopy;
    m_fastRender = s.fastRender;
    m_shaderScale = std::clamp(s.shaderScale, 0.25f, 1.0f);
}

Renderer::RenderSettings Renderer::settings() const {
    RenderSettings s{};
    s.width = mWidth;
    s.height = mHeight;
    s.fps = mFps;
    s.bitrateMbps = mBitrateMbps;
    s.cudaZeroCopy = m_cudaZeroCopy;
    s.fastRender = m_fastRender;
    s.shaderScale = m_shaderScale;
    s.audioEnabled = m_audioWanted;
    s.audioCodec = m_audioCodecSel;
    s.audioBitrate = m_audioBitrate;
    s.musicVolume = m_musicVolume;
    s.sfxVolume = m_sfxVolume;
    s.fadeInSeconds = m_fadeInSeconds;
    s.fadeOutSeconds = m_fadeOutSeconds;
    s.audioFadeInSec = m_audioFadeInSec;
    s.audioFadeOutSec = m_audioFadeOutSec;
    return s;
}

bool Renderer::hasAudioCodec(const std::string& name) const {
    if (!m_ffLoaded || name.empty()) {
        return false;
    }
    return m_ff.avcodec_find_encoder_by_name(name.c_str()) != nullptr;
}

bool Renderer::setupAudioStream() {
    auto& ac = AudioCapture::get();
    m_audioSampleRate = ac.sampleRate();
    m_audioChannels = ac.channels();
    m_audioCodecUsed.clear();

    if (m_audioChannels != 2) {
        m_error = "audio: expected a stereo mix, got " +
                  std::to_string(m_audioChannels) + " channels";
        return false;
    }

    std::vector<std::string> candidates;
    candidates.push_back(m_audioCodecSel);
    candidates.push_back("aac");

    m_audioCodec = nullptr;
    m_audioCtx = nullptr;
    for (const auto& name : candidates) {
        const AVCodec* codec = m_ff.avcodec_find_encoder_by_name(name.c_str());
        if (!codec) {
            continue;
        }
        if (name == "libopus" && m_audioSampleRate != 48000) {
            continue;
        }
        AVCodecContext* ctx = m_ff.avcodec_alloc_context3(codec);
        if (!ctx) {
            continue;
        }
        ctx->codec_type = AVMEDIA_TYPE_AUDIO;
        ctx->ch_layout = AV_CHANNEL_LAYOUT_STEREO;
        ctx->sample_rate = m_audioSampleRate;
        ctx->sample_fmt =
            (name == "libopus") ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_FLTP;
        ctx->bit_rate = static_cast<int64_t>(m_audioBitrate) * 1000LL;
        ctx->time_base = AVRational{1, m_audioSampleRate};
        if (mFmt->oformat->flags & AVFMT_GLOBALHEADER) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (m_ff.avcodec_open2(ctx, codec, nullptr) < 0) {
            m_ff.avcodec_free_context(&ctx);
            continue;
        }
        m_audioCodec = codec;
        m_audioCtx = ctx;
        m_audioCodecUsed = name;
        break;
    }
    if (!m_audioCtx) {
        m_error = "no usable audio codec (tried: " + m_audioCodecSel +
                  ", aac)";
        return false;
    }

    const int frameSize = m_audioCtx->frame_size > 0 ? m_audioCtx->frame_size
                                                     : 1024;
    m_audioFrame = m_ff.av_frame_alloc();
    m_audioPkt = m_ff.av_packet_alloc();
    if (!m_audioFrame || !m_audioPkt) {
        m_error = "audio frame/pkt alloc";
        freeAudio();
        return false;
    }
    m_audioFrame->format = m_audioCtx->sample_fmt;
    m_audioFrame->ch_layout = m_audioCtx->ch_layout;
    m_audioFrame->nb_samples = frameSize;
    if (m_ff.av_frame_get_buffer(m_audioFrame, 32) < 0) {
        m_error = "audio frame buffer alloc";
        freeAudio();
        return false;
    }

    m_audioStream = m_ff.avformat_new_stream(mFmt, m_audioCodec);
    if (!m_audioStream) {
        m_error = "avformat_new_stream (audio)";
        freeAudio();
        return false;
    }
    if (m_ff.avcodec_parameters_from_context(m_audioStream->codecpar,
                                             m_audioCtx) < 0) {
        m_error = "avcodec_parameters_from_context (audio)";
        freeAudio();
        return false;
    }
    m_audioStream->time_base = m_audioCtx->time_base;

    m_audioPts = 0;
    m_audioPackets = 0;
    m_audioAccum.clear();
    m_audioFadeDiag = 0;
    m_lastAudioBlockPts = -1;
    m_lastAudioBlockHash = 0;
    m_lastAudioBlockHashValid = false;
    m_audioBlockAnomalyCount = 0;
    m_audioBlockDiagCount = 0;
    m_muxAudioPkts = 0;
    m_muxAudioErrs = 0;
    skkbot2::log::info(
        "[RENDER] audio stream: {} @ {} kbps, {} Hz x {} ch ({} fps codec) "
        "fade: in={:.1f}s out={:.1f}s",
        m_audioCodecUsed, m_audioBitrate, m_audioSampleRate, m_audioChannels,
        frameSize, m_audioFadeInSec, m_audioFadeOutSec);
    return true;
}

void Renderer::audioPump(double levelTime) {
    if (!m_audioEnabled || !m_audioCtx) {
        return;
    }
    AudioCapture::get().pump(levelTime);
    if (mCapturedFrames.load(std::memory_order_acquire) > 0) {
        {
            std::lock_guard lk(m_audioQMu);
            m_audioWorkPending = true;
        }
        m_audioQCv.notify_one();
    }
}

void Renderer::logPerfSnapshot(GJBaseGameLayer* ) {
    if (mFps <= 0 || mLastPts < 0) return;
    const int64_t step = std::max<int64_t>(1, static_cast<int64_t>(mFps) * 2);
    if (mLastPts % step != 0) return;
    const double now = nowS();
    if (m_perfLastLogS > 0.0 && (now - m_perfLastLogS) < 0.5) return;

    const auto captured = mCapturedFrames.load();
    const auto encoded = mEncodedFrames.load();
    const double dtWall = m_perfLastLogS > 0.0 ? (now - m_perfLastLogS) : 0.0;
    const uint64_t dCaptured = captured - m_perfLastCaptured;
    const uint64_t dEncoded = encoded - m_perfLastEncoded;
    const uint64_t dDrive = m_driveCalls - m_perfLastDriveCalls;
    const uint64_t dSteps = m_stepCount - m_perfLastStepCount;
    const double dGrabMs = m_grabMs - m_perfLastGrabMs;
    const uint64_t dGrabN = m_grabN - m_perfLastGrabN;

    double dStageMs[7] = {};
    for (int i = 0; i < 7; ++i) {
        dStageMs[i] = (m_stageMs[i] - m_perfLastStageMs[i]) * 1e3;
        m_perfLastStageMs[i] = m_stageMs[i];
    }
    double dSimMs[static_cast<size_t>(SimStage::Count)] = {};
    uint64_t dSimCalls[static_cast<size_t>(SimStage::Count)] = {};
    for (size_t i = 0; i < static_cast<size_t>(SimStage::Count); ++i) {
        dSimMs[i] = (m_simStageSec[i] - m_perfLastSimSec[i]) * 1e3;
        dSimCalls[i] = m_simStageCalls[i] - m_perfLastSimCalls[i];
        m_perfLastSimSec[i] = m_simStageSec[i];
        m_perfLastSimCalls[i] = m_simStageCalls[i];
    }

    size_t qDepth = 0;
    {
        std::lock_guard lk(m_qMu);
        qDepth = (m_wr + RING_SIZE - m_rd) % RING_SIZE;
    }

    const double denom = dCaptured > 0 ? static_cast<double>(dCaptured) : 1.0;
    const double driveHz = dtWall > 0.0 ? static_cast<double>(dDrive) / dtWall : 0.0;
    const double capFps = dtWall > 0.0 ? static_cast<double>(dCaptured) / dtWall : 0.0;
    const double encFps = dtWall > 0.0 ? static_cast<double>(dEncoded) / dtWall : 0.0;

    skkbot2::log::info(
        "[RENDER] perf: t={:.1f}s dt={:.2f}s cap={} enc={} capFps={:.1f} "
        "encFps={:.1f} driveHz={:.1f} steps={} batch={} fast={} "
        "q={}/{} pboGate={} grabAvg={:.2f}ms "
        "stageMs/f: drive={:.3f} sim={:.3f} grab={:.3f} preview={:.3f} "
        "viewUi={:.3f} swap={:.3f} frame={:.3f} outside={:.3f}",
        static_cast<double>(mLastPts) / mFps, dtWall, dCaptured, dEncoded, capFps,
        encFps, driveHz, dSteps, m_batchLimit, m_fastRender ? "on" : "off",
        qDepth, RING_SIZE, mPboGateFrames,
        dGrabN > 0 ? dGrabMs / dGrabN : 0.0,
        dStageMs[0] / denom, dStageMs[1] / denom, dStageMs[2] / denom,
        dStageMs[3] / denom, dStageMs[4] / denom, dStageMs[5] / denom,
        dStageMs[6] / denom,
        std::max(0.0, (dtWall * 1000.0 / denom) - dStageMs[6] / denom - dStageMs[2] / denom));
    skkbot2::log::info(
        "[RENDER] simProf ms/f: seedGroup={:.3f}({}) moveActions={:.3f}({}) "
        "updateVis={:.3f}({}) playUpdate={:.3f}({})",
        dSimMs[0] / denom, dSimCalls[0],
        dSimMs[1] / denom, dSimCalls[1],
        dSimMs[2] / denom, dSimCalls[2],
        dSimMs[3] / denom, dSimCalls[3]);

    m_perfLastLogS = now;
    m_perfLastCaptured = captured;
    m_perfLastEncoded = encoded;
    m_perfLastDriveCalls = m_driveCalls;
    m_perfLastStepCount = m_stepCount;
    m_perfLastGrabMs = m_grabMs;
    m_perfLastGrabN = m_grabN;
}

void Renderer::logAvSync(GJBaseGameLayer* layer) {
    if (!m_audioEnabled || !m_audioCtx || mFps <= 0 || mLastPts < 0) {
        return;
    }
    const int64_t step = std::max<int64_t>(1, static_cast<int64_t>(mFps) * 2);
    if (mLastPts % step != 0 || mLastPts == m_avSyncLogPts) {
        return;
    }
    m_avSyncLogPts = mLastPts;
    auto& ac = AudioCapture::get();
    const double videoT = static_cast<double>(mLastPts) / static_cast<double>(mFps);
    const double simT = layer
                            ? layer->m_gameState.m_levelTime - m_audioAnchor
                            : 0.0;
    const double audioT = ac.producedSeconds();
    const double mixT = ac.mixerSeconds();
    const double pre = ac.prerollRemainSeconds();
    const double drift = audioT - videoT;
    std::string contentNote;
    double contentSpeed = 0.0;
    if (m_avSyncHasPrev) {
        const double dv = static_cast<double>(mLastPts - m_avSyncPrevPts) /
                          static_cast<double>(mFps);
        const double ds = simT - m_avSyncPrevSim;
        if (dv > 0.0) {
            contentSpeed = ds / dv;
            const double want = std::max(0.001, mSpeed);
            if (std::abs(contentSpeed - want) > 0.05 * want) {
                contentNote = fmt::format(
                    "  << CONTENT SPEED OFF: want {:.3f}x", want);
                skkbot2::log::warn(
                    "[RENDER] av-sync: content speed {:.3f}x over "
                    "video {:.1f}-{:.1f}s (want {:.3f}x) - the level moved "
                    "{:+.3f}s of sim time in {:.3f}s of video",
                    contentSpeed,
                    static_cast<double>(m_avSyncPrevPts) / mFps, videoT,
                    want, ds, dv);
            }
        }
    }
    m_avSyncPrevPts = mLastPts;
    m_avSyncPrevSim = simT;
    m_avSyncHasPrev = true;
    if (m_audioKickUnknown) {
        contentNote = m_audioKickResolved
            ? "  << audio kick was UNKNOWN and the deferred restart fired"
            : "  << audio kick UNKNOWN, deferred restart never fired";
    }
    const double trackT = musicPositionSeconds();
    const double fmodT = ac.fmodTime();
    const double pumpedT = ac.sampleRate() > 0
                               ? static_cast<double>(ac.pumpedSamples()) / ac.sampleRate()
                               : 0.0;
    const double dspT = ac.sampleRate() > 0
                            ? static_cast<double>(ac.dspSamplesProduced()) / ac.sampleRate()
                            : 0.0;
    const double encT = ac.time();
    skkbot2::log::info(
        "[RENDER] av-sync: video={:.3f}s sim={:+.3f}s audio={:.3f}s "
        "mixer={:.3f}s preroll={:.3f}s track={:.3f}s fmodT={:.3f}s "
        "pumped={:.3f}s dsp={:.3f}s(cb={}) encT={:.3f}s "
        "drift(audio-video)={:+.3f}s drift(sim-video)={:+.3f}s content={:.3f}x{}",
        videoT, simT, audioT, mixT, pre, trackT, fmodT, pumpedT, dspT,
        ac.dspCallbackCount(), encT, drift, simT - videoT, contentSpeed, contentNote);
    if (std::abs(drift) > 0.25) {
        skkbot2::log::warn(
            "[RENDER] av-sync: audio and video drifted apart by {:+.3f}s at "
            "video {:.3f}s - the written track is NOT aligned with the frames",
            drift, videoT);
    }
}

void Renderer::audioEncodePending() {
    if (!m_audioCtx || !m_audioPkt) {
        return;
    }
    if (mCapturedFrames.load(std::memory_order_acquire) == 0) {
        m_audioAccum.clear();
        return;
    }
    const int frameSize =
        m_audioCtx->frame_size > 0 ? m_audioCtx->frame_size : 1024;
    AudioCapture::get().drain(
        m_audioAccum, frameSize,
        [this](const float* block, int64_t pts) {
            this->writeAudioBlock(block, pts);
        });
}

void Renderer::writeAudioBlock(const float* block, int64_t pts) {
    if (!m_audioCtx || !m_audioFrame || !m_audioPkt) {
        return;
    }
    const int frameSize =
        m_audioCtx->frame_size > 0 ? m_audioCtx->frame_size : 1024;

    {
        uint64_t h = 1469598103934665603ull;
        const auto* bytes = reinterpret_cast<const uint8_t*>(block);
        const size_t nbytes = static_cast<size_t>(frameSize) * 2 * sizeof(float);
        for (size_t i = 0; i < nbytes; ++i) {
            h ^= bytes[i];
            h *= 1099511628211ull;
        }
        float peak = 0.0f;
        for (int i = 0; i < frameSize * 2; ++i) {
            const float a = std::abs(block[i]);
            if (a > peak) peak = a;
        }
        if (m_audioBlockDiagCount < 5) {
            ++m_audioBlockDiagCount;
            skkbot2::log::info(
                "[RENDER] audio-block #{}: pts={} t={:.3f}s frameSize={} peak={:.4f} hash={:016x}",
                m_audioBlockDiagCount, pts,
                m_audioSampleRate > 0 ? static_cast<double>(pts) / m_audioSampleRate : 0.0,
                frameSize, peak, h);
        }
        const bool sameHash = m_lastAudioBlockHashValid && h == m_lastAudioBlockHash && peak > 1e-6f;
        const bool badPts = m_lastAudioBlockPts >= 0 && pts != m_lastAudioBlockPts + frameSize;
        if ((sameHash || badPts) && m_audioBlockAnomalyCount < 50) {
            ++m_audioBlockAnomalyCount;
            skkbot2::log::warn(
                "[RENDER] audio-block anomaly #{}: pts={} expected={} sameHash={} "
                "peak={:.4f} hash={:016x} prevHash={:016x} frameSize={} t={:.3f}s",
                m_audioBlockAnomalyCount, pts,
                m_lastAudioBlockPts >= 0 ? m_lastAudioBlockPts + frameSize : -1,
                sameHash ? 1 : 0, peak, h, m_lastAudioBlockHash, frameSize,
                m_audioSampleRate > 0 ? static_cast<double>(pts) / m_audioSampleRate : 0.0);
        }
        m_lastAudioBlockPts = pts;
        m_lastAudioBlockHash = h;
        m_lastAudioBlockHashValid = true;
    }

    double gain = 1.0;
    if (m_audioFadeInSec > 0.0 && m_audioSampleRate > 0) {
        const double t = static_cast<double>(pts) / m_audioSampleRate;
        if (t < m_audioFadeInSec) {
            gain = std::max(t / m_audioFadeInSec, 0.0);
        }
    }
    const double fadeRemain = m_audioFadeOutRemain.load(std::memory_order_relaxed);
    if (m_audioFadeOutSec > 0.0 && fadeRemain < m_audioFadeOutSec) {
        gain = std::min(gain, std::max(fadeRemain / m_audioFadeOutSec, 0.0));
    }
    const float gainF = static_cast<float>(gain);

    if (m_audioFadeDiag < 4 || (gain < 1.0 && m_audioFadeDiag < 12 &&
        (pts / 2048) > static_cast<int64_t>(m_audioFadeDiag))) {
        skkbot2::log::info(
            "[RENDER] audio-fade diag: blk#{} pts={} t={:.3f}s gain={:.3f} "
            "fade(in={:.1f}s out={:.1f}s remain={:.3f}) sr={} ctxSR={} fmt={}",
            m_audioFadeDiag, pts,
            m_audioSampleRate > 0 ? static_cast<double>(pts) / m_audioSampleRate
                                  : 0.0,
            gain, m_audioFadeInSec, m_audioFadeOutSec, fadeRemain,
            m_audioSampleRate,
            m_audioCtx ? m_audioCtx->sample_rate : -1,
            m_audioCtx ? static_cast<int>(m_audioCtx->sample_fmt) : -1);
        ++m_audioFadeDiag;
    }

    if (m_ff.av_frame_make_writable) {
        const int mw = m_ff.av_frame_make_writable(m_audioFrame);
        if (mw < 0) {
            skkbot2::log::error("[RENDER] audio av_frame_make_writable: {}",
                                ffErrString(&m_ff, mw));
            return;
        }
    }
    m_audioFrame->nb_samples = frameSize;

    if (m_audioCtx->sample_fmt == AV_SAMPLE_FMT_FLT) {
        if (gainF != 1.0f) {
            float* out = reinterpret_cast<float*>(m_audioFrame->data[0]);
            const int n = frameSize * 2;
            for (int i = 0; i < n; ++i) out[i] = block[i] * gainF;
        } else {
            std::memcpy(m_audioFrame->data[0], block,
                        static_cast<size_t>(frameSize) * 2 * sizeof(float));
        }
    } else {
        float* left = reinterpret_cast<float*>(m_audioFrame->data[0]);
        float* right = reinterpret_cast<float*>(m_audioFrame->data[1]);
        for (int i = 0; i < frameSize; ++i) {
            left[i] = block[i * 2] * gainF;
            right[i] = block[i * 2 + 1] * gainF;
        }
    }

    m_audioFrame->pts = pts;
    int ret = m_ff.avcodec_send_frame(m_audioCtx, m_audioFrame);
    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        skkbot2::log::error("[RENDER] audio send_frame: {}",
                            ffErrString(&m_ff, ret));
        return;
    }
    while (true) {
        ret = m_ff.avcodec_receive_packet(m_audioCtx, m_audioPkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            break;
        }
        m_ff.av_packet_rescale_ts(m_audioPkt, m_audioCtx->time_base,
                                  m_audioStream->time_base);
        m_audioPkt->stream_index = m_audioStream->index;
        enqueueMuxPacket(m_audioPkt);
        if (!m_audioPkt) break;
        m_audioPackets++;
    }
}

void Renderer::flushAudio() {
    if (!m_audioCtx || !m_audioPkt || !m_audioStream) {
        return;
    }
    m_ff.avcodec_send_frame(m_audioCtx, nullptr);
    while (true) {
        int ret = m_ff.avcodec_receive_packet(m_audioCtx, m_audioPkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            break;
        }
        m_ff.av_packet_rescale_ts(m_audioPkt, m_audioCtx->time_base,
                                  m_audioStream->time_base);
        m_audioPkt->stream_index = m_audioStream->index;
        enqueueMuxPacket(m_audioPkt);
        if (!m_audioPkt) break;
        m_audioPackets++;
    }
}

void Renderer::freeAudio() {
    if (m_audioPkt) {
        m_ff.av_packet_free(&m_audioPkt);
        m_audioPkt = nullptr;
    }
    if (m_audioFrame) {
        m_ff.av_frame_free(&m_audioFrame);
        m_audioFrame = nullptr;
    }
    if (m_audioCtx) {
        m_ff.avcodec_free_context(&m_audioCtx);
        m_audioCtx = nullptr;
    }
    m_audioCodec = nullptr;
    m_audioStream = nullptr;
    m_audioAccum.clear();
    m_lastAudioBlockPts = -1;
    m_lastAudioBlockHash = 0;
    m_lastAudioBlockHashValid = false;
    m_audioBlockAnomalyCount = 0;
    m_audioBlockDiagCount = 0;
}

bool Renderer::begin(PlayLayer* layer) {
    if (mRecording.load()) {
        return true;
    }
    m_viewResized = false;
    m_windowW = 0.0f;
    m_windowH = 0.0f;
    m_windowFbW = 0.0f;
    m_windowFbH = 0.0f;
    if (m_encRunning.load()) {
        m_error = "previous render's encoder thread is still finishing (it "
                  "was too slow) - wait a moment and try again";
        skkbot2::log::error("[RENDER] {}", m_error);
        return false;
    }
    if (m_usingD3D11ZeroCopy) {
        D3D11Interop::get().destroy();
        m_usingD3D11ZeroCopy = false;
        skkbot2::log::info("[RENDER] Deferred D3D11 Zero-Copy cleanup completed");
    }
    if (m_usingCudaZeroCopy) {
        CudaInterop::get().destroy();
        mCapture.setCudaMode(false);
        mCapture.setCudaTextureDirect(false);
        m_usingCudaZeroCopy = false;
        m_usingCudaTextureDirect = false;
        skkbot2::log::info("[RENDER] Deferred CUDA Zero-Copy cleanup completed");
    }
#ifdef GEODE_IS_WINDOWS
    if (m_hwFramesCtx) {
        s_ffHw.buffer_unref(&m_hwFramesCtx);
        m_hwFramesCtx = nullptr;
    }
    if (m_hwDeviceCtx) {
        s_ffHw.buffer_unref(&m_hwDeviceCtx);
        m_hwDeviceCtx = nullptr;
    }
#endif
    m_muxFatalError.store(false, std::memory_order_release);
    if (!layer || !loadFFmpeg()) {
        return false;
    }


    if (mWidth < 64 || mHeight < 64 || (mWidth % 2) != 0 || (mHeight % 2) != 0) {
        m_error = "invalid resolution " + std::to_string(mWidth) + "x" + std::to_string(mHeight);
        skkbot2::log::error("[RENDER] {}", m_error);
        return false;
    }
    if (mFps < 1 || mFps > 240) {
        m_error = "invalid fps " + std::to_string(mFps);
        skkbot2::log::error("[RENDER] {}", m_error);
        return false;
    }

    namespace fs = std::filesystem;
    auto vidDir = skkbot2::paths::videos();
    std::error_code ec;
    fs::create_directories(vidDir, ec);

    {
        std::error_code sec;
        const auto sp = fs::space(vidDir, sec);
        constexpr std::uintmax_t kMinFreeBytes = 256ull * 1024ull * 1024ull;
        if (!sec && sp.available < kMinFreeBytes) {
            m_error = "not enough disk space in " + skk::pathToUtf8(vidDir) +
                      " (need at least 256 MB, free " +
                      std::to_string(static_cast<unsigned long long>(sp.available / (1024ull * 1024ull))) + " MB)";
            skkbot2::log::error("[RENDER] {}", m_error);
            return false;
        } else if (sec) {
            skkbot2::log::warn("[RENDER] could not query free disk space for '{}': {}", skk::pathToUtf8(vidDir), sec.message());
        }
    }

    auto now = std::chrono::system_clock::now();
    auto nowTT = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &nowTT);
    char tbuf[32];
    std::strftime(tbuf, sizeof(tbuf), "%Y%m%d_%H%M%S", &tm);
    std::string levelName = layer->m_level ? layer->m_level->m_levelName
                                           : std::string("level");
    for (auto& ch : levelName) {
        if (static_cast<unsigned char>(ch) < 32 ||
            ch == ' ' || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            ch = '_';
        }
    }
    while (!levelName.empty() && (levelName.back() == ' ' || levelName.back() == '.')) {
        levelName.pop_back();
    }
    if (levelName.empty()) {
        levelName = "level";
    }
    if (levelName.size() > 64) {
        levelName.resize(64);
    }
    std::string filename = levelName + "_" + tbuf + ".mp4";
    fs::path fullOutPath = vidDir / skk::stringToPath(filename);
    fs::create_directories(fullOutPath.parent_path(), ec);

    std::string outPath = skk::pathToUtf8(fullOutPath);
    m_lastOutputPath = outPath;

    m_audioEnabled = m_audioWanted;

    if (m_audioEnabled) {
        if (AudioCapture::get().attach(m_musicVolume, m_sfxVolume)) {
            skkbot2::log::info("[RENDER] audio capture ready");
            skkbot2::log::info("[RENDER] render volume: music={:.2f} sfx={:.2f} "
                               "(restored to the game's own on stop)",
                               m_musicVolume, m_sfxVolume);
        } else {
            skkbot2::log::warn("[RENDER] audio capture unavailable вЂ” render "
                               "will be video-only");
            m_audioEnabled = false;
        }
    }

    m_audioKickUnknown = false;
    m_audioKickResolved = false;
    m_shakeDiagCount = 0;
    m_shakeActiveFrames = 0;
    m_avSyncHasPrev = false;
    m_avSyncPrevPts = -1;
    m_avSyncPrevSim = 0.0;
    if (auto* director = cocos2d::CCDirector::sharedDirector()) {
        director->setNextDeltaTimeZero(true);
    }
    if (auto* pl = PlayLayer::get()) {
if (pl->m_musicPrepared) {
        pl->startMusic();
        if (auto* engine = FMODAudioEngine::get()) {
            const int musicId = getLastMusicId();
            if (musicId < 0) {
                armMusicRestart();
                m_audioKickUnknown = true;
                m_audioKickResolved = false;
                skkbot2::log::warn(
                    "[RENDER] audio kick: musicID unknown - startMusic skipped, "
                    "deferred restart armed");
            } else if (pl->m_gameState.m_levelTime > 0.05) {
                skkbot2::log::info(
                    "[RENDER] audio kick: StartPos prepared (musicID={}, levelTime={:.3f}) "
                    "- preserving GD 2.2 audio state",
                    musicId, pl->m_gameState.m_levelTime);
            } else {
                engine->startMusic(0, 0, 0, 0, false, musicId, false, false);
                engine->pauseAllAudio();
                engine->resumeAllAudio();
                engine->m_allAudioPaused = false;
                skkbot2::log::info("[RENDER] audio kick: start+pause/resume "
                                   "from 0 (musicID={})",
                                   musicId);
            }
        }
    } else {
            const int musicId = getLastMusicId();
            bool haveChannel = false;
            bool wasPaused0 = false;
            if (auto* engine0 = FMODAudioEngine::get()) {
                FMOD::Channel* chan0 = nullptr;
                if (musicId >= 0) {
                    const int cid = engine0->getMusicChannelID(musicId);
                    if (cid >= 0) chan0 = engine0->channelForChannelID(cid);
                }
                if (!chan0) chan0 = engine0->getActiveMusicChannel(0);
                if (chan0) {
                    bool playing0 = false;
                    haveChannel = chan0->isPlaying(&playing0) == FMOD_OK &&
                                  playing0;
                    if (haveChannel) {
                        (void)chan0->getPaused(&wasPaused0);
                    }
                }
            }
            if (!haveChannel) {
                armMusicRestart();
                m_audioKickUnknown = true;
                m_audioKickResolved = false;
                skkbot2::log::info("[RENDER] audio kick: song not prepared and "
                                   "no live music channel - deferred restart "
                                   "armed");
            } else if (pl->m_gameState.m_levelTime > 0.05) {
                skkbot2::log::info(
                    "[RENDER] audio kick: StartPos live channel id={} paused={} "
                    "(levelTime={:.3f}) - preserving GD 2.2 audio state",
                    musicId >= 0 ? musicId : 0, wasPaused0 ? 1 : 0,
                    pl->m_gameState.m_levelTime);
            } else {
                auto* engine = FMODAudioEngine::get();
                const int useMusicId = musicId >= 0 ? musicId : 0;
                const double songOffset = pl->m_levelSettings
                    ? pl->m_levelSettings->m_songOffset : 0.0;
                const unsigned int target = static_cast<unsigned int>(
                    std::max(0.0,
                             (songOffset + pl->m_gameState.m_levelTime) * 1000.0));
                skkbot2::log::info(
                    "[RENDER] audio kick: song not prepared, live music "
                    "channel id={} paused={} - seeking to {}ms (songOffset "
                    "{:.1f} + levelTime {:.3f})",
                    useMusicId, wasPaused0 ? 1 : 0,
                    target, songOffset, pl->m_gameState.m_levelTime);
                m_internalMusicSeek = true;
                engine->setMusicTimeMS(target, false, useMusicId);
                m_internalMusicSeek = false;
            }
        }
    } else {
        skkbot2::log::info("[RENDER] audio kick: no PlayLayer");
    }

    if (!mCapture.init(mWidth, mHeight, true)) {
        m_error = "capture FBO/shaders initialization failed";
        skkbot2::log::error("[RENDER] start failed: {}", m_error);
        if (m_audioEnabled) {
            AudioCapture::get().detach();
            m_audioEnabled = false;
        }
        mCapture.destroy();
        disarmMusicRestart();
        return false;
    }

    if (!startEncoder(outPath)) {
        skkbot2::log::error("[RENDER] start failed: {}", m_error);
        if (m_audioEnabled) {
            AudioCapture::get().detach();
            m_audioEnabled = false;
        }
        mCapture.destroy();
        disarmMusicRestart();
        return false;
    }


    {
        skkbot2::log::info("[RENDER] capture targets {}x{} (view armed "
                           "silicate-style on next render frame)", mWidth, mHeight);
    }

    auto* nEngine = ReplayEngine::get();
    mTps = std::max(1.0, nEngine->runtimeTickRate());
    mSpeed = nEngine ? std::max(0.0, nEngine->gameSpeed) : 1.0;
    if (mSpeed <= 0.0) {
        mSpeed = 1.0;
    }
    skkbot2::log::info("[RENDER] speed captured: {:.3f}x (clock = tps x speed, "
                       "independent of Lock Delta / Real Time)", mSpeed);

    m_ring.assign(RING_SIZE, RingEntry{});
    m_ringPts.assign(RING_SIZE, -1);
    m_rd = 0;
    m_wr = 0;
    m_qClosed = false;

    mLastPts = -1;
    m_audioAnchor = 0.0;
    m_avSyncLogPts = -1;
    m_videoPts = 0;
    mLastFramed = 0;
    mGrabFailStreak = 0;
    mRingFullFrames = 0;
    mRingFullSinceS = 0.0;
    mTrailerRemain = std::max(kTrailerHold, m_fadeOutSeconds);
    m_audioFadeOutRemain.store(std::max(kTrailerHold, m_audioFadeOutSec),
                               std::memory_order_relaxed);
    m_pendingFrame = false;
    m_pendingPts = -1;
    m_pendingFadeOut = 1.0f;
    m_renderStartWall = nowS();
    mPausedWallSecs = 0.0;
    mPauseStartWall = 0.0;
    mLevelPaused = (!layer || layer->m_isPaused);
    m_pauseLogged = false;
    m_driveCalls = 0;
    m_stepCount = 0;
    m_grabFailTotal = 0;
    m_pendingDrops = 0;
    mClockTick = 0;
    mFrameTicksMin = 0;
    mFrameTicksMax = 0;
    mClockAskedSum = 0;
    mClockDoneSum = 0;
    mClockMismatch = 0;
    mClockZeroFrames = 0;
    mClockCapHits = 0;
    mClockStallFrames = 0;
    mClockLogs = 0;
    mPboGateFrames = 0;
    mBatchCalls = 0;
    mBatchProduced = 0;
    mBatchDeliveredFull = 0;
    mBatchStopDrive = 0;
    mBatchStopDraw = 0;
    mBatchStopRingFull = 0;
    mBatchStopPaused = 0;
    mBatchStopPending = 0;
    mBatchStopWarmup = 0;
    mBatchStopRewind = 0;
    mBatchStopLevelDone = 0;
    mBatchStopStall = 0;
    mBatchStopOther = 0;
    m_grabMs = 0.0;
    m_grabN = 0;
    m_grabMaxMs = 0.0;
    m_grabMaxPts = 0;
    for (double& v : m_stageMs) {
        v = 0.0;
    }
    m_perfLastLogS = 0.0;
    m_perfLastCaptured = 0;
    m_perfLastEncoded = 0;
    m_perfLastDriveCalls = 0;
    m_perfLastStepCount = 0;
    for (double& v : m_perfLastStageMs) {
        v = 0.0;
    }
    for (size_t i = 0; i < static_cast<size_t>(SimStage::Count); ++i) {
        m_simStageSec[i] = 0.0;
        m_simStageCalls[i] = 0;
        m_perfLastSimSec[i] = 0.0;
        m_perfLastSimCalls[i] = 0;
    }
    m_perfLastGrabMs = 0.0;
    m_perfLastGrabN = 0;
    m_lastStatsWall = 0.0;
    m_lastStatsCaptured = 0;
    m_firstCaptureLogged = false;
    m_encCopyMs = 0.0;
    m_encSwsMs = 0.0;
    m_encSendMs = 0.0;
    m_encDrainMs = 0.0;
    m_encAudioMs = 0.0;
    m_encWaitMs = 0.0;
    m_encCudaCopyMs = 0.0;
    m_encCudaFrames = 0;
    m_encEagain = 0;
    {
        const uint64_t pixels = static_cast<uint64_t>(mWidth) *
                                static_cast<uint64_t>(mHeight);
        if (pixels <= 1920ull * 1080ull) m_batchMaxEffective = kBatchMax;
        else if (pixels <= 2560ull * 1440ull) m_batchMaxEffective = m_usingD3D11ZeroCopy ? 8 : 4;
        else m_batchMaxEffective = m_usingD3D11ZeroCopy ? 8 : 2;
    }
    m_batchLimit = std::min(m_batchMaxEffective, m_fastRender ? kBatchMax : 3);
    m_batchFullStreak = 0;
    m_batchShortStreak = 0;
    m_pauseLogged = false;
    mRecording.store(true);
    mCapturedFrames.store(0);
    mEncodedFrames.store(0);
    disableVsyncForRender();
    if (auto* director = cocos2d::CCDirector::sharedDirector()) {
        m_savedAnimInterval = director->getAnimationInterval();
        m_animIntervalSaved = true;
        m_animIntervalPaused = false;
        director->setAnimationInterval(1.0 / 10000.0);
        skkbot2::log::info("[RENDER] animationInterval uncapped -> 1/10000 (prior {:.6f}s)",
                           m_savedAnimInterval);
    }
#ifdef GEODE_IS_WINDOWS
    m_timerPeriodActive = (timeBeginPeriod(1) == TIMERR_NOERROR);
    {
        HANDLE proc = GetCurrentProcess();
        m_savedPriorityClass = GetPriorityClass(proc);
        if (m_savedPriorityClass != 0 &&
            m_savedPriorityClass != ABOVE_NORMAL_PRIORITY_CLASS &&
            m_savedPriorityClass != HIGH_PRIORITY_CLASS &&
            m_savedPriorityClass != REALTIME_PRIORITY_CLASS) {
            m_priorityBoosted = (SetPriorityClass(proc, ABOVE_NORMAL_PRIORITY_CLASS) != 0);
        }
        PROCESS_POWER_THROTTLING_STATE pts{};
        pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        pts.StateMask = 0;
        m_powerThrottleDisabled = (SetProcessInformation(proc, ProcessPowerThrottling, &pts, sizeof(pts)) != 0);
    }
#endif

    m_encHeartbeatMs.store(static_cast<uint64_t>(nowS() * 1000.0), std::memory_order_release);
    {
        std::lock_guard lk(m_muxMu);
        m_muxClosed = false;
        m_muxQueue.clear();
    }
    m_muxThread = std::thread(&Renderer::muxThreadMain, this);
    {
        std::lock_guard lk(m_audioQMu);
        m_audioQClosed = false;
        m_audioWorkPending = false;
    }
    if (m_audioEnabled && m_audioCtx) {
        m_audioThreadRunning.store(true, std::memory_order_release);
        m_audioThread = std::thread(&Renderer::audioThreadMain, this);
    } else {
        m_audioThreadRunning.store(false, std::memory_order_release);
    }
    m_encThread = std::thread(&Renderer::encodeThreadMain, this);

    skkbot2::log::info("[RENDER] Started -> {} ({}x{}@{}fps, {} Mbps, {}{}{})",
                       outPath, mWidth, mHeight, mFps, mBitrateMbps,
                       m_encoderUsed.empty() ? "auto" : m_encoderUsed,
                       m_fastRender ? ", fastRender" : "",
                       m_audioEnabled
                           ? (std::string(", audio ") + m_audioCodecUsed +
                              " " + std::to_string(m_audioBitrate) + " kbps")
                           : "");
    return true;
}

bool Renderer::tryAcquireSlot() {
    std::lock_guard lk(m_qMu);
    if (m_qClosed || (m_wr + 1) % RING_SIZE == m_rd) {
        return false;
    }
    return true;
}

bool Renderer::ringFull() {
    std::lock_guard lk(m_qMu);
    return (m_wr + 1) % RING_SIZE == m_rd;
}

bool Renderer::waitForRingSpace(int timeoutMs) {
    if (!mRecording.load()) return false;
    std::unique_lock lk(m_qMu);
    if ((m_wr + 1) % RING_SIZE != m_rd || m_qClosed) {
        return !m_qClosed && mRecording.load();
    }
    return m_qCv.wait_for(lk, std::chrono::milliseconds(std::max(1, timeoutMs)), [this] {
        return m_qClosed || !mRecording.load() || (m_wr + 1) % RING_SIZE != m_rd;
    });
}

void Renderer::setPausedAnimInterval(bool paused) {
    if (!m_animIntervalSaved || m_animIntervalPaused == paused) {
        return;
    }
    m_animIntervalPaused = paused;
    if (auto* director = cocos2d::CCDirector::sharedDirector()) {
        if (paused) {
            director->setAnimationInterval(m_savedAnimInterval > 0.0 ? m_savedAnimInterval : (1.0 / 60.0));
        } else {
            director->setAnimationInterval(1.0 / 10000.0);
        }
    }
}

void Renderer::commitD3D11Slot(int slot, int64_t pts, bool flipY) {
#ifdef GEODE_IS_WINDOWS
    if (!m_usingD3D11ZeroCopy) return;
    AVFrame* hwFrame = nullptr;
    {
        std::lock_guard lk(m_qMu);
        if (!m_cudaFramePool.empty()) {
            hwFrame = m_cudaFramePool.back();
            m_cudaFramePool.pop_back();
        }
    }
    if (!hwFrame) {
        hwFrame = m_ff.av_frame_alloc();
    }
    if (!hwFrame) return;
    const int r = s_ffHw.hwframe_get_buffer(m_hwFramesCtx, hwFrame, 0);
    if (r >= 0) {
        const double copyT0 = nowS();
        auto* tex = reinterpret_cast<ID3D11Texture2D*>(hwFrame->data[0]);
        const unsigned int slice = static_cast<unsigned int>(reinterpret_cast<uintptr_t>(hwFrame->data[1]));
        const bool ok = D3D11Interop::get().convertToNv12(tex, slice, flipY, slot);
        m_encCudaCopyMs += (nowS() - copyT0) * 1e3;
        ++m_encCudaFrames;
        if (ok) {
            {
                std::unique_lock lk(m_qMu);
                m_qCv.wait(lk, [this]() {
                    return m_qClosed || (m_wr + 1) % RING_SIZE != m_rd;
                });
                if (!m_qClosed) {
                    m_ring[m_wr] = RingEntry{nullptr, -1, false, hwFrame};
                    m_ringPts[m_wr] = pts;
                    m_wr = (m_wr + 1) % RING_SIZE;
                } else {
                    m_ff.av_frame_unref(hwFrame);
                    m_cudaFramePool.push_back(hwFrame);
                    return;
                }
            }
            m_qCv.notify_one();
            mCapturedFrames.fetch_add(1, std::memory_order_release);
            if ((mCapturedFrames.load() % 120) == 0) {
                skkbot2::log::info("[RENDER] progress: captured={} encoded={} pts={}",
                                   mCapturedFrames.load(), mEncodedFrames.load(), pts);
            }
            return;
        }
        skkbot2::log::error("[RENDER] D3D11 HLSL NV12 convert failed");
        m_ff.av_frame_unref(hwFrame);
    } else {
        static int s_d3dGetBufFailLog = 0;
        if (s_d3dGetBufFailLog < 5) {
            ++s_d3dGetBufFailLog;
            skkbot2::log::warn("[RENDER] D3D11 hwframe_get_buffer failed: {}", r);
        }
    }
    {
        std::lock_guard lk(m_qMu);
        m_cudaFramePool.push_back(hwFrame);
    }
#else
    (void)slot; (void)pts; (void)flipY;
#endif
}

void Renderer::commitSlot(const render::GrabResult& frame, int64_t pts) {
#ifdef GEODE_IS_WINDOWS
    if (m_usingD3D11ZeroCopy) {
        commitD3D11Slot(0, pts, mCapture.d3d11DirectFlipY());
        return;
    }
    if (m_usingCudaZeroCopy) {
        const bool texDirect = m_usingCudaZeroCopy && m_usingCudaTextureDirect && frame.cudaTextureDirect;
        if (frame.slot >= 0) {
            AVFrame* hwFrame = nullptr;
            {
                std::lock_guard lk(m_qMu);
                if (!m_cudaFramePool.empty()) {
                    hwFrame = m_cudaFramePool.back();
                    m_cudaFramePool.pop_back();
                }
            }
            if (!hwFrame) {
                hwFrame = m_ff.av_frame_alloc();
            }
            if (hwFrame) {
                int r = s_ffHw.hwframe_get_buffer(m_hwFramesCtx, hwFrame, 0);
                if (r >= 0) {
                    bool ok = false;
                    const double cudaCopyT0 = nowS();
                    if (texDirect) {
                        ok = CudaInterop::get().copyGlTexturesToNv12(
                            frame.slot * 2, frame.slot * 2 + 1,
                            reinterpret_cast<CUdeviceptr>(hwFrame->data[0]),
                            hwFrame->linesize[0],
                            reinterpret_cast<CUdeviceptr>(hwFrame->data[1]),
                            hwFrame->linesize[1],
                            mWidth, mHeight);
                    } else {
                        ok = CudaInterop::get().copyGlBufferToNv12(
                            frame.slot,
                            reinterpret_cast<CUdeviceptr>(hwFrame->data[0]),
                            hwFrame->linesize[0],
                            reinterpret_cast<CUdeviceptr>(hwFrame->data[1]),
                            hwFrame->linesize[1],
                            mWidth, mHeight);
                    }
                    m_encCudaCopyMs += (nowS() - cudaCopyT0) * 1e3;
                    ++m_encCudaFrames;
                    if (ok) {
                        {
                            std::lock_guard lk(m_qMu);
                            m_ring[m_wr] = RingEntry{nullptr, frame.slot, false, hwFrame};
                            m_ringPts[m_wr] = pts;
                            m_wr = (m_wr + 1) % RING_SIZE;
                        }
                        m_qCv.notify_one();
                        return;
                    }
                    skkbot2::log::error("[RENDER] CUDA NV12 copy failed (texDirect={} slot={})",
                                        texDirect, frame.slot);
                    if (frame.slot >= 0) {
                        if (texDirect) {
                            mCapture.releaseTexSlot(frame.slot);
                        } else {
                            mCapture.releaseSlot(frame.slot);
                        }
                    }
                    m_ff.av_frame_unref(hwFrame);
                } else {
                    if (frame.slot >= 0) {
                        if (texDirect) {
                            mCapture.releaseTexSlot(frame.slot);
                        } else {
                            mCapture.releaseSlot(frame.slot);
                        }
                    }
                    skkbot2::log::warn("[RENDER] hwframe_get_buffer failed: {}", r);
                }
                {
                    std::lock_guard lk(m_qMu);
                    m_cudaFramePool.push_back(hwFrame);
                }
            }
        }
        if ((texDirect || frame.slot < 0) && !frame.data) {
            return;
        }
    }
#endif
    if (!frame.data) {
        if (frame.slot >= 0) mCapture.releaseSlot(frame.slot);
        return;
    }
    {
        std::lock_guard lk(m_qMu);
        m_ring[m_wr] = RingEntry{frame.data, frame.slot, frame.preCopied, nullptr};
        m_ringPts[m_wr] = pts;
        m_wr = (m_wr + 1) % RING_SIZE;
    }
    m_qCv.notify_one();
}

void Renderer::encodeThreadMain() {
#ifdef GEODE_IS_WINDOWS
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    m_encRunning.store(true);
    m_encHeartbeatMs.store(static_cast<uint64_t>(nowS() * 1000.0), std::memory_order_release);
    while (true) {
        RingEntry entry;
        int64_t pts = 0;
        {
            std::unique_lock lk(m_qMu);
            const double waitT0 = nowS();
            m_qCv.wait(lk, [this] {
                return m_qClosed && m_rd == m_wr || m_rd != m_wr;
            });
            m_encWaitMs += (nowS() - waitT0) * 1e3;
            if (m_qClosed && m_rd == m_wr) {
                break;
            }
            entry = m_ring[m_rd];
            pts = m_ringPts[m_rd];
            m_rd = (m_rd + 1) % RING_SIZE;
            m_qCv.notify_one();
        }
        if (entry.hwFrame != nullptr) {
            encodeCudaFrame(entry.hwFrame, pts, entry.slot);
            m_qCv.notify_one();
        } else {
            encodeOneFrame(entry.ptr, pts, entry.preCopied, entry.slot);
            m_qCv.notify_one();
        }
        m_encHeartbeatMs.store(static_cast<uint64_t>(nowS() * 1000.0), std::memory_order_release);
    }
    if (mFmt) {
        flush();
        skkbot2::log::info(
            "[RENDER] Done -> {} ({} frames, {}x{}, {} Mbps)",
            m_lastOutputPath, mEncodedFrames.load(), mWidth, mHeight,
            mBitrateMbps);
        if (m_audioKickUnknown) {
            skkbot2::log::warn(
                "[RENDER] done: audio kick was UNKNOWN at begin "
                "(musicID not available) and the deferred restart "
                "{} - expect the song to be {} in the first seconds of "
                "this file",
                m_audioKickResolved ? "fired a few frames in"
                                    : "NEVER fired",
                m_audioKickResolved ? "late by those frames"
                                    : "missing / silence");
        }
    }
    freeEncoder();
    m_encRunning.store(false);
    m_qCv.notify_all();
}

void Renderer::audioThreadMain() {
    while (true) {
        {
            std::unique_lock lk(m_audioQMu);
            m_audioQCv.wait(lk, [this] {
                return m_audioQClosed || m_audioWorkPending;
            });
            m_audioWorkPending = false;
            if (m_audioQClosed) {
                break;
            }
        }
        const double audioT0 = nowS();
        audioEncodePending();
        m_encAudioMs += (nowS() - audioT0) * 1e3;
    }
    const double audioT0 = nowS();
    audioEncodePending();
    m_encAudioMs += (nowS() - audioT0) * 1e3;
    flushAudio();
    m_audioThreadRunning.store(false, std::memory_order_release);
    m_audioQCv.notify_all();
}

void Renderer::enqueueMuxPacket(AVPacket*& pkt) {
    if (!pkt) return;
    AVPacket* next = nullptr;
    {
        std::unique_lock<std::mutex> lk(m_muxMu);
        if (!m_muxPool.empty()) {
            next = m_muxPool.back();
            m_muxPool.pop_back();
        }
        m_muxCv.wait(lk, [this] {
            return m_muxClosed || m_muxQueue.size() < kMaxMuxQueuePackets;
        });
        if (m_muxClosed) {
            m_ff.av_packet_unref(pkt);
            if (next) m_muxPool.push_back(next);
            return;
        }
        m_muxQueue.push_back(pkt);
    }
    m_muxCv.notify_one();
    pkt = next ? next : m_ff.av_packet_alloc();
}

void Renderer::muxThreadMain() {
    size_t readIdx = 0;
    std::vector<AVPacket*> batch;
    while (true) {
        batch.clear();
        {
            std::unique_lock<std::mutex> lk(m_muxMu);
            m_muxCv.wait(lk, [this] {
                return m_muxClosed || !m_muxQueue.empty();
            });
            if (m_muxQueue.empty() && m_muxClosed) {
                break;
            }
            batch.swap(m_muxQueue);
        }
        m_muxCv.notify_all();
        for (readIdx = 0; readIdx < batch.size(); ++readIdx) {
            AVPacket* pkt = batch[readIdx];
            if (!pkt) continue;
            if (mFmt) {
                const bool isAudioPkt = m_audioStream && pkt->stream_index == m_audioStream->index;
                const int64_t pktPts = pkt->pts;
                const int64_t pktDts = pkt->dts;
                const int64_t pktDur = pkt->duration;
                const int pktSize = pkt->size;
                int wret = m_ff.av_interleaved_write_frame(mFmt, pkt);
                if (wret < 0) {
                    if (isAudioPkt) ++m_muxAudioErrs;
                    m_muxFatalError.store(true, std::memory_order_release);
                    skkbot2::log::error("[RENDER] mux write_frame(stream={}): {}",
                                        pkt->stream_index, ffErrString(&m_ff, wret));
                } else if (isAudioPkt) {
                    ++m_muxAudioPkts;
                    if (m_muxAudioPkts <= 3) {
                        skkbot2::log::info(
                            "[RENDER] mux audio pkt #{}: idx={} pts={} dts={} dur={} size={}",
                            m_muxAudioPkts, m_audioStream->index, pktPts, pktDts, pktDur, pktSize);
                    }
                }
            }
            m_ff.av_packet_unref(pkt);
        }
        {
            std::lock_guard<std::mutex> lk(m_muxMu);
            for (AVPacket* pkt : batch) {
                if (pkt) m_muxPool.push_back(pkt);
            }
        }
    }
}

namespace {
struct StageTimer {
    double* acc;
    double t0;
    explicit StageTimer(double* a) : acc(a), t0(nowS()) {}
    ~StageTimer() { *acc += nowS() - t0; }
};
}

void Renderer::drive(GJBaseGameLayer* layer,
                     std::function<void(float)> stepOne) {
    if (!mRecording.load()) {
        return;
    }
    m_driveCalls++;

    int produced = 0;
#ifdef GEODE_IS_WINDOWS
    m_d3d11BatchActive = false;
    m_d3d11BatchSlot = 0;
    m_d3d11Pending.clear();
    if (m_usingD3D11ZeroCopy && D3D11Interop::get().poolSize() > 1) {
        if (D3D11Interop::get().lockGlBatch()) {
            m_d3d11BatchActive = true;
        }
    }
#endif
    for (int k = 0; k < m_batchLimit; ++k) {
#ifdef GEODE_IS_WINDOWS
        if (m_d3d11BatchActive && m_d3d11BatchSlot >= D3D11Interop::get().poolSize()) {
            break;
        }
#endif
        if (m_pendingFrame) {
            if (!onFrameDraw()) {
                ++mBatchStopDraw;
                break;
            }
            ++produced;
            continue;
        }
        if (!driveOneFrame(layer, stepOne)) {
            ++mBatchStopDrive;
            break;
        }
        if (!onFrameDraw()) {
            ++mBatchStopDraw;
            break;
        }
        ++produced;
    }
#ifdef GEODE_IS_WINDOWS
    if (m_d3d11BatchActive) {
        D3D11Interop::get().unlockGlBatch();
        m_d3d11BatchActive = false;
        for (const auto& e : m_d3d11Pending) {
            commitD3D11Slot(e.slot, e.pts, e.flipY);
        }
        m_d3d11Pending.clear();
    }
#endif

    if (produced > 0) {
        glFlush();
    }
    mBatchCalls++;
    mBatchProduced += produced;
    if (produced >= m_batchLimit && m_batchLimit > 0) {
        ++mBatchDeliveredFull;
    }

    const bool full = produced >= m_batchLimit && m_batchLimit > 0;
    if (full) {
        ++m_batchFullStreak;
        m_batchShortStreak = 0;
    } else if (m_batchLimit > 1) {
        ++m_batchShortStreak;
        m_batchFullStreak = 0;
    }
    if (m_batchShortStreak >= kShrinkStreak && m_batchLimit > 1) {
        m_batchLimit = std::max(1, produced > 0 ? produced : m_batchLimit - 1);
        m_batchShortStreak = 0;
        m_batchFullStreak = 0;
    } else if (full && m_batchFullStreak >= kGrowStreak &&
               m_batchLimit < m_batchMaxEffective) {
        ++m_batchLimit;
        m_batchShortStreak = 0;
        m_batchFullStreak = 0;
    }
}

bool Renderer::driveOneFrame(GJBaseGameLayer* layer,
                             std::function<void(float)> stepOne) {
    if (!mRecording.load()) {
        ++mBatchStopOther;
        return false;
    }
    if (m_muxFatalError.load(std::memory_order_acquire)) {
        m_error = "muxer write error (disk full or I/O error)";
        skkbot2::log::error("[RENDER] aborting render: {}", m_error);
        stop();
        return false;
    }
    StageTimer driveTimer(&m_stageMs[static_cast<int>(Stage::Drive)]);
    m_stageStallPending = false;
    auto* pl = static_cast<PlayLayer*>(layer);
    const float simDt = 1.0f / static_cast<float>(mFps);

    if (ringFull() || (!m_usingD3D11ZeroCopy && !mCapture.hasFreeSlot())) {
        if (ringFull()) {
            ++mBatchStopRingFull;
        } else {
            ++mPboGateFrames;
        }
        const uint64_t hb = m_encHeartbeatMs.load(std::memory_order_acquire);
        const uint64_t nowMs = static_cast<uint64_t>(nowS() * 1000.0);
        const bool hbStale = hb != 0 && nowMs > hb && (nowMs - hb) > 15000;
        ++mRingFullFrames;
        const double nowWall = nowS();
        if (mRingFullSinceS <= 0.0) mRingFullSinceS = nowWall;
        const double ringFullSecs = nowWall - mRingFullSinceS;
        if (hbStale || ringFullSecs > 30.0) {
            skkbot2::log::error(
                "[RENDER] encoder stalled: {} (ring full {:.1f}s, {} hits, heartbeat stale={}ms) - aborting render",
                hbStale ? "no encoder progress" : "capture ring full",
                ringFullSecs, mRingFullFrames, hb != 0 ? (nowMs - hb) : 0);
            stop();
            return false;
        }
        return false;
    }
    mRingFullFrames = 0;
    mRingFullSinceS = 0.0;

    const double nowW = nowS();
    if (nowW - m_lastStatsWall >= 5.0) {
        const double prevStatsWall = m_lastStatsWall;
        m_lastStatsWall = nowW;
        double wall = nowW - m_renderStartWall;
        double lvlT = pl->m_gameState.m_levelTime;
        double speed = wall > 0.0 ? lvlT / wall : 0.0;
        const uint64_t capNow = mCapturedFrames.load();
        const uint64_t hb = m_encHeartbeatMs.load(std::memory_order_acquire);
        const uint64_t nowMs = static_cast<uint64_t>(nowS() * 1000.0);
        const uint64_t hbAge = (hb != 0 && nowMs > hb) ? (nowMs - hb) : 0;
        skkbot2::log::info(
            "[RENDER] stats: wall={:.1f}s level={:.2f}s speed={:.2f}x "
            "ticks={} tickRate={:.0f}/s driveHz={:.0f} batch={} captured={} "
            "encoded={} grabFails={} drops={} started={} hbAge={}ms ringFull={}",
            wall, lvlT, speed, m_stepCount,
            wall > 0.0 ? m_stepCount / wall : 0.0,
            wall > 0.0 ? static_cast<double>(m_driveCalls) / wall : 0.0,
            m_batchLimit,
            capNow, mEncodedFrames.load(), m_grabFailTotal,
            m_pendingDrops, pl->m_started, hbAge, mRingFullFrames);
        if (capNow == m_lastStatsCaptured && mRecording.load() && !pl->m_isPaused) {
            skkbot2::log::warn(
                "[RENDER] capture stalled: no captured frames for ~{:.0f}s "
                "(captured={} encoded={} pending={} hbAge={}ms ringFull={} batchStopRingFull={} batchStopDrive={})",
                (prevStatsWall > 0.0 ? (nowW - prevStatsWall) : 5.0), capNow, mEncodedFrames.load(),
                m_pendingFrame ? 1 : 0, hbAge, mRingFullFrames,
                mBatchStopRingFull, mBatchStopDrive);
        }
        m_lastStatsCaptured = capNow;
        skkbot2::log::info(
            "[RENDER] clock: ticks/frame {}..{} (ideal {:.2f}) asked={} "
            "done={} mismatch={} zero={} capHits={} drops={}",
            mFrameTicksMin, mFrameTicksMax,
            static_cast<double>(mTps) / static_cast<double>(mFps),
            mClockAskedSum, mClockDoneSum, mClockMismatch,
            mClockZeroFrames, mClockCapHits, m_pendingDrops);
        mFrameTicksMin = 0;
        mFrameTicksMax = 0;
        mClockAskedSum = 0;
        mClockDoneSum = 0;
        if (speed < 0.85) {
            skkbot2::log::warn(
                "[RENDER] render slower than real-time ({:.2f}x) вЂ” the "
                "encoder or vsync is bottlenecking; video is still correct",
                speed);
        }
    }

    bool levelDone = pl->m_hasCompletedLevel;
    if (levelDone) {
        if (mTrailerRemain <= 0.0) {
            ++mBatchStopLevelDone;
            stop();
            return false;
        }
        if (m_pendingFrame) {
            ++mBatchStopPending;
            return false;
        }
        mLastPts++;
        m_pendingPts = mLastPts;
        m_pendingFadeOut =
            m_fadeOutSeconds > 0.0 && mTrailerRemain <= m_fadeOutSeconds
                ? static_cast<float>(mTrailerRemain / m_fadeOutSeconds)
                : 1.0f;
        m_pendingFrame = true;
        mTrailerRemain -= 1.0 / mFps;
        m_audioFadeOutRemain.store(
            m_audioFadeOutRemain.load(std::memory_order_relaxed) - 1.0 / mFps,
            std::memory_order_relaxed);
        audioPump(m_audioAnchor + static_cast<double>(mLastPts) / mFps);
        logAvSync(pl);
        logPerfSnapshot(pl);
        return true;
    }

    const uint64_t f = computeRenderFrame(pl, mTps);
    if (pl->m_isPaused) {
        if (m_pendingFrame) {
            ++m_pendingDrops;
        }
        m_pendingFrame = false;
        m_pendingFadeOut = 1.0f;
        ++mBatchStopPaused;
        return false;
    }
    if (mLastPts < 0 && pl->m_gameState.m_levelTime <= 0.0) {
        if (m_stepCount == 0) {
            skkbot2::log::info(
                "[RENDER] warmup: started={} paused={} levelTime={:.6f} "
                "hasCompleted={} simDt={:.6f}",
                pl->m_started, pl->m_isPaused,
                pl->m_gameState.m_levelTime,
                pl->m_hasCompletedLevel, simDt);
        }
        mLastFramed = 0;
        stepOne(simDt);
        m_stepCount++;
        ++mBatchStopWarmup;
        return false;
    }
    if (m_pendingFrame) {
        ++mBatchStopPending;
        return false;
    }
    {
        bool macroConsumed = false;
        if (auto* eng = ReplayEngine::get()) {
            macroConsumed = eng->playbackExhaustionNotified ||
                            (eng->activeSk && eng->executeIndex >= eng->activeSk->inputs.size());
        }
        if (macroConsumed && ++mPostMacroTicks > 240 * 15) {
            skkbot2::log::error(
                "[RENDER] player never reached the end after the macro "
                "finished (died before the finish line?) вЂ” stopping");
            ++mBatchStopLevelDone;
            stop();
            return false;
        }
    }
    if (f < mLastFramed) {
        const bool isRestart = f <= 1;
        if (isRestart) {
            skkbot2::log::error(
                "[RENDER] the level was RESTARTED mid-render (frame {} -> {}). "
                "The captured frames describe a run that no longer exists, so "
                "this render ends here rather than rewinding the timeline and "
                "sitting in a pause forever. Start a new render after the "
                "restart.",
                mLastFramed, f);
            ++mBatchStopRewind;
            stop();
            return false;
        }
        skkbot2::log::info("[RENDER] level time rewound f={}->{} "
                           "(respawn) вЂ” sim clock re-anchored, video timeline "
                           "continues",
                           mLastFramed, f);
        mLastFramed = f;
        ++mBatchStopRewind;
        return false;
    }
    mLastFramed = f;

    const int64_t frameIndex = mLastPts < 0 ? 0 : mLastPts + 1;
    if (frameIndex == 0) {
        AudioCapture::get().discardPending();
        m_audioAnchor = pl->m_gameState.m_levelTime;
        const bool pendingRestart = musicRestartPending();
        const bool isStartPos = m_audioAnchor > 0.05;
        double trackPos = pendingRestart ? 0.0 : musicPositionSeconds();
        const double songOffset = pl->m_levelSettings ? pl->m_levelSettings->m_songOffset : 0.0;
        const double expectedTrack = std::max(0.0, m_audioAnchor + songOffset);
        const bool allowSeek = !isStartPos || m_audioKickResolved || trackPos < 0.0;
        if (allowSeek &&
            ((m_audioKickResolved && !pendingRestart) ||
             (trackPos >= 0.0 && !pendingRestart && std::abs(trackPos - expectedTrack) > 0.02))) {
            if (auto* engine = FMODAudioEngine::get()) {
                const int musicId = getLastMusicId();
                if (musicId >= 0) {
                    const unsigned int targetMs = static_cast<unsigned int>(expectedTrack * 1000.0);
                    m_internalMusicSeek = true;
                    engine->setMusicTimeMS(targetMs, false, musicId);
                    m_internalMusicSeek = false;
                }
            }
            trackPos = expectedTrack;
        }
        if (m_audioEnabled && !pendingRestart) {
            unpauseRenderAudio("frame0", true);
            if (auto* engine = FMODAudioEngine::get()) {
                const int musicId = getLastMusicId();
                FMOD::Channel* chan = nullptr;
                if (musicId >= 0) {
                    const int cid = engine->getMusicChannelID(musicId);
                    if (cid >= 0) chan = engine->channelForChannelID(cid);
                }
                if (!chan) chan = engine->getActiveMusicChannel(0);
                bool playing = false;
                if (!(chan && chan->isPlaying(&playing) == FMOD_OK && playing) && musicId >= 0) {
                    const unsigned int targetMs = static_cast<unsigned int>(expectedTrack * 1000.0);
                    m_internalMusicSeek = true;
                    engine->startMusic(0, 0, 0, 0, false, musicId, false, false);
                    engine->setMusicTimeMS(targetMs, false, musicId);
                    m_internalMusicSeek = false;
                    unpauseRenderAudio("frame0-restart", true);
                    trackPos = expectedTrack;
                    skkbot2::log::info(
                        "[RENDER] audio channel restarted at frameIndex=0 (musicID={}, target={}ms)",
                        musicId, targetMs);
                }
            }
        }
        const bool allowPreroll = !isStartPos || pendingRestart || m_audioKickResolved;
        AudioCapture::get().anchorAt(m_audioAnchor,
                                     trackPos < 0.0 ? 0.0 : trackPos,
                                     allowPreroll);
        AudioCapture::get().seedLastLevelTime(m_audioAnchor);
        if (m_audioEnabled && musicRestartPending()) {
            m_audioKickResolved = true;
            skkbot2::log::warn(
                "[RENDER] audio: the level song is not prepared at video pts 0 "
                "- the deferred start will begin the track at position 0 a few "
                "frames in, so the music will be late by that much (the video "
                "timeline itself is unaffected)");
        }
    }
    const int64_t targetTick = static_cast<int64_t>(std::llround(
        static_cast<double>(frameIndex) * mTps * mSpeed /
        static_cast<double>(mFps)));
    const int64_t kClockTicksCap = std::max<int64_t>(
        16, static_cast<int64_t>(
                std::ceil(mTps * mSpeed / static_cast<double>(mFps))) + 8);
    int64_t ticksThisFrame = targetTick - static_cast<int64_t>(mClockTick);
    if (ticksThisFrame < 0) ticksThisFrame = 0;
    if (ticksThisFrame > kClockTicksCap) {
        ticksThisFrame = kClockTicksCap;
        ++mClockCapHits;
    }
    if (ticksThisFrame == 0) {
        ++mClockZeroFrames;
    }

    if (ticksThisFrame > 0) {
        StageTimer simTimer(&m_stageMs[static_cast<int>(Stage::Sim)]);
        stepOne(static_cast<float>(static_cast<double>(ticksThisFrame) / mTps));
        mClockTick += static_cast<uint64_t>(ticksThisFrame);
        m_stepCount += static_cast<uint64_t>(ticksThisFrame);
    }
    const uint64_t after = computeRenderFrame(pl, mTps);
    const int64_t actual = static_cast<int64_t>(after) - static_cast<int64_t>(f);
    mClockAskedSum += ticksThisFrame;
    mClockDoneSum += actual;
    if (actual < ticksThisFrame - 1 || actual > ticksThisFrame + 1) {
        ++mClockMismatch;
        if (mClockLogs < 10) {
            ++mClockLogs;
            skkbot2::log::warn(
                "[RENDER] clock: asked {} ticks, sim advanced {} "
                "(frame={} tick={}->{} levelTime={:.6f} tps={:.1f})",
                ticksThisFrame, actual, frameIndex, f, after,
                pl->m_gameState.m_levelTime, mTps);
        }
    }
    if (actual == 0 && ticksThisFrame > 0) {
        if (++mClockStallFrames > 240) {
            skkbot2::log::error(
                "[RENDER] drive stalled: levelTime not advancing for {} frames "
                "(f={} asked={} levelTime={:.6f}) вЂ” bailing out",
                mClockStallFrames, f, ticksThisFrame,
                pl->m_gameState.m_levelTime);
            ++mBatchStopStall;
            return false;
        }
        return false;
    } else {
        mClockStallFrames = 0;
    }
    if (mFrameTicksMin == 0 || ticksThisFrame < mFrameTicksMin) {
        mFrameTicksMin = ticksThisFrame;
    }
    if (ticksThisFrame > mFrameTicksMax) {
        mFrameTicksMax = ticksThisFrame;
    }
    mLastFramed = after;

    if (pl->m_gameState.m_cameraShakeEnabled || pl->m_gameState.m_cameraShakeDuration > 0.0f) {
        ++m_shakeActiveFrames;
        if (m_shakeDiagCount < 25) {
            ++m_shakeDiagCount;
            const auto objPos = pl->m_objectLayer ? pl->m_objectLayer->getPosition() : cocos2d::CCPointZero;
            skkbot2::log::info(
                "[RENDER] shake-diag #{}: pts={} lt={:.4f} enabled={} dur={:.4f} str={:.3f} iv={:.4f} off=({:.3f},{:.3f}) skip={} objPos=({:.2f},{:.2f})",
                m_shakeDiagCount, frameIndex, pl->m_gameState.m_levelTime,
                pl->m_gameState.m_cameraShakeEnabled ? 1 : 0,
                pl->m_gameState.m_cameraShakeDuration,
                pl->m_gameState.m_cameraShakeStrength,
                pl->m_gameState.m_cameraShakeInterval,
                pl->m_gameState.m_cameraShakeOffset.x,
                pl->m_gameState.m_cameraShakeOffset.y,
                pl->m_skipCameraShake ? 1 : 0,
                objPos.x, objPos.y);
        }
    }

    mLastPts = frameIndex;
    m_pendingPts = frameIndex;
    m_pendingFadeOut = 1.0f;
    m_pendingFrame = true;

    audioPump(m_audioAnchor + static_cast<double>(mLastPts) / mFps);
    logAvSync(pl);
    logPerfSnapshot(pl);
    return true;
}

double Renderer::renderElapsedSeconds() const {
    if (!mRecording.load()) {
        return 0.0;
    }
    double open = 0.0;
    if (mLevelPaused && mPauseStartWall > 0.0) {
        open = nowS() - mPauseStartWall;
    }
    const double wall = nowS() - m_renderStartWall;
    return std::max(0.0, wall - mPausedWallSecs - open);
}

double Renderer::videoSeconds() const {
    return mFps > 0 ? static_cast<double>(mCapturedFrames.load()) /
                          static_cast<double>(mFps)
                    : 0.0;
}

void Renderer::noteLevelPaused() {
    mLevelPauseLogged = true;
    mLevelPaused = true;
    mPauseStartWall = nowS();
}

void Renderer::noteLevelResumed() {
    mLevelPauseLogged = false;
    mLevelPaused = false;
    if (mPauseStartWall > 0.0) {
        mPausedWallSecs += nowS() - mPauseStartWall;
        mPauseStartWall = 0.0;
    }
}

bool Renderer::onFrameDraw() {
    if (!mRecording.load() || !m_pendingFrame) {
        return false;
    }

    if (!tryAcquireSlot()) {
        return false;
    }
    m_pendingFrame = false;

    acquireView();

    const double kFadeSeconds = m_fadeInSeconds;
    float fade = 1.0f;
    if (kFadeSeconds > 0.0) {
        const int fadeFrames = static_cast<int>(kFadeSeconds * mFps);
        fade = m_pendingPts >= fadeFrames
                   ? 1.0f
                   : (m_pendingPts <= 0
                          ? 0.0f
                          : static_cast<float>(m_pendingPts) /
                                static_cast<float>(fadeFrames));
    }
    fade = std::min(fade, m_pendingFadeOut);
    mCapture.setFade(fade);
    mCapture.setVideoTime(static_cast<double>(m_pendingPts) / static_cast<double>(mFps));

    render::GrabResult got;
    const double g0 = nowS();
#ifdef GEODE_IS_WINDOWS
    const int d3dSlot = m_d3d11BatchActive ? m_d3d11BatchSlot : 0;
    const bool grabbed = m_usingD3D11ZeroCopy
        ? mCapture.captureToSharedD3D11(D3D11Interop::get().sharedGlTex(d3dSlot), m_pendingPts, &got, d3dSlot)
        : mCapture.grab(m_pendingPts, &got);
#else
    const bool grabbed = mCapture.grab(m_pendingPts, &got);
#endif
    const int64_t gotPts = got.pts;

    if (!grabbed) {
        m_grabFailTotal++;
        if (++mGrabFailStreak <= 5 || (mGrabFailStreak % 30) == 0) {
            skkbot2::log::warn("[RENDER] grab failed (streak={} pts={} "
                               "captured={} encoded={})",
                               mGrabFailStreak, m_pendingPts,
                               mCapturedFrames.load(), mEncodedFrames.load());
        }
        if (mGrabFailStreak >= 30) {
            skkbot2::log::error(
                "[RENDER] capture pipeline produced no frames ({} "
                "consecutive grab failures) вЂ” aborting render",
                mGrabFailStreak);
            stop();
        }
        m_pendingFrame = true;
        return false;
    }
    const double grabDelta = (nowS() - g0) * 1e3;
    m_grabMs += grabDelta;
    m_grabN++;
    if (grabDelta > m_grabMaxMs) {
        m_grabMaxMs = grabDelta;
        m_grabMaxPts = m_pendingPts;
    }
    noteStage(grabDelta * 1e-3, Stage::Grab);
    mGrabFailStreak = 0;
    if (!m_firstCaptureLogged) {
        m_firstCaptureLogged = true;
        skkbot2::log::info(
            "[RENDER] first frame captured pts={} grabMs={:.1f} "
            "nv12Size={}",
            gotPts, m_grabMs / m_grabN, mCapture.m_nv12Size);
    }
#ifdef GEODE_IS_WINDOWS
    if (m_d3d11BatchActive) {
        m_d3d11Pending.push_back(PendingD3D11Frame{d3dSlot, gotPts, mCapture.d3d11DirectFlipY()});
        ++m_d3d11BatchSlot;
        return true;
    }
    if (m_usingD3D11ZeroCopy) {
        commitD3D11Slot(0, gotPts, mCapture.d3d11DirectFlipY());
        return true;
    }
#endif
    commitSlot(got, gotPts);
    mCapturedFrames.fetch_add(1, std::memory_order_release);
    if ((mCapturedFrames.load() % 120) == 0) {
        skkbot2::log::info("[RENDER] progress: captured={} encoded={} pts={}",
                           mCapturedFrames.load(), mEncodedFrames.load(),
                           gotPts);
    }
    return true;
}

double Renderer::nowWall() {
    return nowS();
}

void Renderer::noteStage(double seconds, Stage which) {
    m_stageMs[static_cast<int>(which)] += seconds;
    const double ms = seconds * 1e3;

    static constexpr double kStallMs = 200.0;

    const int idx = static_cast<int>(which);
    if (ms < kStallMs) return;
    if (which == Stage::Frame && m_fastRender && ms < 1000.0) return;
    m_stageStallPending = true;

    if (which == Stage::Frame) {
        skkbot2::log::warn(
            "[RENDER] STALL: the drawScene body took {:.0f} ms with no stage "
            "inside it slow. grab is timed in onFrameDraw, outside the body - "
            "compare grabMax in the summary: if it is nowhere near this number "
            "the stall was NOT the capture, and what is left is either GD's loop "
            "or the GPU draining our 4K passes. These timers cannot tell those "
            "two apart.",
            ms);
        return;
    }

    static const char* kNames[] = {"drive", "sim",   "grab",     "preview",
                                   "viewUi", "swap", "frame"};
    skkbot2::log::warn(
        "[RENDER] STALL: the '{}' stage took {:.0f} ms of a single wall frame "
        "(threshold {:.0f} ms). Main thread was blocked here.",
        kNames[idx], ms, kStallMs);
}

void Renderer::drawPreview() {
    StageTimer previewTimer(&m_stageMs[static_cast<int>(Stage::Preview)]);
    const float w = m_windowFbW > 0.0f ? m_windowFbW : m_windowW;
    const float h = m_windowFbH > 0.0f ? m_windowFbH : m_windowH;
    mCapture.displayPreview(w, h, m_fastRender);
}

void Renderer::restoreViewForPauseMenu() {
    if (!mRecording.load()) {
        return;
    }
    restoreView();
    if (!m_pauseLogged) {
        m_pauseLogged = true;
        skkbot2::log::info("[RENDER] view -> {}x{} (pause menu)", m_windowW,
                           m_windowH);
    }
}

void Renderer::stop() {
    if (!mRecording.load()) {
        return;
    }
#ifdef GEODE_IS_WINDOWS
    if (m_d3d11BatchActive) {
        D3D11Interop::get().unlockGlBatch();
        m_d3d11BatchActive = false;
        for (const auto& e : m_d3d11Pending) {
            commitD3D11Slot(e.slot, e.pts, e.flipY);
        }
        m_d3d11Pending.clear();
    }
#endif
    mRecording.store(false);
    disarmMusicRestart();


    {
        std::lock_guard lk(m_qMu);
        m_qClosed = true;
    }
    m_qCv.notify_all();
    {
        std::lock_guard lk(m_audioQMu);
        m_audioQClosed = true;
    }
    m_audioQCv.notify_all();
    bool encJoined = true;
    if (m_encThread.joinable()) {
        std::unique_lock lk(m_qMu);
        const bool done = m_qCv.wait_for(
            lk, std::chrono::seconds(kStopTailWaitSeconds),
            [this] { return !m_encRunning.load(); });
        encJoined = done;
        if (done) {
            m_encThread.join();
            skkbot2::log::info("[RENDER] encoder thread joined");
        } else {
            m_encThread.detach();
            {
                std::lock_guard mlk(m_muxMu);
                m_muxClosed = true;
            }
            m_muxCv.notify_all();
            skkbot2::log::warn(
                "[RENDER] encoder thread too slow to finish in {}s - detached; "
                "file keeps writing in the background, new renders are refused "
                "until it finishes",
                kStopTailWaitSeconds);
        }
    }

    if (encJoined) {
        if (m_usingD3D11ZeroCopy) {
            D3D11Interop::get().destroy();
            m_usingD3D11ZeroCopy = false;
            skkbot2::log::info("[RENDER] D3D11 Zero-Copy resources destroyed");
        }
        if (m_usingCudaZeroCopy) {
            CudaInterop::get().destroy();
            mCapture.setCudaMode(false);
            mCapture.setCudaTextureDirect(false);
            m_usingCudaZeroCopy = false;
            m_usingCudaTextureDirect = false;
            skkbot2::log::info("[RENDER] CUDA Zero-Copy resources destroyed");
        }
#ifdef GEODE_IS_WINDOWS
        if (m_hwFramesCtx) {
            s_ffHw.buffer_unref(&m_hwFramesCtx);
            m_hwFramesCtx = nullptr;
        }
        if (m_hwDeviceCtx) {
            s_ffHw.buffer_unref(&m_hwDeviceCtx);
            m_hwDeviceCtx = nullptr;
        }
#endif
    } else if (m_usingCudaZeroCopy) {
        skkbot2::log::warn(
            "[RENDER] deferring CUDA Zero-Copy & hwCtx destroy until detached encoder finishes");
    }

    double paused = mPausedWallSecs;
    if (mLevelPaused && mPauseStartWall > 0.0) {
        paused += nowS() - mPauseStartWall;
    }
    double wall = std::max(0.0, nowS() - m_renderStartWall - paused);
    double lvl = mLastPts > 0 ? static_cast<double>(mLastPts) / mFps : 0.0;
    skkbot2::log::info(
        "[RENDER] Summary: captured={} encoded={} wall={:.1f}s paused={:.1f}s "
        "level={:.2f}s speed={:.2f}x ticks={} driveHz={:.0f} batch={} fast={} "
        "grabAvg={:.1f}ms grabMax={:.1f}ms@pts={} grabFails={} drops={} "
        "pboGate={} batchAvg={:.2} batchFull={} stopDrive={} stopDraw={}{}",
        mCapturedFrames.load(), mEncodedFrames.load(), wall, paused, lvl,
        wall > 0.0 ? lvl / wall : 0.0, m_stepCount,
        wall > 0.0 ? static_cast<double>(m_driveCalls) / wall : 0.0,
        m_batchLimit,
        m_fastRender ? "on" : "off",
        m_grabN > 0 ? m_grabMs / m_grabN : 0.0, m_grabMaxMs, m_grabMaxPts,
        m_grabFailTotal,
        m_pendingDrops,
        mPboGateFrames,
        mBatchCalls ? static_cast<double>(mBatchProduced) /
                          static_cast<double>(mBatchCalls)
                    : 0.0,
        mBatchDeliveredFull,
        mBatchStopDrive,
        mBatchStopDraw,
        m_audioPackets > 0
            ? (std::string(" audio=") + std::to_string(m_audioPackets) +
               "pk (" + m_audioCodecUsed + ", mux=" + std::to_string(m_muxAudioPkts) +
               ", err=" + std::to_string(m_muxAudioErrs) +
               ", anom=" + std::to_string(m_audioBlockAnomalyCount) + ")")
            : std::string(" audio=off"));
    if (m_shakeActiveFrames > 0) {
        skkbot2::log::info("[RENDER] shake summary: activeFrames={}/{}",
                           m_shakeActiveFrames, mCapturedFrames.load());
    }
    skkbot2::log::info(
        "[RENDER] batch stops: drive={} ringFull={} pboGate={} paused={} "
        "pending={} warmup={} rewind={} levelDone={} stall={} other={} "
        "draw={}",
        mBatchStopDrive, mBatchStopRingFull, mPboGateFrames, mBatchStopPaused,
        mBatchStopPending, mBatchStopWarmup, mBatchStopRewind,
        mBatchStopLevelDone, mBatchStopStall, mBatchStopOther, mBatchStopDraw);
    const double frames =
        mCapturedFrames.load() > 0 ? static_cast<double>(mCapturedFrames.load()) : 1.0;
    const double frameMs = wall * 1e3 / frames;
    auto avg = [&](Stage s) { return m_stageMs[static_cast<int>(s)] * 1e3 / frames; };
    const double driveAvg = avg(Stage::Drive);
    const double simAvg = avg(Stage::Sim);
    const double grabAvgStage = avg(Stage::Grab);
    const double prevAvg = avg(Stage::Preview);
    const double viewUiAvg = avg(Stage::ViewUi);
    const double swapAvg = avg(Stage::Swap);
    const double hookAvg = avg(Stage::Frame);
    skkbot2::log::info(
        "[RENDER] stages: frame={:.2f}ms body={:.3f} drive={:.3f} sim={:.3f} "
        "grab={:.3f} preview={:.3f} viewUi={:.3f} swap={:.3f} "
        "outsideStages={:.3f} [raw ms: drive={:.1f} sim={:.1f} preview={:.1f} "
        "viewUi={:.1f} swap={:.1f} frames={:.0f}]",
        frameMs, hookAvg, driveAvg, simAvg, grabAvgStage, prevAvg, viewUiAvg,
        swapAvg,
        std::max(0.0, frameMs - hookAvg - grabAvgStage),
        m_stageMs[static_cast<int>(Stage::Drive)] * 1e3,
        m_stageMs[static_cast<int>(Stage::Sim)] * 1e3,
        m_stageMs[static_cast<int>(Stage::Preview)] * 1e3,
        m_stageMs[static_cast<int>(Stage::ViewUi)] * 1e3,
        m_stageMs[static_cast<int>(Stage::Swap)] * 1e3, frames);
    skkbot2::log::info(
        "[RENDER] simProf total ms/f: seedGroup={:.3f}({}) moveActions={:.3f}({}) "
        "updateVis={:.3f}({}) playUpdate={:.3f}({})",
        m_simStageSec[0] * 1e3 / frames, m_simStageCalls[0],
        m_simStageSec[1] * 1e3 / frames, m_simStageCalls[1],
        m_simStageSec[2] * 1e3 / frames, m_simStageCalls[2],
        m_simStageSec[3] * 1e3 / frames, m_simStageCalls[3]);

    skkbot2::log::info(
        "[RENDER] enc stages: per frame copy={:.3f}ms sws={:.3f}ms "
        "send={:.3f}ms drain={:.3f}ms audio={:.3f}ms wait={:.3f}ms "
        "cudaCopy={:.3f}ms eagain={} [totals ms: copy={:.1f} sws={:.1f} "
        "send={:.1f} drain={:.1f} audio={:.1f} wait={:.1f} cudaCopy={:.1f} "
        "frames={:.0f} cudaFrames={}]",
        frames > 0 ? m_encCopyMs / frames : 0.0,
        frames > 0 ? m_encSwsMs / frames : 0.0,
        frames > 0 ? m_encSendMs / frames : 0.0,
        frames > 0 ? m_encDrainMs / frames : 0.0,
        frames > 0 ? m_encAudioMs / frames : 0.0,
        frames > 0 ? m_encWaitMs / frames : 0.0,
        m_encCudaFrames > 0 ? m_encCudaCopyMs / m_encCudaFrames : 0.0,
        m_encEagain, m_encCopyMs, m_encSwsMs, m_encSendMs, m_encDrainMs,
        m_encAudioMs, m_encWaitMs, m_encCudaCopyMs, frames, m_encCudaFrames);
    skkbot2::log::info(
        "[RENDER] capture: visitMs={:.1f} visitAvg={:.3f}ms grabAvg={:.3f}ms "
        "grabMax={:.1f}ms@pts={} grabN={}",
        mCapture.visitMs(),
        frames > 0 ? mCapture.visitMs() / frames : 0.0,
        m_grabN > 0 ? m_grabMs / m_grabN : 0.0,
        m_grabMaxMs, m_grabMaxPts, m_grabN);

    const double visitAvg =
        mCapture.visitN() > 0 ? mCapture.visitMs() / mCapture.visitN() : 0.0;
    skkbot2::log::info(
        "[RENDER] scene visit (the only traversal; preview is a blit): "
        "{:.3}ms per call over {} calls "
"= {:.1f}ms of {:.2f}ms of grab = {:.0f}% of it, "
          "{:.1f}% of a {:.2f}ms frame",
          visitAvg, mCapture.visitN(), mCapture.visitMs(),
          m_grabN > 0 ? m_grabMs / m_grabN : 0.0,
          (m_grabMs > 0.0) ? 100.0 * mCapture.visitMs() / m_grabMs : 0.0,
          (frameMs > 0.0) ? 100.0 * visitAvg / frameMs : 0.0, frameMs);

    if (frames > 0) {
        const double secs = wall > 0.0 ? wall : 1.0;
        skkbot2::log::info(
            "[RENDER] hot path per wall second ({}s wall, {:.0f} sched calls/s):",
            std::to_string(secs).substr(0, 5), frames / secs);
        auto& hs = skkbot2::hot::stats();
        const double stepsPerFrame =
            hs.calls[static_cast<size_t>(skkbot2::hot::PhysStep)] / frames;
        const double schedPerFrame =
            hs.calls[static_cast<size_t>(skkbot2::hot::SchedUpdate)] / frames;
        skkbot2::log::info(
            "[RENDER]   ratio: {:.2f} physics steps and {:.2f} scheduler "
            "calls per captured frame ({:.2f} ms of level time per frame at "
            "{:.0f} tps)",
            stepsPerFrame, schedPerFrame,
            stepsPerFrame * 1000.0 / static_cast<double>(mTps), mTps);
        for (size_t i = 0; i < skkbot2::hot::N; i++) {
            if (hs.calls[i] == 0) continue;
            const double perSec = hs.calls[i] / secs;
            const double perFrame = hs.ms[i] / frames;
            const double perCall =
                hs.ms[i] / static_cast<double>(hs.calls[i]);
            std::string row = std::string("[RENDER]   ") + skkbot2::hot::name(
                                                         static_cast<skkbot2::hot::Slot>(i));
            row += " = " + std::to_string(hs.calls[i]) + " calls (" +
                   std::to_string(static_cast<long long>(perSec)) + "/s)";
            if (hs.ms[i] > 0.0) {
                row += ", " + std::to_string(perFrame) +
                       "ms per captured frame, " + std::to_string(perCall * 1e3) +
                       "us per call";
            }
            skkbot2::log::info("{}", row);
        }
    }


    if (m_audioEnabled) {
        AudioCapture::get().detach();
        m_audioEnabled = false;
    }

    restoreView();
    restoreVsyncAfterRender();
    if (auto* director = cocos2d::CCDirector::sharedDirector()) {
        if (m_animIntervalSaved) {
            director->setAnimationInterval(m_savedAnimInterval > 0.0 ? m_savedAnimInterval : (1.0 / 60.0));
            m_animIntervalSaved = false;
            m_animIntervalPaused = false;
        }
        director->setNextDeltaTimeZero(true);
    }
#ifdef GEODE_IS_WINDOWS
    if (m_powerThrottleDisabled) {
        PROCESS_POWER_THROTTLING_STATE pts{};
        pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        pts.ControlMask = 0;
        pts.StateMask = 0;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pts, sizeof(pts));
        m_powerThrottleDisabled = false;
    }
    if (m_priorityBoosted && m_savedPriorityClass != 0) {
        SetPriorityClass(GetCurrentProcess(), m_savedPriorityClass);
        m_priorityBoosted = false;
        m_savedPriorityClass = 0;
    }
    if (m_timerPeriodActive) {
        timeEndPeriod(1);
        m_timerPeriodActive = false;
    }
#endif
    skkbot2::log::info("[RENDER] view restored {}x{}", m_windowW, m_windowH);
}

}
}
