#include "light_ct_logic.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace lightct
{

namespace
{

struct Stop
{
    int kelvin;
    uint32_t rgb;
};

constexpr std::array<Stop, 5> kTintStops = {{
    {2200, 0xffb25e},
    {2700, 0xffc890},
    {4000, 0xfff0dc},
    {5500, 0xf4f6ff},
    {6500, 0xc3d8ff},
}};

uint32_t mix(uint32_t a, uint32_t b, int num, int den)
{
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8)
    {
        int ca = static_cast<int>((a >> shift) & 0xff);
        int cb = static_cast<int>((b >> shift) & 0xff);
        int c = ca + (cb - ca) * num / den;
        out |= static_cast<uint32_t>(c) << shift;
    }
    return out;
}

}

std::vector<Chip> chips(int min, int max)
{
    std::vector<Chip> out;
    const std::array<Chip, 3> presets = {{
        {ChipKind::Warm, kWarm},
        {ChipKind::Neutral, kNeutral},
        {ChipKind::Cold, kCold},
    }};
    for (const Chip& preset : presets)
    {
        Chip chip = preset;
        if (preset.kelvin < min)
            chip = {ChipKind::Min, min};
        else if (preset.kelvin > max)
            chip = {ChipKind::Max, max};
        if (!out.empty() && out.back().kelvin == chip.kelvin)
        {
            // A bound equal to a preset shows the preset, never both
            if (chip.kind == ChipKind::Min || chip.kind == ChipKind::Max)
                continue;
            out.back() = chip;
            continue;
        }
        out.push_back(chip);
    }
    return out;
}

std::string chipText(const Chip& chip)
{
    const char* word = "";
    switch (chip.kind)
    {
        case ChipKind::Warm: word = "Chaud"; break;
        case ChipKind::Neutral: word = "Neutre"; break;
        case ChipKind::Cold: word = "Froid"; break;
        case ChipKind::Min: word = "Min"; break;
        case ChipKind::Max: word = "Max"; break;
    }
    return std::string(word) + " " + kelvinText(chip.kelvin);
}

bool chipLit(const Chip& chip, int ct)
{
    return ct > 0 && withinOnePercent(ct, chip.kelvin);
}

bool withinOnePercent(int value, int ref)
{
    return std::llabs(static_cast<int64_t>(value) - ref) * 100 <= static_cast<int64_t>(ref);
}

int clampKelvin(int kelvin, int min, int max)
{
    if (max < min)
        return kelvin;
    return std::clamp(kelvin, min, max);
}

int midKelvin(int min, int max)
{
    return min + (max - min) / 2;
}

std::string kelvinText(int kelvin)
{
    return std::to_string(kelvin) + " K";
}

uint32_t whiteTint(int kelvin)
{
    if (kelvin <= kTintStops.front().kelvin)
        return kTintStops.front().rgb;
    for (size_t i = 1; i < kTintStops.size(); ++i)
    {
        const Stop& lo = kTintStops[i - 1];
        const Stop& hi = kTintStops[i];
        if (kelvin <= hi.kelvin)
            return mix(lo.rgb, hi.rgb, kelvin - lo.kelvin, hi.kelvin - lo.kelvin);
    }
    return kTintStops.back().rgb;
}

std::string tileStatus(const TileInput& in)
{
    if (!in.on)
        return "Éteinte";
    // "--" rather than an em dash: the generated fonts have no U+2014
    std::string ct = in.ct > 0 ? kelvinText(in.ct) : "--";
    if (in.rgb)
        return in.colorMode == "color" ? "Couleur" : ct;
    return std::to_string(in.brightness) + "% · " + ct;
}

bool rgbIsOn(const std::string& state)
{
    return !state.empty() && state != "0" && state != "false";
}

bool parseColor(const std::string& state, uint32_t* rgb)
{
    if (state.size() != 7 || state[0] != '#')
        return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(state.c_str() + 1, &end, 16);
    if (end != state.c_str() + state.size())
        return false;
    *rgb = static_cast<uint32_t>(v);
    return true;
}

bool remembersColor(const std::string& state, const std::string& colorMode)
{
    uint32_t rgb = 0;
    return colorMode == "color" && parseColor(state, &rgb) && rgb != 0;
}

std::string colorToRestore(const std::string& remembered, const std::string& state)
{
    uint32_t rgb = 0;
    const bool parsed = parseColor(state, &rgb);
    if (!rgbIsOn(state) || (parsed && rgb == 0))
        return "#000000";
    if (!remembered.empty())
        return remembered;
    if (parsed)
        return state;
    return "#ffffff";
}

}
