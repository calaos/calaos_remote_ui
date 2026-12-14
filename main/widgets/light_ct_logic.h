#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Colour temperature of a light: presets, texts and tints, without LVGL.
namespace lightct
{

inline constexpr int kWarm = 2700;
inline constexpr int kNeutral = 4000;
inline constexpr int kCold = 6500;

enum class ChipKind
{
    Warm,
    Neutral,
    Cold,
    Min,
    Max
};

struct Chip
{
    ChipKind kind;
    int kelvin;

    bool operator==(const Chip&) const = default;
};

// The presets, each one out of [min, max] replaced by the bound it passes;
// chips of the same kelvin become one, a preset winning over a bound.
std::vector<Chip> chips(int min, int max);
// "Chaud 2700 K", "Min 3000 K"
std::string chipText(const Chip& chip);
// Lit within 1 % of the chip, so a device rounding to its own steps still lights it
bool chipLit(const Chip& chip, int ct);
// |value - ref| <= 1 % of ref
bool withinOnePercent(int value, int ref);

int clampKelvin(int kelvin, int min, int max);
int midKelvin(int min, int max);
// "3200 K"
std::string kelvinText(int kelvin);
// The colour of white light at this temperature, 0xRRGGBB
uint32_t whiteTint(int kelvin);

struct TileInput
{
    bool on = false;
    bool rgb = false;
    int brightness = 0;     // dimmer only
    int ct = 0;             // 0: not known yet
    std::string colorMode;  // rgb only
};

// The status line of a light tile: "70% · 3200 K", "Éteinte"
std::string tileStatus(const TileInput& in);

// RGB lights: "0" (or "false") is off, "#RRGGBB" is on
bool rgbIsOn(const std::string& state);
// "#RRGGBB" to 0xRRGGBB; false for anything else
bool parseColor(const std::string& state, uint32_t* rgb);
// Only a colour set in colour mode is worth going back to: in white mode, or before
// the mode is known, the state is the device's approximation of the white.
bool remembersColor(const std::string& state, const std::string& colorMode);
// What the Couleur button sends. Off lamp: black, so it switches mode and stays off (as web
// and mobile). On lamp: the remembered colour, else the current one, else white.
std::string colorToRestore(const std::string& remembered, const std::string& state);

}
