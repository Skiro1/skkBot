#include "eclipse_compat.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/Loader.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace geode::prelude;

namespace skkbot2::eclipse_compat {

namespace {
std::chrono::steady_clock::time_point s_lastCheck{};
bool s_notified = false;

std::filesystem::path toStdPath(auto const& p) {
    return std::filesystem::u8path(p.string());
}

std::filesystem::path eclipseConfigPath() {
    auto* mod = Loader::get()->getLoadedMod("eclipse.eclipse-menu");
    if (!mod) return {};
    {
        auto p1 = toStdPath(mod->getConfigDir(false)) / "config.json";
        if (std::filesystem::exists(p1)) return p1;
    }
    {
        auto p2 = toStdPath(mod->getSaveDir()) / "config.json";
        if (std::filesystem::exists(p2)) return p2;
    }
    {
        auto p3 = toStdPath(dirs::getModsDir()) / "eclipse.eclipse-menu" / "config.json";
        if (std::filesystem::exists(p3)) return p3;
    }
    return {};
}

bool disableToggleInText(std::string& text) {
    const std::string key = "\"global.speedhack.toggle\"";
    auto pos = text.find(key);
    if (pos == std::string::npos) return false;
    auto colon = text.find(':', pos + key.size());
    if (colon == std::string::npos) return false;
    auto val = text.find_first_not_of(" \t\r\n", colon + 1);
    if (val == std::string::npos) return false;
    if (text.compare(val, 4, "true") == 0) {
        text.replace(val, 4, "false");
        return true;
    }
    return false;
}
}

void tickDisableSpeedhack() {
    auto* eclipse = Loader::get()->getLoadedMod("eclipse.eclipse-menu");
    if (!eclipse) return;

    auto now = std::chrono::steady_clock::now();
    if (s_lastCheck.time_since_epoch().count() != 0 &&
        now - s_lastCheck < std::chrono::milliseconds(1000)) {
        return;
    }
    s_lastCheck = now;

    auto path = eclipseConfigPath();
    if (path.empty()) return;

    std::string text;
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    if (!disableToggleInText(text)) return;

    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << text;
    }

    log::warn("[EclipseCompat] Eclipse Speedhack toggle выключен в config (несовместим со skkBot2)");
    if (!s_notified) {
        s_notified = true;
        Notification::create(
            "Eclipse Speedhack несовместим со skkBot2. Используй Speedhack skkBot2.",
            NotificationIcon::Warning, 4.f
        )->show();
    }
}

}
