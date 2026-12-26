#include "capture.hpp"
#include "reshade.hpp"
#ifdef GEODE_IS_WINDOWS
#include "d3d11_interop.hpp"
#endif

#include <Geode/Geode.hpp>
#include <Geode/cocos/shaders/ccGLStateCache.h>

#include <algorithm>
#include <chrono>
#include <vector>

#include <map>
#include "../logger/logger.hpp"

using namespace geode::prelude;
using namespace cocos2d;


namespace skkbot2 {
namespace render {


static const char* kVertexShader = R"(#version 130
in vec2 a_position;
in vec2 a_texCoord;
out vec2 v_texCoord;
void main() {
    gl_Position = vec4(a_position.xy, 0.0, 1.0);
    v_texCoord = vec2(a_texCoord.x, 1.0 - a_texCoord.y);
}
)";

static const char* kFragY = R"(#version 130
precision highp float;
in vec2 v_texCoord;
out vec4 fragColor;
uniform sampler2D u_texture;
uniform float u_fade;
void main() {
    vec3 rgb = texture2D(u_texture, v_texCoord).rgb * u_fade;
    float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    y = y * 219.0 / 255.0 + 16.0 / 255.0;
    fragColor = vec4(y, 0.0, 0.0, 1.0);
}
)";

static const char* kFragUV = R"(#version 130
precision highp float;
in vec2 v_texCoord;
out vec4 fragColor;
uniform sampler2D u_texture;
uniform float u_fade;
void main() {
    vec3 rgb = texture2D(u_texture, v_texCoord).rgb * u_fade;
    float u = dot(rgb, vec3(-0.11457, -0.38543, 0.5)) + 0.5;
    float v = dot(rgb, vec3(0.5, -0.45415, -0.04585)) + 0.5;
    u = u * 224.0 / 255.0 + 16.0 / 255.0;
    v = v * 224.0 / 255.0 + 16.0 / 255.0;
    fragColor = vec4(u, v, 0.0, 1.0);
}
)";

static const char* kFragRgbaFade = R"(#version 130
precision highp float;
in vec2 v_texCoord;
out vec4 fragColor;
uniform sampler2D u_texture;
uniform float u_fade;
void main() {
    vec3 rgb = texture2D(u_texture, v_texCoord).rgb * u_fade;
    fragColor = vec4(rgb, 1.0);
}
)";

static GLuint compileShader(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        GLsizei len = 0;
        glGetShaderInfoLog(sh, sizeof(log), &len, log);
        geode::log::error("capture shader compile failed: {}", len ? log : "?");
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint linkProgram(const char* frag) {
    GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShader);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, frag);
    if (!vs || !fs) {
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "a_position");
    glBindAttribLocation(prog, 1, "a_texCoord");
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        GLsizei len = 0;
        glGetProgramInfoLog(prog, sizeof(log), &len, log);
        geode::log::error("capture program link failed: {}", len ? log : "?");
        glDeleteProgram(prog);
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

bool FboCapture::initShaders() {
    m_progY = linkProgram(kFragY);
    m_progUV = linkProgram(kFragUV);
    m_progRgba = linkProgram(kFragRgbaFade);
    if (!m_progY || !m_progUV || !m_progRgba) {
        return false;
    }
    m_uTexY = glGetUniformLocation(m_progY, "u_texture");
    m_uTexUV = glGetUniformLocation(m_progUV, "u_texture");
    m_uTexRgba = glGetUniformLocation(m_progRgba, "u_texture");
    m_uFadeY = glGetUniformLocation(m_progY, "u_fade");
    m_uFadeUV = glGetUniformLocation(m_progUV, "u_fade");
    m_uFadeRgba = glGetUniformLocation(m_progRgba, "u_fade");

    float vertices[] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
        1.0f,  -1.0f, 1.0f, 0.0f,
        1.0f,  1.0f,  1.0f, 1.0f,
        -1.0f, 1.0f,  0.0f, 1.0f
    };
    glGenVertexArrays(1, &m_vao);
    glBindVertexArray(m_vao);
    glGenBuffers(1, &m_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);
    return true;
}

