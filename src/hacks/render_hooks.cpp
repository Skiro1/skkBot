#include "skkBot.hpp"
#include "render/renderer.hpp"
#include "render/audiocap.hpp"
#include "gui/skkbot_gui.hpp"
#include "version_offsets.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <Geode/binding/GJGameState.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/loader/Tulip.hpp>
#include <Geode/utils/addresser.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CCEGLView.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fmt/format.h>

using namespace geode::prelude;


namespace skkbot2 {
namespace render {

namespace {
std::atomic<bool> s_musicRestartPending{false};
int s_lastMusicId = -1;
}

int getLastMusicId() {
    return s_lastMusicId;
}

void setLastMusicId(int id) {
    s_lastMusicId = id;
}

void armMusicRestart() {
    s_musicRestartPending.store(true);
}

void disarmMusicRestart() {
    s_musicRestartPending.store(false);
}

bool musicRestartPending() {
    return s_musicRestartPending.load();
}

namespace {
}

double musicPositionSeconds() {
    auto* audio = FMODAudioEngine::get();
    if (!audio) {
        return -1.0;
    }
    FMOD::Channel* chan = nullptr;
    if (s_lastMusicId >= 0) {
        const int chanId = audio->getMusicChannelID(s_lastMusicId);
        if (chanId >= 0) {
            chan = audio->channelForChannelID(chanId);
        }
    }
    if (!chan) {
        unsigned int best = 0;
        for (auto& [id, c] : audio->m_channelIDToChannel) {
            if (!c) continue;
            bool playing = false;
            if (c->isPlaying(&playing) != FMOD_OK || !playing) continue;
            unsigned int pos = 0;
            if (c->getPosition(&pos, FMOD_TIMEUNIT_MS) == FMOD_OK &&
                pos > best) {
                best = pos;
                chan = c;
            }
        }
        return chan ? static_cast<double>(best) / 1000.0 : -1.0;
    }
    unsigned int pos = 0;
    if (chan->getPosition(&pos, FMOD_TIMEUNIT_MS) != FMOD_OK) {
        return -1.0;
    }
    return static_cast<double>(pos) / 1000.0;
}

void unpauseRenderAudio(const char* where, bool logDiag) {
    auto* audio = FMODAudioEngine::get();
    if (!audio) {
        return;
    }
    bool bgPaused = false;
    bool globPaused = false;
    float bgVol = -1.0f;
    float globVol = -1.0f;
    if (audio->m_backgroundMusicChannel) {
        (void)audio->m_backgroundMusicChannel->getPaused(&bgPaused);
        (void)audio->m_backgroundMusicChannel->getVolume(&bgVol);
        (void)audio->m_backgroundMusicChannel->setPaused(false);
    }
    if (audio->m_globalChannel) {
        (void)audio->m_globalChannel->getPaused(&globPaused);
        (void)audio->m_globalChannel->getVolume(&globVol);
        (void)audio->m_globalChannel->setPaused(false);
    }
    for (auto& [gid, grp] : audio->m_globalChannelGroups) {
        if (grp) {
            (void)grp->setPaused(false);
        }
    }
    const bool hadAllPaused = audio->m_allAudioPaused;
    const bool hadGlobPaused = audio->m_globalChannelPaused;
    audio->resumeAllAudio();
    audio->resumeAllMusic();
    audio->m_allAudioPaused = false;
    audio->m_globalChannelPaused = false;
    int unpausedChans = 0;
    for (auto& [id, chan] : audio->m_channelIDToChannel) {
        if (!chan) continue;
        bool playing = false;
        bool paused = false;
        if (chan->isPlaying(&playing) == FMOD_OK && playing &&
            chan->getPaused(&paused) == FMOD_OK && paused) {
            (void)chan->setPaused(false);
            ++unpausedChans;
        }
    }
    if (logDiag && (hadAllPaused || hadGlobPaused || bgPaused || globPaused || unpausedChans > 0)) {
        skkbot2::log::info(
            "[RENDER] audio unpause({}): allPaused={}->0 globFlag={} "
            "bgGrp=(paused={} vol={:.2f}) globGrp=(paused={} vol={:.2f}) chansUnpaused={}",
            where ? where : "?", hadAllPaused ? 1 : 0, hadGlobPaused ? 1 : 0,
            bgPaused ? 1 : 0, bgVol, globPaused ? 1 : 0, globVol, unpausedChans);
    }
}

bool tickPendingMusicRestart() {
    if (!s_musicRestartPending.load()) {
        return false;
    }
    if (!Renderer::get().isRecording()) {
        disarmMusicRestart();
        return false;
    }
    auto* pl = PlayLayer::get();
    static auto s_lastWaitLog = std::chrono::steady_clock::time_point{};
    if (!pl || !pl->m_musicPrepared) {
        auto now = std::chrono::steady_clock::now();
        if (now - s_lastWaitLog > std::chrono::seconds(1)) {
            s_lastWaitLog = now;
            skkbot2::log::debug("AUDIO_DEFERRED_WAIT pl={} prepared={}",
                pl ? 1 : 0, pl ? (pl->m_musicPrepared ? 1 : 0) : -1);
        }
        return false;
    }
    s_musicRestartPending.store(false);
    skkbot2::render::Renderer::get().noteMusicRestartFired();
    pl->startMusic();
    if (auto* engine = FMODAudioEngine::get()) {
        const double songOffset = pl->m_levelSettings ? pl->m_levelSettings->m_songOffset : 0.0;
        const unsigned int targetMs = static_cast<unsigned int>(
            std::max(0.0, (songOffset + pl->m_gameState.m_levelTime) * 1000.0));
        engine->setBackgroundMusicVolume(engine->m_musicVolume);
        Renderer::get().setInternalMusicSeek(true);
        engine->startMusic(0, 0, 0, 0, false, s_lastMusicId, false, false);
        if (targetMs > 0) {
            engine->setMusicTimeMS(targetMs, false, s_lastMusicId);
        }
        engine->pauseAllAudio();
        engine->resumeAllAudio();
        engine->m_allAudioPaused = false;
        Renderer::get().setInternalMusicSeek(false);
        skkbot2::log::info("AUDIO_RESTART_DEFERRED musicID={} target={}ms vol={:.3f} "
                           "start+pause/resume",
            s_lastMusicId, targetMs, engine->m_musicVolume);
    } else {
        skkbot2::log::info("AUDIO_RESTART_DEFERRED musicID={}", s_lastMusicId);
    }
    return false;
}

static geode::Hook* s_fmodUpdateHook = nullptr;

void enableFmodUpdateHook(bool enable) {
    if (s_fmodUpdateHook) {
        if (enable) {
            (void)s_fmodUpdateHook->enable();
        } else {
            (void)s_fmodUpdateHook->disable();
        }
    }
}

void FMODSystemUpdateHook(FMOD::System* self) {
    auto& ac = AudioCapture::get();
    if (!ac.active()) {
        self->update();
        return;
    }
    if (!ac.shouldUpdateFmod()) {
        return;
    }
    unsigned int bufferLength = 0;
    int bufferCount = 0;
    self->getDSPBufferSize(&bufferLength, &bufferCount);
    if (bufferLength == 0) {
        bufferLength = 1024;
    }
    const double requiredDt = std::max(ac.fmodTime() - ac.pumpedSeconds(), 0.0);
    const int maxSamplesThisCall = std::max(static_cast<int>(bufferLength) * 64,
                                            ac.sampleRate());
    int requiredSamples = static_cast<int>(std::llround(requiredDt * static_cast<double>(ac.sampleRate())));
    if (requiredSamples > maxSamplesThisCall) requiredSamples = maxSamplesThisCall;
    const uint64_t cbBefore = ac.dspCallbackCount();
    const int64_t dspBefore = ac.dspSamplesProduced();
    int processedSamples = 0;
    while (requiredSamples > processedSamples && processedSamples < 2000000) {
        self->update();
        processedSamples += static_cast<int>(bufferLength);
    }
    if (processedSamples > 0 && ac.pumpedSamples() == 0) {
        int outType = -1;
        FMOD_OUTPUTTYPE ot{};
        if (self->getOutput(&ot) == FMOD_OK) outType = static_cast<int>(ot);
        skkbot2::log::info(
            "[RENDER] fmod-hook first pump: outType={} sr={} ch={} bufLen={} bufCnt={} reqDt={:.4f}s proc={}",
            outType, ac.sampleRate(), ac.channels(), bufferLength, bufferCount, requiredDt, processedSamples);
    }
    const uint64_t cbDelta = ac.dspCallbackCount() - cbBefore;
    const int64_t dspDelta = ac.dspSamplesProduced() - dspBefore;
    if (processedSamples > 0 && (cbDelta == 0 || dspDelta != processedSamples)) {
        static int s_dspMismatchWarn = 0;
        if (s_dspMismatchWarn++ < 10) {
            skkbot2::log::warn(
                "[RENDER] fmod-hook DSP mismatch: processed={} dspDelta={} cbDelta={} "
                "bufLen={} lastCbLen={} fmodT={:.4f}s pumpedT={:.4f}s",
                processedSamples, dspDelta, cbDelta, bufferLength,
                ac.lastDspCallbackLength(), ac.fmodTime(), ac.pumpedSeconds());
        }
    }
    ac.onPumped(processedSamples);
}

}
}

