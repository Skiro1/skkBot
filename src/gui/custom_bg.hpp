#pragma once

#include <imgui.h>
#include <filesystem>
#include <string>
#include <vector>

namespace skkbot2::gui::custom_bg {

enum class FitMode {
    Fill = 0,
    Fit,
    Stretch,
    Center,
    Tile
};

enum class AlignMode {
    Center = 0,
    Top,
    Bottom,
    Left,
    Right,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight
};

void init();
void shutdown();
void reloadIfNeeded();

void draw(ImDrawList* draw, ImVec2 min, ImVec2 max, float alphaMul = 1.0f, float rounding = 0.0f);

void setSelectedName(std::string const& name);
std::string const& selectedName();

void setFitMode(FitMode mode);
FitMode fitMode();
char const* fitModeLabel(FitMode mode);
FitMode fitModeFromString(std::string const& s);
std::string fitModeToString(FitMode mode);

void setAlignMode(AlignMode mode);
AlignMode alignMode();
char const* alignModeLabel(AlignMode mode);
AlignMode alignModeFromString(std::string const& s);
std::string alignModeToString(AlignMode mode);

void setRotationDeg(float deg);
float rotationDeg();

std::vector<std::string> listImages();
std::filesystem::path imagesDir();

bool hasImage();

}