static GLuint makeTexture(GLenum internal, GLsizei w, GLsizei h) {
    GLenum fmt = GL_RGBA;
    if (internal == GL_R8) {
        fmt = GL_RED;
    } else if (internal == GL_RG8) {
        fmt = GL_RG;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, fmt, GL_UNSIGNED_BYTE,
                 nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

bool FboCapture::init(unsigned width, unsigned height, bool deferStorage) {
    destroy();
    m_width = width;
    m_height = height;
    m_nv12Size = static_cast<size_t>(width) * height * 3 / 2;
    m_fade = 1.0f;
    m_cudaTextureDirect = false;
    m_texCursor = 0;
    m_visitMs = 0.0;
    m_visitN = 0;

    if (!initShaders()) {
        return false;
    }

    const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* ren = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    skkbot2::log::info("[RENDER] GL context: {} ({})",
                       ver ? ver : "?", ren ? ren : "?");

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    m_sceneTex = makeTexture(GL_RGBA8, static_cast<GLsizei>(m_width),
                             static_cast<GLsizei>(m_height));
    glGenFramebuffers(1, &m_sceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           m_sceneTex, 0);
    GLenum fboStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fboStatus != GL_FRAMEBUFFER_COMPLETE) {
        skkbot2::log::error("[RENDER] scene FBO incomplete: {:#x}",
                            static_cast<unsigned>(fboStatus));
    }
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    m_issued = 0;
    m_syncBusy.store(false, std::memory_order_relaxed);
    m_syncBusySkips = 0;

    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    if (!deferStorage) {
        return initPbos();
    }
    return true;
}

bool FboCapture::initCudaTextures(int count) {
    if (count <= 0) count = 1;
    if (!m_yTexPool.empty() && static_cast<int>(m_yTexPool.size()) == count) {
        return true;
    }
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    m_yTexPool.resize(count, 0);
    m_yFboPool.resize(count, 0);
    m_uvTexPool.resize(count, 0);
    m_uvFboPool.resize(count, 0);

    for (int i = 0; i < count; ++i) {
        m_yTexPool[i] = makeTexture(GL_R8, static_cast<GLsizei>(m_width),
                                    static_cast<GLsizei>(m_height));
        glGenFramebuffers(1, &m_yFboPool[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, m_yFboPool[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               m_yTexPool[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            skkbot2::log::error("[RENDER] Y pool FBO[{}] incomplete", i);
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            return false;
        }

        m_uvTexPool[i] = makeTexture(GL_RG8, static_cast<GLsizei>(m_width / 2),
                                     static_cast<GLsizei>(m_height / 2));
        glGenFramebuffers(1, &m_uvFboPool[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, m_uvFboPool[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               m_uvTexPool[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            skkbot2::log::error("[RENDER] UV pool FBO[{}] incomplete", i);
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            return false;
        }
    }
    m_texBusy = std::make_unique<std::atomic<bool>[]>(count);
    m_texBusyCount = count;
    for (int i = 0; i < count; ++i) {
        m_texBusy[i].store(false, std::memory_order_relaxed);
    }
    m_texCursor = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    return true;
}

bool FboCapture::initPbos() {
    if (m_pbo[0]) {
        return true;
    }
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    if (!m_yTex) {
        m_yTex = makeTexture(GL_R8, static_cast<GLsizei>(m_width),
                             static_cast<GLsizei>(m_height));
        glGenFramebuffers(1, &m_yFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_yFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               m_yTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            skkbot2::log::error(
                "[RENDER] Y plane FBO incomplete - the luma target must be a "
                "colour-renderable single-channel format");
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            return false;
        }
    }

    if (!m_uvTex) {
        m_uvTex = makeTexture(GL_RG8, static_cast<GLsizei>(m_width / 2),
                              static_cast<GLsizei>(m_height / 2));
        glGenFramebuffers(1, &m_uvFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_uvFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               m_uvTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            skkbot2::log::error(
                "[RENDER] UV plane FBO incomplete - the chroma target must be a "
                "colour-renderable two-channel format");
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            return false;
        }
    }

    const size_t yBytes = static_cast<size_t>(m_width) * m_height;
    const size_t uvBytes = yBytes / 2;
    glGenBuffers(PBO_COUNT, m_pbo);
    for (int i = 0; i < PBO_COUNT; i++) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[i]);
        glBufferData(GL_PIXEL_PACK_BUFFER, yBytes + uvBytes, nullptr,
                     GL_STREAM_READ);
        m_fence[i] = 0;
        m_mapped[i] = nullptr;
        m_heldInCuda[i] = false;
        m_encBusy[i].store(false, std::memory_order_relaxed);
        m_pts[i] = -1;
        m_seq[i] = 0;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    m_syncBuf.assign(m_nv12Size, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    return true;
}

void FboCapture::destroy() {
    if (m_vao) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
    if (m_vbo) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_progY) {
        glDeleteProgram(m_progY);
        m_progY = 0;
    }
    if (m_progUV) {
        glDeleteProgram(m_progUV);
        m_progUV = 0;
    }
    if (m_progRgba) {
        glDeleteProgram(m_progRgba);
        m_progRgba = 0;
    }
    for (int i = 0; i < 8; ++i) {
        if (m_sharedD3D11Fbos[i]) {
            glDeleteFramebuffers(1, &m_sharedD3D11Fbos[i]);
            m_sharedD3D11Fbos[i] = 0;
        }
        m_sharedD3D11AttachedTex[i] = 0;
    }
    for (int i = 0; i < PBO_COUNT; i++) {
        if (m_pbo[i]) {
            if (m_mapped[i]) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[i]);
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                m_mapped[i] = nullptr;
                m_encBusy[i].store(false, std::memory_order_relaxed);
            }
            if (m_fence[i]) {
                glDeleteSync(reinterpret_cast<GLsync>(m_fence[i]));
                m_fence[i] = 0;
            }
            m_heldInCuda[i] = false;
            glDeleteBuffers(1, &m_pbo[i]);
            m_pbo[i] = 0;
        }
    }    for (unsigned fbo : m_yFboPool) {
        if (fbo) glDeleteFramebuffers(1, &fbo);
    }
    m_yFboPool.clear();
    for (unsigned fbo : m_uvFboPool) {
        if (fbo) glDeleteFramebuffers(1, &fbo);
    }
    m_uvFboPool.clear();
    for (unsigned tex : m_yTexPool) {
        if (tex) glDeleteTextures(1, &tex);
    }
    m_yTexPool.clear();
    for (unsigned tex : m_uvTexPool) {
        if (tex) glDeleteTextures(1, &tex);
    }
    m_uvTexPool.clear();
    m_texBusy.reset();
    m_texBusyCount = 0;
    m_texCursor = 0;
    if (m_yFbo) {
        glDeleteFramebuffers(1, &m_yFbo);
        m_yFbo = 0;
    }
    if (m_uvFbo) {
        glDeleteFramebuffers(1, &m_uvFbo);
        m_uvFbo = 0;
    }
    if (m_sceneFbo) {
        glDeleteFramebuffers(1, &m_sceneFbo);
        m_sceneFbo = 0;
    }
    if (m_sceneTex) {
        glDeleteTextures(1, &m_sceneTex);
        m_sceneTex = 0;
    }
    if (m_yTex) {
        glDeleteTextures(1, &m_yTex);
        m_yTex = 0;
    }
    if (m_uvTex) {
        glDeleteTextures(1, &m_uvTex);
        m_uvTex = 0;
    }
    m_issued = 0;
}

static void logGLErr(const char* where) {
#ifdef SKKBOT_DEBUG_GL
    GLenum e = glGetError();
    if (e == GL_NO_ERROR) {
        return;
    }
    static std::map<std::string, int> s_count;
    const std::string key = std::string(where) + ":" + std::to_string(e);
    int& n = s_count[key];
    ++n;
    if (n > 3 && n % 1000 != 0) {
        return;
    }
    skkbot2::log::error("[RENDER] GL error {:#x} after {} (occurrence #{})",
                        static_cast<unsigned>(e), where, n);
#else
    (void)where;
#endif
}

static double g_lastVisitMs = 0.0;

static double nowCapture() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

static void renderSceneInto(unsigned w, unsigned h, GLuint fbo) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) {
        return;
    }
    constexpr GLenum kGlMultisample = 0x809Du;
    const GLboolean prevScissor = static_cast<GLboolean>(glIsEnabled(GL_SCISSOR_TEST));
    const GLboolean prevStencil = static_cast<GLboolean>(glIsEnabled(GL_STENCIL_TEST));
    const GLboolean prevMultisample = static_cast<GLboolean>(glIsEnabled(kGlMultisample));
    GLboolean prevColorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    glGetBooleanv(GL_COLOR_WRITEMASK, prevColorMask);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    if (prevMultisample) {
        glDisable(kGlMultisample);
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    const double visitT0 = nowCapture();
    reshade::beginVideoSceneCapture();
    scene->visit();
    reshade::endVideoSceneCapture();
    g_lastVisitMs = (nowCapture() - visitT0) * 1e3;
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glColorMask(prevColorMask[0], prevColorMask[1], prevColorMask[2], prevColorMask[3]);
    if (prevStencil) {
        glEnable(GL_STENCIL_TEST);
    }
    if (prevScissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    if (prevMultisample) {
        glEnable(kGlMultisample);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void FboCapture::issueReadback(int64_t pts, int texSlot) {
    const bool texDirect = m_cudaTextureDirect;
    const unsigned targetYFbo =
        (texDirect && !m_yFboPool.empty() && texSlot >= 0 &&
         texSlot < static_cast<int>(m_yFboPool.size()))
            ? m_yFboPool[texSlot]
            : m_yFbo;
    const unsigned targetUvFbo =
        (texDirect && !m_uvFboPool.empty() && texSlot >= 0 &&
         texSlot < static_cast<int>(m_uvFboPool.size()))
            ? m_uvFboPool[texSlot]
            : m_uvFbo;
    int slot = -1;
    if (!texDirect) {
        if (!pickIssueSlot(&slot)) {
            static uint64_t s_noSlot = 0;
            if (++s_noSlot <= 3 || (s_noSlot % 100) == 0) {
                skkbot2::log::warn("[RENDER] no free PBO slot (#{}) - frame skipped",
                                   s_noSlot);
            }
            return;
        }
    }

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevViewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    if (!texDirect) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[slot]);
        m_pts[slot] = pts;
        m_seq[slot] = m_issued;
    }

    const auto& rsCfg = reshade::config();
    const bool rsExclude = rsCfg.excludePlayer && reshade::anyVideoEffect(rsCfg);
    unsigned auxFbo = 0, auxTex = 0;
    bool auxOk = false;
    if (rsExclude) {
        auxOk = reshade::ensureAuxTarget(m_width, m_height, &auxFbo, &auxTex);
    }
    if (rsExclude && auxOk) {
        renderSceneInto(m_width, m_height, auxFbo);
        const int hiddenMask = reshade::hidePlayers();
        renderSceneInto(m_width, m_height, m_sceneFbo);
        reshade::restorePlayers(hiddenMask);
    } else {
        renderSceneInto(m_width, m_height, m_sceneFbo);
    }
    m_visitMs += g_lastVisitMs;
    m_visitN++;
    static bool logged = false;
    if (!logged) {
        logged = true;
        if (GLenum e = glGetError(); e != GL_NO_ERROR) {
            skkbot2::log::info(
                "[RENDER] scene visit() leaves GL error {:#x} pending (startup check)",
                static_cast<unsigned>(e));
        }
    }

    const bool rsFullScene = rsExclude && auxOk;
    const bool rsOk = reshade::processVideo(
        m_sceneTex, m_sceneTex, m_sceneFbo, m_width, m_height, m_videoTime,
        rsFullScene ? auxTex : 0);
    if (rsFullScene && !rsOk) {
        renderSceneInto(m_width, m_height, m_sceneFbo);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, targetYFbo);
    glViewport(0, 0, static_cast<GLsizei>(m_width),
               static_cast<GLsizei>(m_height));
    glDisable(GL_BLEND);
    glUseProgram(m_progY);
    glUniform1f(m_uFadeY, m_fade);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_sceneTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glUniform1i(m_uTexY, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
    logGLErr("passY draw");

    glBindFramebuffer(GL_FRAMEBUFFER, targetUvFbo);
    glViewport(0, 0, static_cast<GLsizei>(m_width / 2),
               static_cast<GLsizei>(m_height / 2));
    glDisable(GL_BLEND);
    glUseProgram(m_progUV);
    glUniform1f(m_uFadeUV, m_fade);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_sceneTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glUniform1i(m_uTexUV, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
    logGLErr("passUV draw");

    if (!texDirect) {
        const size_t yBytes = static_cast<size_t>(m_width) * m_height;
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glBindFramebuffer(GL_FRAMEBUFFER, m_yFbo);
        glReadPixels(0, 0, static_cast<GLsizei>(m_width),
                     static_cast<GLsizei>(m_height), GL_RED, GL_UNSIGNED_BYTE, 0);
        logGLErr("readPixels Y");
        glBindFramebuffer(GL_FRAMEBUFFER, m_uvFbo);
        glReadPixels(0, 0, static_cast<GLsizei>(m_width / 2),
                     static_cast<GLsizei>(m_height / 2), GL_RG, GL_UNSIGNED_BYTE,
                     reinterpret_cast<void*>(yBytes));
        logGLErr("readPixels UV");
        glPixelStorei(GL_PACK_ALIGNMENT, 4);

        m_fence[slot] =
            reinterpret_cast<uintptr_t>(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0));
        if (!m_fence[slot]) {
            GLenum e = glGetError();
            skkbot2::log::error("[RENDER] glFenceSync failed: {:#x}", static_cast<unsigned>(e));
        }
        m_issued++;

        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    } else {
        glFlush();
        m_issued++;
    }
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prevFbo);
    glViewport(prevViewport[0], prevViewport[1],
               static_cast<GLsizei>(prevViewport[2]),
               static_cast<GLsizei>(prevViewport[3]));
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_BLEND);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    ccGLInvalidateStateCache();
}

void FboCapture::syncReadback(uint8_t* dst) {
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint prevViewport[4];
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    const size_t yBytes = static_cast<size_t>(m_width) * m_height;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, m_yFbo);
    glReadPixels(0, 0, static_cast<GLsizei>(m_width),
                 static_cast<GLsizei>(m_height), GL_RED, GL_UNSIGNED_BYTE,
                 dst);
    glBindFramebuffer(GL_FRAMEBUFFER, m_uvFbo);
    glReadPixels(0, 0, static_cast<GLsizei>(m_width / 2),
                 static_cast<GLsizei>(m_height / 2), GL_RG, GL_UNSIGNED_BYTE,
                 dst + yBytes);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prevFbo);
    glViewport(prevViewport[0], prevViewport[1],
               static_cast<GLsizei>(prevViewport[2]),
               static_cast<GLsizei>(prevViewport[3]));
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_BLEND);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    ccGLInvalidateStateCache();
}