class $modify(CCDirector) {
    $override
    void drawScene() {
        auto& renderer = skkbot2::render::Renderer::get();
        if (!renderer.isRecording()) {
            CCDirector::drawScene();
            return;
        }
        auto* pl = PlayLayer::get();
        if (!pl) {
            renderer.stop();
            CCDirector::drawScene();
            return;
        }
        if (pl->m_isPaused) {
            renderer.setPausedAnimInterval(true);
            if (!renderer.levelPauseLogged()) {
                renderer.noteLevelPaused();
                skkbot2::log::info("[RENDER] level paused - recording held; "
                                   "the pause is not written to the video");
            }
            renderer.restoreViewForPauseMenu();
            CCDirector::drawScene();
            return;
        }
        renderer.setPausedAnimInterval(false);
        if (renderer.levelPauseLogged()) {
            renderer.noteLevelResumed();
            skkbot2::log::info("[RENDER] level resumed - video and audio "
                               "continue from the pre-pause position");
        }
        if (!pl->m_started) {
            CCDirector::drawScene();
            return;
        }
        renderer.acquireView();
        const double frameT0 = skkbot2::render::Renderer::nowWall();
        auto stepFn = [this](float physicsDt) {
            this->m_pScheduler->update(physicsDt);
        };
        if (renderer.isFastRender()) {
            static double s_lastFastPresent = 0.0;
            double lastPoll = frameT0;
            if (s_lastFastPresent <= 0.0) {
                s_lastFastPresent = frameT0;
            }
            while (renderer.isRecording() && !pl->m_isPaused && pl->m_started) {
                CCPoolManager::sharedPoolManager()->push();
                renderer.drive(pl, stepFn);
                CCPoolManager::sharedPoolManager()->pop();
                if (!renderer.isRecording() || pl->m_isPaused) {
                    break;
                }
                const double now = skkbot2::render::Renderer::nowWall();
                if ((now - s_lastFastPresent) >= 0.5) {
                    break;
                }
                if (renderer.ringFull()) {
                    renderer.waitForRingSpace(2);
                }
                if ((now - lastPoll) >= 0.016) {
                    this->m_pobOpenGLView->pollEvents();
                    lastPoll = skkbot2::render::Renderer::nowWall();
                }
            }
            const double now = skkbot2::render::Renderer::nowWall();
            if ((now - s_lastFastPresent) >= 0.5 || !renderer.isRecording() || pl->m_isPaused) {
                renderer.drawPreview();
                const double viewT0 = skkbot2::render::Renderer::nowWall();
                renderer.useWindowViewForUi();
                renderer.noteStage(skkbot2::render::Renderer::nowWall() - viewT0,
                                   skkbot2::render::Renderer::Stage::ViewUi);
                const double swapT0 = skkbot2::render::Renderer::nowWall();
                this->m_pobOpenGLView->swapBuffers();
                renderer.noteStage(skkbot2::render::Renderer::nowWall() - swapT0,
                                   skkbot2::render::Renderer::Stage::Swap);
                s_lastFastPresent = now;
            } else {
                this->m_pobOpenGLView->pollEvents();
                renderer.noteStage(0.0, skkbot2::render::Renderer::Stage::ViewUi);
                renderer.noteStage(0.0, skkbot2::render::Renderer::Stage::Swap);
            }
        } else {
            renderer.drive(pl, stepFn);
            renderer.drawPreview();
            const double viewT0 = skkbot2::render::Renderer::nowWall();
            renderer.useWindowViewForUi();
            renderer.noteStage(skkbot2::render::Renderer::nowWall() - viewT0,
                               skkbot2::render::Renderer::Stage::ViewUi);
            const double swapT0 = skkbot2::render::Renderer::nowWall();
            this->m_pobOpenGLView->swapBuffers();
            renderer.noteStage(skkbot2::render::Renderer::nowWall() - swapT0,
                               skkbot2::render::Renderer::Stage::Swap);
        }
        renderer.noteStage(skkbot2::render::Renderer::nowWall() - frameT0,
                           skkbot2::render::Renderer::Stage::Frame);
    }
};

