#pragma once

#include "skkBot.hpp"
#include "core/autosave_recorder.hpp"
#include "format/gdr2/gdr2.hpp"
#include "format/slc/slc.hpp"
#include "format/GBR/gbr.hpp"
#include "format/nhm/nhm.hpp"
#include "format/xe/xe.hpp"
#include "format/ttrl/ttrl.hpp"
#include "format/echo/echo.hpp"
#include "format/ast/ast.hpp"
#include "logger/logger.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/Notification.hpp>
#include <imgui.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#ifdef GEODE_IS_WINDOWS
#include <windows.h>
#include <shellapi.h>
#endif

#include "gui/skkbot_gui.hpp"
#include "core/autosave_recorder.hpp"
#include "skc/skc_bot.hpp"


namespace skkbot2::gui {

inline bool startRecording(std::string const& macroName) {
    auto& gui = skkbot2::gui::get();
    if (gui.macroBotType == Gui::MacroBotType::SKC) {
        auto* playLayer = PlayLayer::get();
        if (!playLayer || !playLayer->m_level) {
            return false;
        }
        if (playLayer->m_hasCompletedLevel || playLayer->m_levelEndAnimationStarted) {
            return false;
        }

        auto* engine = ReplayEngine::get();
        if (engine && engine->engineMode != MODE_DISABLED) {
            engine->haltExecution();
        }
        if (engine && engine->pendingAction != ReplayEngine::PendingAction::None) {
            engine->clearPendingAction();
        }

        auto& bot = skk::skc::Bot::get();
        if (!macroName.empty()) {
            bot.setMacroName(macroName);
        }
        bot.setTps(gui.tpsEnabled ? gui.tpsValue : 240.0);
        bot.bindLevel(playLayer->m_level);
        bot.startRecording();

        skkbot2::Logger::get().setSessionMode(
            skkbot2::Logger::SessionMode::Record
        );
        return true;
    }

    auto* playLayer = PlayLayer::get();
    auto* engine = ReplayEngine::get();

    if (!playLayer || !playLayer->m_level) {
        return false;
    }
    if (playLayer->m_hasCompletedLevel || playLayer->m_levelEndAnimationStarted) {
        return false;
    }

    auto& bot = skk::skc::Bot::get();
    if (bot.isEnabled() || bot.isPlaybackArmed() || bot.getPendingAction() != skk::skc::PendingAction::None) {
        bot.stop();
        bot.clearPendingAction();
    }

    if (engine->engineMode != MODE_DISABLED) {
        engine->haltExecution();
    }

    skkbot2::Logger::get().setSessionMode(
        skkbot2::Logger::SessionMode::Record
    );

    if (!engine->beginCapture(playLayer->m_level)) {
        skkbot2::Logger::get().setSessionMode(
            skkbot2::Logger::SessionMode::None
        );
        return false;
    }

    if (!macroName.empty()) {
        if (engine->activeSk) {
            engine->activeSk->name = macroName;
        }
        if (engine->activeMacro) {
            engine->activeMacro->name = macroName;
        }
    }

    return true;
}

inline void stopRecording(std::string const& macroName) {
    auto& gui = skkbot2::gui::get();


    if (gui.macroBotType == Gui::MacroBotType::SKC) {
        auto& bot = skk::skc::Bot::get();
        if (!macroName.empty()) {
            bot.setMacroName(macroName);
        }
        bot.stop();
        skkbot2::Logger::get().setSessionMode(
            skkbot2::Logger::SessionMode::None
        );
        return;
    }

    auto* engine = ReplayEngine::get();

    if (!macroName.empty()) {
        if (engine->activeSk) {
            engine->activeSk->name = macroName;
        }
        if (engine->activeMacro) {
            engine->activeMacro->name = macroName;
        }
    }

    engine->haltExecution();
    skkbot2::Logger::get().setSessionMode(
        skkbot2::Logger::SessionMode::None
    );
}

inline bool importForeignMacroIntoSkc(std::string const& ext,
                                      std::filesystem::path const& path,
                                      std::string const& name) {
    auto foreignAdopt = [](skk::skc::Macro macro, std::string const& n,
                           uint32_t levelId = 0, std::string levelName = {}) {
        auto& gui = skkbot2::gui::get();
        if (!gui.lockDelta || gui.realTime) {
            gui.lockDelta = true;
            gui.realTime = false;
            Mod::get()->setSavedValue("gui_timing_lock_delta", true);
            Mod::get()->setSavedValue("gui_timing_real_time", false);
            dropCarry();
            skkbot2::log::info("skkBot2: foreign import -> Timing Mode LOCK DELTA (auto)");
        }
        if (auto* engine = ReplayEngine::get()) {
            const bool macroPhysics21 = macro.physics21 || macro.header.physics21;
            macro.physics21 = macroPhysics21;
            macro.header.physics21 = macroPhysics21;
            if (engine->physics21 != macroPhysics21) {
                engine->physics21 = macroPhysics21;
                Mod::get()->setSavedValue("gui_21_physics", macroPhysics21);
                if (auto* pl = PlayLayer::get()) {
                    skkbot2::physics21::syncState(pl);
                }
            }
            skkbot2::log::info("skkBot2: foreign import -> 2.1 Physics {} (from macro)",
                               macroPhysics21 ? "enabled" : "disabled");
        }
        return skk::skc::Bot::get().adopt(std::move(macro), n, levelId, levelName);
    };

    if (ext == ".gdr2") {
        skk::skc::Macro macro;
        skk::gdr2::Replay info;
        std::string reason;
        if (!skk::gdr2::importFile(path, macro, &info, reason)) {
            skkbot2::log::error("[GDR2] import failed: {}", reason);
            return false;
        }
        return foreignAdopt(std::move(macro), name, info.levelId, info.levelName);
    }
    if (ext == ".nhm") {
        skk::skc::Macro macro;
        std::string reason;
        if (!skk::nhm::importFile(path, macro, nullptr, reason)) {
            skkbot2::log::error("[NHM] import failed: {}", reason);
            return false;
        }
        return foreignAdopt(std::move(macro), name);
    }
    if (ext == ".xe") {
        skk::skc::Macro macro;
        std::string reason;
        if (!skk::xe::importFile(path, macro, nullptr, reason)) {
            skkbot2::log::error("[XE] import failed: {}", reason);
            return false;
        }
        return foreignAdopt(std::move(macro), name);
    }
    if (ext == ".ttrl") {
        skk::skc::Macro macro;
        std::string reason;
        if (!skk::ttrl::importFile(path, macro, nullptr, reason)) {
            skkbot2::log::error("[TTRL] import failed: {}", reason);
            return false;
        }
        return foreignAdopt(std::move(macro), name);
    }
    if (ext == ".echo") {
        skk::skc::Macro macro;
        skk::echo::Replay info;
        std::string reason;
        if (!skk::echo::importFile(path, macro, &info, reason)) {
            skkbot2::log::error("[ECHO] import failed: {}", reason);
            return false;
        }
        if (!info.caution.empty()) {
            Notification::create(
                info.caution, NotificationIcon::Warning, NOTIFICATION_LONG_TIME
            )->show();
        }
        return foreignAdopt(std::move(macro), name);
    }
if (skk::gbr::looksLikeGbrByExtension(ext)) {
        skk::skc::Macro macro;
        skk::gbr::Replay info;
        std::string reason;
        if (!skk::gbr::importFile(path, macro, &info, reason)) {
            skkbot2::log::error("[GBR] import failed: {}", reason);
            return false;
        }
        return foreignAdopt(std::move(macro), name);
    }
    if (ext == ".ast") {
        skk::skc::Macro macro;
        skk::ast::Replay info;
        std::string reason;
        if (!skk::ast::importFile(path, macro, &info, reason)) {
            skkbot2::log::error("[AST] import failed: {}", reason);
            return false;
        }
        if (!info.caution.empty()) {
            Notification::create(
                info.caution, NotificationIcon::Warning, NOTIFICATION_LONG_TIME
            )->show();
        }
        return foreignAdopt(std::move(macro), name);
    }
    skk::skc::Macro macro;
    std::string reason;
    if (!skk::slc::importFile(path, macro, nullptr, reason)) {
        skkbot2::log::error("[SLC] import failed: {}", reason);
        return false;
    }
    return foreignAdopt(std::move(macro), name);
}

enum class MacroLoadResult { Failed = 0, Loaded = 1, StartedAsync = 2 };

inline MacroLoadResult loadMacroIntoMemory(std::string const& name,
                               std::string const& forcedExt = {}) {
    auto* engine = ReplayEngine::get();

    if (name.empty()) {
        return MacroLoadResult::Failed;
    }

    if (engine && engine->engineMode != MODE_DISABLED) {
        return MacroLoadResult::Failed;
    }

    auto startAstImportAsync = [&](std::filesystem::path importPath, std::string importName) -> MacroLoadResult {
        auto& guiSet = skkbot2::gui::get();
        guiSet.macroBotType = Gui::MacroBotType::SKC;
        Mod::get()->setSavedValue("gui_macro_bot_type", static_cast<int>(guiSet.macroBotType));

        Notification::create(fmt::format("Importing AST: {}...", importName), NotificationIcon::Info)->show();

        skk::skc::Macro macro;
        skk::ast::Replay info;
        std::string reason;
        const bool ok = skk::ast::importFile(importPath, macro, &info, reason);
        if (!ok) {
            skkbot2::log::error("[AST] import failed: {}", reason);
            Notification::create(fmt::format("Failed to load AST: {}", importName), NotificationIcon::Error)->show();
            return MacroLoadResult::Failed;
        }
        auto* engine = ReplayEngine::get();
        if (engine && engine->engineMode != MODE_DISABLED) {
            skkbot2::log::warn("[AST] import finished but engine is active; skipping adopt for '{}'", importName);
            Notification::create(fmt::format("AST imported but engine is active: {}", importName), NotificationIcon::Warning)->show();
            return MacroLoadResult::Failed;
        }
        auto& gui = skkbot2::gui::get();
        if (!gui.lockDelta || gui.realTime) {
            gui.lockDelta = true;
            gui.realTime = false;
            Mod::get()->setSavedValue("gui_timing_lock_delta", true);
            Mod::get()->setSavedValue("gui_timing_real_time", false);
            dropCarry();
            skkbot2::log::info("skkBot2: foreign import -> Timing Mode LOCK DELTA (auto)");
        }
        if (auto* engine2 = ReplayEngine::get()) {
            const bool macroPhysics21 = macro.physics21 || macro.header.physics21;
            macro.physics21 = macroPhysics21;
            macro.header.physics21 = macroPhysics21;
            if (engine2->physics21 != macroPhysics21) {
                engine2->physics21 = macroPhysics21;
                Mod::get()->setSavedValue("gui_21_physics", macroPhysics21);
                if (auto* pl = PlayLayer::get()) skkbot2::physics21::syncState(pl);
            }
            skkbot2::log::info("skkBot2: foreign import -> 2.1 Physics {} (from macro)",
                               macroPhysics21 ? "enabled" : "disabled");
        }
        if (!skk::skc::Bot::get().adopt(std::move(macro), importName, 0, {})) {
            Notification::create(fmt::format("Failed to adopt AST: {}", importName), NotificationIcon::Error)->show();
            return MacroLoadResult::Failed;
        }
        if (!info.caution.empty()) {
            Notification::create(info.caution, NotificationIcon::Warning, NOTIFICATION_LONG_TIME)->show();
        }
        Notification::create(fmt::format("Macro loaded: {}", importName), NotificationIcon::Success)->show();
        gui.refreshMacroList();
        return MacroLoadResult::Loaded;
    };

    std::string baseName = name;
    std::string effectiveExt = forcedExt;
    auto dotPos = baseName.find_last_of('.');
    if (dotPos != std::string::npos && dotPos > 0) {
        std::string candExt = baseName.substr(dotPos);
        std::transform(candExt.begin(), candExt.end(), candExt.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (candExt == ".skk" || candExt == ".skc" || candExt == ".gdr2" || candExt == ".slc" ||
            candExt == ".nhm" || candExt == ".xe" || candExt == ".ttrl" ||
            candExt == ".echo" || candExt == ".ast" || candExt == ".gbr" || candExt == ".brrr") {
            if (effectiveExt.empty()) effectiveExt = candExt;
            baseName = baseName.substr(0, dotPos);
        }
    }

    namespace fs = std::filesystem;
    auto dir = skkbot2::paths::replays();
    auto fileSkc = dir / skk::stringToPath(baseName + ".skc");
    auto fileSkk = dir / skk::stringToPath(baseName + ".skk");

    auto fileGdr2 = dir / skk::stringToPath(baseName + ".gdr2");
    auto fileSlc = dir / skk::stringToPath(baseName + ".slc");
    auto fileGbr = dir / skk::stringToPath(baseName + ".brrr");
    auto fileGbrPlain = dir / skk::stringToPath(baseName + ".gbr");
    auto fileNhm = dir / skk::stringToPath(baseName + ".nhm");
    auto fileXe = dir / skk::stringToPath(baseName + ".xe");
    auto fileTtrl = dir / skk::stringToPath(baseName + ".ttrl");
    auto fileEcho = dir / skk::stringToPath(baseName + ".echo");
    auto fileAst = dir / skk::stringToPath(baseName + ".ast");

    auto& gui = skkbot2::gui::get();
    bool preferSkc = (gui.macroBotType == Gui::MacroBotType::SKC);

    if (!effectiveExt.empty()) {
        const bool isForeign = effectiveExt == ".gdr2" || effectiveExt == ".slc" ||
                               effectiveExt == ".nhm" || effectiveExt == ".xe" ||
                               effectiveExt == ".ttrl" ||
                               effectiveExt == ".echo" ||
                               effectiveExt == ".ast" ||
                               skk::gbr::looksLikeGbrByExtension(effectiveExt);
        if (effectiveExt == ".skc" || isForeign) {
            gui.macroBotType = Gui::MacroBotType::SKC;
            Mod::get()->setSavedValue("gui_macro_bot_type", static_cast<int>(gui.macroBotType));
            if (isForeign) {
                if (effectiveExt == ".ast") {
                    return startAstImportAsync(dir / skk::stringToPath(baseName + effectiveExt), baseName);
                }
                return importForeignMacroIntoSkc(effectiveExt, dir / skk::stringToPath(baseName + effectiveExt), baseName)
                    ? MacroLoadResult::Loaded : MacroLoadResult::Failed;
            }
            return skk::skc::Bot::get().load(dir / skk::stringToPath(baseName + ".skc"))
                ? MacroLoadResult::Loaded : MacroLoadResult::Failed;
        }
        std::unique_ptr<SkMacro> exact(SkMacro::loadFromPath(dir / skk::stringToPath(baseName + ".skk")));
        if (!exact) return MacroLoadResult::Failed;
        gui.macroBotType = Gui::MacroBotType::SKK;
        Mod::get()->setSavedValue("gui_macro_bot_type", static_cast<int>(gui.macroBotType));
        delete engine->activeSk;
        engine->activeSk = exact.release();
        ++engine->macroGeneration;
        engine->skMode = true;
        engine->selectedAccuracyMode = engine->activeSk->accuracyMode;
        engine->enableCBSForLoadedMacroIfNeeded();
        const double exactTps = engine->activeSk->framerate > 0.0 ? engine->activeSk->framerate
                                                                 : engine->tickRate;
        engine->storedRestorePoints.clear();
        engine->practiceFixQueue =
            skk::bridge::wireToBundles(engine->activeSk->practiceFixCheckpoints, exactTps);
        return MacroLoadResult::Loaded;
    }

    if (preferSkc && fs::exists(fileSkc)) {
        return skk::skc::Bot::get().load(fileSkc) ? MacroLoadResult::Loaded : MacroLoadResult::Failed;
    }
    for (const auto& pair : {std::pair{fileGdr2, ".gdr2"}, std::pair{fileSlc, ".slc"}, std::pair{fileGbrPlain, ".gbr"}, std::pair{fileGbr, ".brrr"}, std::pair{fileNhm, ".nhm"}, std::pair{fileXe, ".xe"}, std::pair{fileTtrl, ".ttrl"},
                       std::pair{fileEcho, ".echo"},
                       std::pair{fileAst, ".ast"}}) {
        if (fs::exists(pair.first)) {
            gui.macroBotType = Gui::MacroBotType::SKC;
            Mod::get()->setSavedValue("gui_macro_bot_type",
                                      static_cast<int>(gui.macroBotType));
            if (pair.second == std::string(".ast")) {
                return startAstImportAsync(pair.first, name);
            }
            return importForeignMacroIntoSkc(pair.second, pair.first, name)
                ? MacroLoadResult::Loaded : MacroLoadResult::Failed;
        }
    }
    if (!preferSkc && fs::exists(fileSkk)) {
        std::unique_ptr<SkMacro> macro(SkMacro::loadFromPath(fileSkk));
        if (!macro) return MacroLoadResult::Failed;
        delete engine->activeSk;
        engine->activeSk = macro.release();
        ++engine->macroGeneration;
        engine->skMode = true;
        engine->selectedAccuracyMode = engine->activeSk->accuracyMode;
        engine->enableCBSForLoadedMacroIfNeeded();
        double safeTps = engine->activeSk->framerate > 0.0 ? engine->activeSk->framerate : engine->tickRate;
        engine->storedRestorePoints.clear();
        engine->practiceFixQueue = skk::bridge::wireToBundles(engine->activeSk->practiceFixCheckpoints, safeTps);
        skkbot2::log::info("P1 load(GUI): macro loaded practiceFixCheckpoints={} queueSize={}",
                           engine->activeSk->practiceFixCheckpoints.size(),
                           engine->practiceFixQueue.size());
        return MacroLoadResult::Loaded;
    }

    if (fs::exists(fileSkc)) {
        gui.macroBotType = Gui::MacroBotType::SKC;
        Mod::get()->setSavedValue("gui_macro_bot_type", static_cast<int>(gui.macroBotType));
        return skk::skc::Bot::get().load(fileSkc) ? MacroLoadResult::Loaded : MacroLoadResult::Failed;
    }
    if (fs::exists(fileSkk)) {
        gui.macroBotType = Gui::MacroBotType::SKK;
        Mod::get()->setSavedValue("gui_macro_bot_type", static_cast<int>(gui.macroBotType));
        std::unique_ptr<SkMacro> macro(SkMacro::loadFromPath(fileSkk));
        if (!macro) return MacroLoadResult::Failed;
        delete engine->activeSk;
        engine->activeSk = macro.release();
        ++engine->macroGeneration;
        engine->skMode = true;
        engine->selectedAccuracyMode = engine->activeSk->accuracyMode;
        engine->enableCBSForLoadedMacroIfNeeded();
        double safeTps = engine->activeSk->framerate > 0.0 ? engine->activeSk->framerate : engine->tickRate;
        engine->storedRestorePoints.clear();
        engine->practiceFixQueue = skk::bridge::wireToBundles(engine->activeSk->practiceFixCheckpoints, safeTps);
        skkbot2::log::info("P1 load(GUI): macro loaded practiceFixCheckpoints={} queueSize={}",
                           engine->activeSk->practiceFixCheckpoints.size(),
                           engine->practiceFixQueue.size());
        return MacroLoadResult::Loaded;
    }

    return MacroLoadResult::Failed;
}

inline void armPlayback(std::string const& name) {
    auto& gui = skkbot2::gui::get();
    if (gui.macroBotType == Gui::MacroBotType::SKC) {
        auto& bot = skk::skc::Bot::get();

        skkbot2::log::info("[SKC] PLAY: checkpoint 0 (armPlayback entry, "
                           "name='{}', bot state={})",
                           name, static_cast<int>(bot.getState()));
        skkbot2::Logger::get().flush();

        if (bot.isEnabled() || bot.isPlaybackArmed()) {
            bot.stop();
        }

        if (!name.empty() && bot.getMacroName() != name) {
            auto dir = skkbot2::paths::replays();
            if (!bot.load(dir / skk::stringToPath(name + ".skc"))) {
                const auto loadRes = loadMacroIntoMemory(name);
                if (loadRes == MacroLoadResult::Failed) {
                    skkbot2::log::error(
                        "[SKC] PLAY: cannot load any '{}.skc/.skk/.slc/... "
                        "from {}' - no such library entry",
                        name, skk::pathToUtf8(dir));
                } else if (loadRes == MacroLoadResult::StartedAsync) {
                    skkbot2::log::info(
                        "[SKC] PLAY: AST import started async for '{}' - press Play again after import finishes",
                        name);
                    return;
                }
            }
        } else if (name.empty()) {
            skkbot2::log::warn(
                "[SKC] PLAY: macro name is empty - pick a row in the "
                "library (or type a name) before playback");
            if (!bot.hasInputs()) {
                return;
            }
            skkbot2::log::info("[SKC] PLAY: empty name, replaying the macro "
                               "already in memory ({})",
                               bot.getMacroName());
        }
        skkbot2::log::info("[SKC] PLAY: checkpoint A2 (load done: {})",
                           bot.getMacroName());
        skkbot2::Logger::get().flush();
        skkbot2::log::info("[SKC] PLAY: checkpoint A (inputs={}, engine={})",
                           bot.getInputCount(),
                           [&] {
                               auto* e = ReplayEngine::get();
                               return e ? static_cast<int>(e->engineMode) : -1;
                           }());
        skkbot2::Logger::get().flush();
        if (!bot.hasInputs()) {
            skkbot2::log::error(
                "[SKC] PLAY refused: the bot holds no actions for '{}' "
                "(load failed or the import was refused - see the "
                "earlier [SLC]/[SKC] lines)",
                name);
            skkbot2::Logger::get().flush();
            return;
        }

        auto* engine = ReplayEngine::get();
        if (engine && engine->engineMode != MODE_DISABLED) {
            skkbot2::log::info("[SKC] PLAY: calling haltExecution() (mode={})",
                               static_cast<int>(engine->engineMode));
            skkbot2::Logger::get().flush();
            engine->haltExecution();
            skkbot2::log::info("[SKC] PLAY: haltExecution() returned");
            skkbot2::Logger::get().flush();
        } else {
            skkbot2::log::info("[SKC] PLAY: engineMode==MODE_DISABLED, skipping haltExecution()");
            skkbot2::Logger::get().flush();
        }
        skkbot2::log::info("[SKC] PLAY: checkpoint B (engine halted/cleared)");
        skkbot2::Logger::get().flush();
        skkbot2::log::info("[SKC] PLAY: checkpoint B2 (before setSessionMode)");
        skkbot2::Logger::get().flush();
        if (engine && engine->pendingAction != ReplayEngine::PendingAction::None) {
            skkbot2::log::info("[SKC] PLAY: clearing pendingAction (was={})",
                               static_cast<int>(engine->pendingAction));
            skkbot2::Logger::get().flush();
            engine->clearPendingAction();
        }

        skkbot2::Logger::get().setSessionMode(
            skkbot2::Logger::SessionMode::Playback
        );
        skkbot2::log::info("[SKC] PLAY: checkpoint C0 (after setSessionMode)");
        skkbot2::Logger::get().flush();
        skkbot2::log::info("[SKC] PLAY: checkpoint C (session mode set, mode={})",
                           gui.lockDelta ? "Lock Delta" : "Real Time");
        skkbot2::Logger::get().flush();

        auto* playLayer = PlayLayer::get();
        if (!playLayer) {
            skkbot2::log::info("[SKC] PLAY: checkpoint D (no PlayLayer -> arm)");
            skkbot2::Logger::get().flush();
            bot.armPlayback();
            return;
        }

        skk::skc::Bot::PlaybackStart start{};
        if (bot.startPlaybackIfReady(&start)) {
            skkbot2::log::info("[SKC] PLAY: checkpoint E (startPlaybackIfReady "
                               "true, firstActionFrame={})", start.firstActionFrame);
            skkbot2::Logger::get().flush();
            skkbot2::log::info("[SKC] PLAY started immediately: attempt is at "
                               "frame 0, macro begins at frame {}",
                               start.firstActionFrame);
            skkbot2::Logger::get().flush();
            return;
        }

        if (start.decision == skk::skc::Bot::StartDecision::MidAttempt) {
            bot.armPlayback();
            const std::string why = bot.describeStartBlock(start);
            skkbot2::log::warn("{}", why);
            skkbot2::Logger::get().error("{}", why);
            return;
        }

        if (start.decision == skk::skc::Bot::StartDecision::WrongMode) {
            const std::string why = bot.describeStartBlock(start);
            skkbot2::log::warn("{}", why);
            skkbot2::Logger::get().error("{}", why);
            return;
        }

        skkbot2::log::info("[SKC] PLAY: checkpoint F (immediate start path: "
                           "startPlayback + resetLevel)");
            skkbot2::Logger::get().flush();
        bot.startPlayback();
            skkbot2::log::info("[SKC] PLAY: after startPlayback()");
            skkbot2::Logger::get().flush();
        if (playLayer->m_levelSettings && playLayer->m_levelSettings->m_platformerMode) {
            playLayer->resetLevelFromStart();
        } else {
            playLayer->resetLevel();
        }
            skkbot2::log::info("[SKC] PLAY: after resetLevel()");
            skkbot2::Logger::get().flush();
        return;
    }

    auto& bot = skk::skc::Bot::get();
    if (bot.isEnabled() || bot.isPlaybackArmed() || bot.getPendingAction() != skk::skc::PendingAction::None) {
        bot.stop();
        bot.clearPendingAction();
    }

    auto* engine = ReplayEngine::get();

    if (!name.empty() && engine->getMacroName() != name) {
        if (!engine->loadMacroFromName(name)) {
            const std::string memName = engine->getMacroName();
            if (engine->hasMacroInputs() &&
                (engine->hasUnsavedActiveMacro() || memName.empty() ||
                 memName == name)) {
                skkbot2::log::info(
                    "[SKK] PLAY: '{}.skk' is not on disk yet - playing the "
                    "in-memory macro (name='{}')",
                    name, memName);
            } else {
                skkbot2::log::error(
                    "[SKK] PLAY: cannot load '{}.skk' from the replays "
                    "directory",
                    name);
                return;
            }
        }
    } else if (name.empty()) {
        skkbot2::log::warn(
            "[SKK] PLAY: macro name is empty - pick a row in the "
            "library (or type a name) before playback");
    }
    if (!engine->hasMacroInputs()) {
        skkbot2::log::error(
            "[SKK] PLAY refused: '{}' holds no actions (load failed or "
            "the macro carries no clicks)",
            name);
        return;
    }

    skkbot2::Logger::get().setSessionMode(
        skkbot2::Logger::SessionMode::Playback
    );

    if (!engine->requestExecutionStart()) {
        skkbot2::Logger::get().setSessionMode(
            skkbot2::Logger::SessionMode::None
        );
    }
}

inline bool startRender() {
    auto& renderer = skkbot2::render::Renderer::get();
    auto* engine = ReplayEngine::get();

    if (renderer.isRecording()) {
        return false;
    }
    auto& gui = skkbot2::gui::get();
    const bool skc = gui.macroBotType == Gui::MacroBotType::SKC;
    auto& skcBot = skk::skc::Bot::get();
    const bool skcRunning = skcBot.getState() == skk::skc::State::Playback ||
                            skcBot.isPlaybackArmed();

    if (!PlayLayer::get() || !PlayLayer::get()->m_level) {
        Notification::create("Enter a level first", NotificationIcon::Error)->show();
        return false;
    }
    const bool skkRunning = engine->engineMode == MODE_EXECUTE && engine->activeSk;
    if (!skkRunning && !skcRunning) {
        Notification::create(
            "Load a macro and press Play in the bot menu first",
            NotificationIcon::Error
        )->show();
        return false;
    }

    if (!renderer.begin(PlayLayer::get())) {
        Notification::create(
            fmt::format("Render start failed: {}", renderer.lastError()),
            NotificationIcon::Error
        )->show();
        return false;
    }
    if (skc) {
        Notification::create(
            "SKC: no death chain - restart from frame 0",
            NotificationIcon::Info, NOTIFICATION_LONG_TIME
        )->show();
    }
    return true;
}

inline void stopRender() {
    skkbot2::render::Renderer::get().stop();
}

inline ImVec2 centerPosFor(const ImVec2& size) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    return ImVec2(
        (display.x - size.x) * 0.5f,
        (display.y - size.y) * 0.5f
    );
}

inline double wallSecs() {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();
}

#ifdef GEODE_IS_WINDOWS

inline void openFolderFor(std::filesystem::path const& path) {
    const std::wstring wide = path.wstring();
    if (wide.empty()) return;

    std::wstring args;
    const DWORD attrs = GetFileAttributesW(wide.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        args = L"/select,\"" + wide + L"\"";
    } else {
        const std::size_t slash = wide.find_last_of(L"\\/");
        if (slash == std::wstring::npos) {
            return;
        }
        std::wstring parent = wide.substr(0, slash);
        args = L"\"" + parent + L"\"";
    }

    ShellExecuteW(
        nullptr,
        L"open",
        L"explorer.exe",
        args.c_str(),
        nullptr,
        SW_SHOW
    );
}

inline void openFolderFor(const char* path) {
    if (!path || !*path) return;
    openFolderFor(skk::stringToPath(path));
}

#else

inline void openFolderFor(std::filesystem::path const&) {}
inline void openFolderFor(const char*) {}

#endif

inline void openFolderInExplorer(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

#ifdef GEODE_IS_WINDOWS
    const std::wstring wide = dir.wstring();
    if (wide.empty()) return;
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + wide + L"\"").c_str(), nullptr, SW_SHOW);
#else
    (void)dir;
#endif
}

}