void FboCapture::displayPreview(float winW, float winH, bool blackOnly) {
    if (!m_sceneFbo) {
        return;
    }
    if (winW <= 0.0f || winH <= 0.0f) {
        return;
    }
    GLint prevDrawFbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
    GLint prevReadFbo = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
    GLint prevViewport[4];
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    GLboolean prevScissor = static_cast<GLboolean>(glIsEnabled(GL_SCISSOR_TEST));
    GLboolean prevBlend = static_cast<GLboolean>(glIsEnabled(GL_BLEND));
    GLboolean prevDepth = static_cast<GLboolean>(glIsEnabled(GL_DEPTH_TEST));

    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevDrawFbo);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (!blackOnly) {
        const float scale = std::min(winW / static_cast<float>(m_width),
                                     winH / static_cast<float>(m_height));
        const int dw = static_cast<int>(static_cast<float>(m_width) * scale);
        const int dh = static_cast<int>(static_cast<float>(m_height) * scale);
        const int dx = static_cast<int>(winW - dw) / 2;
        const int dy = static_cast<int>(winH - dh) / 2;
        glBlitFramebuffer(0, 0, static_cast<GLint>(m_width),
                          static_cast<GLint>(m_height), dx, dy, dx + dw, dy + dh,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
        logGLErr("displayPreview blit");
    }

    glBindFramebuffer(GL_FRAMEBUFFER, prevDrawFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prevReadFbo);
    glViewport(prevViewport[0], prevViewport[1],
               static_cast<GLsizei>(prevViewport[2]),
               static_cast<GLsizei>(prevViewport[3]));
    if (prevScissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    if (prevDepth) {
        glEnable(GL_DEPTH_TEST);
    }
    if (prevBlend) {
        glEnable(GL_BLEND);
    }
}


bool FboCapture::pickIssueSlot(int* slot) const {
    const unsigned start = m_issued % PBO_COUNT;
    for (int i = 0; i < PBO_COUNT; i++) {
        const int s = static_cast<int>((start + i) % PBO_COUNT);
        if (m_mapped[s] == nullptr && m_fence[s] == 0 && !m_heldInCuda[s]) {
            *slot = s;
            return true;
        }
    }
    return false;
}

bool FboCapture::pickHarvestSlot(int* slot) const {
    int best = -1;
    unsigned bestSeq = 0;
    for (int s = 0; s < PBO_COUNT; s++) {
        if (m_mapped[s] != nullptr || m_fence[s] == 0 || m_heldInCuda[s]) {
            continue;
        }
        if (best < 0 || m_seq[s] < bestSeq) {
            best = s;
            bestSeq = m_seq[s];
        }
    }
    if (best < 0) {
        return false;
    }
    *slot = best;
    return true;
}

bool FboCapture::hasFreeSlot() const {
    if (m_cudaTextureDirect) {
        if (!m_texBusy || m_texBusyCount <= 0) {
            return false;
        }
        const int nextSlot = static_cast<int>(m_texCursor % static_cast<unsigned>(m_texBusyCount));
        return !m_texBusy[nextSlot].load(std::memory_order_acquire);
    }
    for (int s = 0; s < PBO_COUNT; s++) {
        if (m_mapped[s] == nullptr && m_fence[s] == 0 && !m_heldInCuda[s]) {
            return true;
        }
        if ((m_mapped[s] != nullptr || m_heldInCuda[s]) &&
            !m_encBusy[s].load(std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

void FboCapture::releaseSlot(int slot) {
    if (slot < 0 || slot >= PBO_COUNT) {
        return;
    }
    m_encBusy[slot].store(false, std::memory_order_release);
}

void FboCapture::releaseTexSlot(int slot) {
    if (m_texBusy && slot >= 0 && slot < m_texBusyCount) {
        m_texBusy[slot].store(false, std::memory_order_release);
    }
}

void FboCapture::releaseSync() {
    m_syncBusy.store(false, std::memory_order_release);
}

void FboCapture::unmapReturnedSlots() {
    for (int s = 0; s < PBO_COUNT; s++) {
        if (m_encBusy[s].load(std::memory_order_acquire)) {
            continue;
        }
        if (m_mapped[s] != nullptr) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[s]);
            if (glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_FALSE) {
                skkbot2::log::warn("[RENDER] glUnmapBuffer reported data loss on "
                                   "slot {} - ownership bug", s);
            }
            m_mapped[s] = nullptr;
            if (m_fence[s]) {
                glDeleteSync(reinterpret_cast<GLsync>(m_fence[s]));
                m_fence[s] = 0;
            }
        } else if (m_cudaMode && m_heldInCuda[s]) {
            if (m_fence[s]) {
                glDeleteSync(reinterpret_cast<GLsync>(m_fence[s]));
                m_fence[s] = 0;
            }
            m_heldInCuda[s] = false;
        }
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

bool FboCapture::captureToSharedD3D11(unsigned sharedGlTex, int64_t pts, GrabResult* out, int slot) {
#ifdef GEODE_IS_WINDOWS
    if (!m_sceneFbo || !sharedGlTex || !m_progRgba) return false;
    if (slot < 0 || slot >= 8) slot = 0;

    GLint prevFbo = 0;
    GLint prevViewport[4] = {};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    const auto& rsCfg = reshade::config();
    const bool rsActive = reshade::anyVideoEffect(rsCfg);
    const bool canDirect = !rsActive && m_fade >= 0.9999f;
    const bool batchLocked = D3D11Interop::get().isGlBatchLocked();

    if (!m_sharedD3D11Fbos[slot]) {
        glGenFramebuffers(1, &m_sharedD3D11Fbos[slot]);
        m_sharedD3D11AttachedTex[slot] = 0;
    }

    if (canDirect) {
        if (!batchLocked && !D3D11Interop::get().lockGl(slot)) {
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
            return false;
        }
        if (m_sharedD3D11AttachedTex[slot] != sharedGlTex) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_sharedD3D11Fbos[slot]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   sharedGlTex, 0);
            m_sharedD3D11AttachedTex[slot] = sharedGlTex;
        }
        renderSceneInto(m_width, m_height, m_sharedD3D11Fbos[slot]);
        m_visitMs += g_lastVisitMs;
        m_visitN++;
        if (!batchLocked) D3D11Interop::get().unlockGl(slot);
        m_d3d11DirectFlipY = true;
    } else {
        m_d3d11DirectFlipY = false;
        const bool rsExclude = rsCfg.excludePlayer && rsActive;
        unsigned auxFbo = 0, auxTex = 0;
        bool auxOk = false;
        if (rsExclude) {
            auxOk = reshade::ensureAuxTarget(m_width, m_height, &auxFbo, &auxTex);
        }
        if (rsExclude && auxOk) {
            renderSceneInto(m_width, m_height, auxFbo);
            const int hiddenMask = reshade::hidePlayers();
            renderSceneInto(m_width, m_height, m_sceneFbo);
            reshade::restorePlayers(hiddenMask);
        } else {
            renderSceneInto(m_width, m_height, m_sceneFbo);
        }
        m_visitMs += g_lastVisitMs;
        m_visitN++;

        const bool rsFullScene = rsExclude && auxOk;
        const bool rsOk = reshade::processVideo(
            m_sceneTex, m_sceneTex, m_sceneFbo, m_width, m_height, m_videoTime,
            rsFullScene ? auxTex : 0);
        if (rsFullScene && !rsOk) {
            renderSceneInto(m_width, m_height, m_sceneFbo);
        }

        if (!batchLocked && !D3D11Interop::get().lockGl(slot)) {
            glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
            glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
            return false;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, m_sharedD3D11Fbos[slot]);
        if (m_sharedD3D11AttachedTex[slot] != sharedGlTex) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   sharedGlTex, 0);
            m_sharedD3D11AttachedTex[slot] = sharedGlTex;
        }
        glViewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glUseProgram(m_progRgba);
        glUniform1f(m_uFadeRgba, m_fade);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_sceneTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glUniform1i(m_uTexRgba, 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindVertexArray(m_vao);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glBindVertexArray(0);

        if (!batchLocked) D3D11Interop::get().unlockGl(slot);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prevFbo);
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    ccGLInvalidateStateCache();

    if (out) {
        *out = GrabResult{};
        out->slot = -1;
        out->pts = pts;
    }
    return true;
#else
    (void)sharedGlTex; (void)pts; (void)out;
    return false;
#endif
}

bool FboCapture::grab(int64_t pts, GrabResult* out) {
    if (!out) {
        return false;
    }
    if (m_cudaTextureDirect) {
        if (!m_sceneFbo || m_yTexPool.empty() || m_uvTexPool.empty()) {
            return false;
        }
        const int texSlot = static_cast<int>(m_texCursor % m_yTexPool.size());
        if (m_texBusy && texSlot < m_texBusyCount) {
            if (m_texBusy[texSlot].load(std::memory_order_acquire)) {
                return false;
            }
            m_texBusy[texSlot].store(true, std::memory_order_release);
        }
        ++m_texCursor;
        issueReadback(pts, texSlot);
        out->data = nullptr;
        out->slot = texSlot;
        out->preCopied = false;
        out->cudaTextureDirect = true;
        out->pts = pts;
        return true;
    }
    if (!m_pbo[0]) {
        return false;
    }
    unmapReturnedSlots();

    int slot = -1;
    bool got = false;
    if (m_issued >= 1 && pickHarvestSlot(&slot)) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[slot]);
        GLenum st = GL_TIMEOUT_EXPIRED;
        for (int tryWait = 0; tryWait < 5 && st == GL_TIMEOUT_EXPIRED; tryWait++) {
            st = glClientWaitSync(reinterpret_cast<GLsync>(m_fence[slot]),
                                  GL_SYNC_FLUSH_COMMANDS_BIT, 50'000'000ull);
        }
        if (st == GL_ALREADY_SIGNALED || st == GL_CONDITION_SATISFIED) {
            if (m_cudaMode) {
                m_heldInCuda[slot] = true;
                m_encBusy[slot].store(true, std::memory_order_release);
                out->data = nullptr;
                out->slot = slot;
                out->preCopied = false;
                out->pts = m_pts[slot];
                got = true;
            } else {
                void* mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, m_nv12Size,
                                                GL_MAP_READ_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
                if (!mapped) {
                    mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, m_nv12Size,
                                              GL_MAP_READ_BIT);
                }
                if (mapped) {
                    m_mapped[slot] = static_cast<uint8_t*>(mapped);
                    m_encBusy[slot].store(true, std::memory_order_release);
                    out->data = m_mapped[slot];
                    out->slot = slot;
                    out->preCopied = false;
                    out->pts = m_pts[slot];
                    got = true;
                } else {
                    logGLErr("glMapBufferRange");
                    skkbot2::log::warn("[RENDER] capture map failed (fence was "
                                       "signaled)");
                }
            }
        } else {
            static uint64_t s_failLog = 0;
            if (++s_failLog <= 3 || (s_failLog % 20) == 0) {
                skkbot2::log::warn(
                    "[RENDER] capture fence not signaled: st={:#x} issued={} "
                    "slot={} fence={}",
                    static_cast<unsigned>(st), m_issued, slot,
                    static_cast<unsigned long long>(m_fence[slot]));
            }
            if (m_fence[slot]) {
                glDeleteSync(reinterpret_cast<GLsync>(m_fence[slot]));
                m_fence[slot] = 0;
            }
            m_heldInCuda[slot] = false;
            m_encBusy[slot].store(false, std::memory_order_release);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }

    if (!got && m_issued >= 1) {
        if (m_syncBusy.load(std::memory_order_acquire)) {
            ++m_syncBusySkips;
            if (m_syncBusySkips <= 3) {
                skkbot2::log::warn("[RENDER] sync fallback skipped: previous "
                                   "one still held by the encoder (#{})",
                                   m_syncBusySkips);
            }
        } else {
            static uint64_t s_fbLog = 0;
            if (++s_fbLog <= 3 || (s_fbLog % 30) == 0) {
                skkbot2::log::warn("[RENDER] sync-readback fallback (#{})", s_fbLog);
            }
            syncReadback(m_syncBuf.data());
            m_syncBusy.store(true, std::memory_order_release);
            const int lastIssued = static_cast<int>((m_issued - 1) % PBO_COUNT);
            out->data = m_syncBuf.data();
            out->slot = -1;
            out->preCopied = true;
            out->pts = m_pts[lastIssued];
            got = true;
        }
    }

    issueReadback(pts);

    return got;
}

}
}