class $modify(CCEGLView) {
    $override
    void setFrameSize(float width, float height) {
        if (skkbot2::render::Renderer::get().handleFrameSizeChange(width,
                                                                   height)) {
            return;
        }
        CCEGLView::setFrameSize(width, height);
    }

    $override
    void onGLFWframebuffersize(GLFWwindow* window, int width, int height) {
        if (skkbot2::render::Renderer::get().handleFramebufferSizeChange(
                width, height)) {
            return;
        }
        CCEGLView::onGLFWframebuffersize(window, width, height);
    }

    $override
    void onGLFWWindowSizeFunCallback(GLFWwindow* window, int width,
                                     int height) {
        if (skkbot2::render::Renderer::get().handleWindowSizeChange()) {
            return;
        }
        CCEGLView::onGLFWWindowSizeFunCallback(window, width, height);
    }

    $override
    void toggleLockCursor(bool locked) {
        if (locked && skkbot2::gui::get().open) {
            locked = false;
        }
        CCEGLView::toggleLockCursor(locked);
    }
};

namespace {
    unsigned int g_lastSongTimeMS = 0;
    bool g_haveSongTime = false;
}

void traceMusicStart(const char* tag, unsigned int musicID, unsigned int timeArg);
class $modify(PlayLayer) {
    $override
    void onExit() {
        skkbot2::render::disarmMusicRestart();
        g_lastSongTimeMS = 0;
        g_haveSongTime = false;
        skkbot2::entryFreezeReset();
        PlayLayer::onExit();
    }

    $override
    void pauseGame(bool unfocused) {
        auto& renderer = skkbot2::render::Renderer::get();
        if (renderer.isRecording()) {
            renderer.restoreViewForPauseMenu();
        }
        PlayLayer::pauseGame(unfocused);
    }

    $override
    void startMusic() {
        traceMusicStart("playLayer.startMusic", 0, 0);
        PlayLayer::startMusic();
    }
};


static void traceMusicStart(const char* tag, unsigned int musicID, unsigned int timeArg) {
    auto* playLayer = PlayLayer::get();
    double levelTime = 0.0;
    int frozenFlag = -1;
    if (playLayer) {
        levelTime = playLayer->m_gameState.m_levelTime;
        frozenFlag = static_cast<int>(
            *reinterpret_cast<const uint8_t*>(
                reinterpret_cast<uintptr_t>(playLayer) + skk::offsets::kFieldPauseFlagOffset));
    }
    auto* engine = ReplayEngine::get();
    skkbot2::log::info(
        "[SONG] {} id={} offset={}ms levelTime={:.4f} pauseFlag={} engineMode={} playLayer={}",
        tag, musicID, timeArg, levelTime, frozenFlag,
        engine ? static_cast<int>(engine->engineMode) : -2,
        playLayer ? 1 : 0);
    auto* audio = FMODAudioEngine::get();
    if (!audio) {
        skkbot2::log::info("[SONG] fmod: no engine");
        return;
    }
    if (audio->m_channelIDToChannel.empty()) {
        skkbot2::log::info("[SONG] fmod: no channels");
        return;
    }
    std::string dump;
    for (auto& [id, chan] : audio->m_channelIDToChannel) {
        if (!chan) continue;
        bool playing = false;
        bool paused = false;
        unsigned int pos = 0;
        int state = 0;
        if (chan->isPlaying(&playing) == FMOD_OK && playing) {
            state = (chan->getPaused(&paused) == FMOD_OK && paused) ? 2 : 1;
        }
        (void)chan->getPosition(&pos, FMOD_TIMEUNIT_MS);
        dump += fmt::format(" [{}:s{}@{}]", id, state, pos);
    }
    skkbot2::log::info("[SONG] fmod: busVol={:.2f} allPaused={} chans={}",
        audio->m_musicVolume, audio->m_allAudioPaused ? 1 : 0, dump);
}

class $modify(FMODAudioEngine) {
    $override
    void update(float dt) {
        skkbot2::render::tickPendingMusicRestart();
        auto& ac = skkbot2::render::AudioCapture::get();
        if (ac.active()) {
            if (!ac.shouldUpdateFmod()) {
                return;
            }
            auto* pl = PlayLayer::get();
            if (!pl || !pl->m_isPaused) {
                skkbot2::render::unpauseRenderAudio("fmod-update", false);
            }
            ac.addFmodTime(dt);
            FMODAudioEngine::update(dt);
            if (!pl || !pl->m_isPaused) {
                skkbot2::render::unpauseRenderAudio("fmod-post-update", false);
            }
            return;
        }
        FMODAudioEngine::update(dt);
    }

    $override
    void loadAndPlayMusic(std::string path, unsigned int time, int musicID) {
        traceMusicStart("loadAndPlayMusic", static_cast<unsigned int>(musicID), time);
        skkbot2::render::setLastMusicId(musicID);
        FMODAudioEngine::loadAndPlayMusic(path, time, musicID);
    }

    $override
    void queueStartMusic(std::string audioFilename, float pitch, float unknown,
                         float volume, bool loop, int start, int end,
                         int fadeIn, int fadeOut, int musicID, bool p10,
                         int channelID, bool noPrepare, bool dontReset) {
        traceMusicStart("queueStartMusic", static_cast<unsigned int>(musicID),
                        static_cast<unsigned int>(start));
        skkbot2::render::setLastMusicId(musicID);
        FMODAudioEngine::queueStartMusic(audioFilename, pitch, unknown, volume,
            loop, start, end, fadeIn, fadeOut, musicID, p10, channelID,
            noPrepare, dontReset);
    }

    $override
    void startMusic(int start, int end, int fadeIn, int fadeOut, bool loop,
                    int musicID, bool noResume, bool dontReset) {
        traceMusicStart("startMusic", static_cast<unsigned int>(musicID),
                        static_cast<unsigned int>(start));
        skkbot2::render::setLastMusicId(musicID);
        FMODAudioEngine::startMusic(start, end, fadeIn, fadeOut, loop, musicID,
            noResume, dontReset);
    }

    $override
    void setMusicTimeMS(unsigned int time, bool dontWait, int musicID) {
        auto& r = skkbot2::render::Renderer::get();
        if (r.preFirstFrame() && time == 0 && !r.internalMusicSeek()) {
            traceMusicStart("setMusicTimeMS[suppressed-pre-first-frame]", static_cast<unsigned int>(musicID), time);
            return;
        }
        g_lastSongTimeMS = time;
        g_haveSongTime = true;
        traceMusicStart("setMusicTimeMS", static_cast<unsigned int>(musicID), time);
        FMODAudioEngine::setMusicTimeMS(time, dontWait, musicID);
    }

    $override
    void playMusic(std::string path, bool shouldLoop, float fadeInTime,
                   int channel) {
        traceMusicStart("playMusic", 0, 0);
        FMODAudioEngine::playMusic(path, shouldLoop, fadeInTime, channel);
    }

    $override
    void loadMusic(std::string path, float speed, float unknown, float volume,
                   bool shouldLoop, int musicID, int channelID,
                   bool dontReset) {
        traceMusicStart("loadMusic", static_cast<unsigned int>(musicID), 0);
        skkbot2::render::setLastMusicId(musicID);
        FMODAudioEngine::loadMusic(path, speed, unknown, volume, shouldLoop,
            musicID, channelID, dontReset);
    }
};

$execute {
    auto addr = reinterpret_cast<void*>(
        geode::addresser::getNonVirtual(&FMOD::System::update));
    auto res = Mod::get()->hook(
        addr,
        &skkbot2::render::FMODSystemUpdateHook,
        "FMOD::System::update",
        tulip::hook::TulipConvention::Stdcall);
    if (res.isOk()) {
        skkbot2::render::s_fmodUpdateHook = res.unwrap();
        (void)skkbot2::render::s_fmodUpdateHook->disable();
    } else {
        skkbot2::log::error("Failed to hook FMOD::System::update: {}", res.unwrapErr());
    }
}
