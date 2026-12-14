#include "widgets/light_ct_logic.h"

#include <gtest/gtest.h>

#include <climits>

using lightct::Chip;
using lightct::ChipKind;

namespace
{

std::vector<std::string> texts(int min, int max)
{
    std::vector<std::string> out;
    for (const Chip& chip : lightct::chips(min, max))
        out.push_back(lightct::chipText(chip));
    return out;
}

}

TEST(LightCtChips, WideBoundsKeepTheThreePresets)
{
    EXPECT_EQ(texts(2200, 6500), (std::vector<std::string>{"Chaud 2700 K", "Neutre 4000 K", "Froid 6500 K"}));
    EXPECT_EQ(texts(2700, 6500), (std::vector<std::string>{"Chaud 2700 K", "Neutre 4000 K", "Froid 6500 K"}));
}

TEST(LightCtChips, OnlyTheOutOfBoundsPresetIsReplaced)
{
    EXPECT_EQ(texts(3000, 5000), (std::vector<std::string>{"Min 3000 K", "Neutre 4000 K", "Max 5000 K"}));
}

TEST(LightCtChips, TwoPresetsAboveTheMaxMergeIntoOneChip)
{
    EXPECT_EQ(texts(2200, 3500), (std::vector<std::string>{"Chaud 2700 K", "Max 3500 K"}));
}

TEST(LightCtChips, TwoPresetsBelowTheMinMergeIntoOneChip)
{
    EXPECT_EQ(texts(4500, 6500), (std::vector<std::string>{"Min 4500 K", "Froid 6500 K"}));
    EXPECT_EQ(texts(4500, 5000), (std::vector<std::string>{"Min 4500 K", "Max 5000 K"}));
}

TEST(LightCtChips, ABoundEqualToAPresetKeepsOnlyThePreset)
{
    EXPECT_EQ(texts(2000, 2700), (std::vector<std::string>{"Chaud 2700 K"}));
    EXPECT_EQ(texts(4000, 6000), (std::vector<std::string>{"Neutre 4000 K", "Max 6000 K"}));
    EXPECT_EQ(texts(2700, 4000), (std::vector<std::string>{"Chaud 2700 K", "Neutre 4000 K"}));
    EXPECT_EQ(texts(4000, 7000), (std::vector<std::string>{"Neutre 4000 K", "Froid 6500 K"}));
}

TEST(LightCtChips, ChipKindsAndValues)
{
    auto chips = lightct::chips(3000, 5000);
    ASSERT_EQ(chips.size(), 3u);
    EXPECT_EQ(chips[0], (Chip{ChipKind::Min, 3000}));
    EXPECT_EQ(chips[1], (Chip{ChipKind::Neutral, 4000}));
    EXPECT_EQ(chips[2], (Chip{ChipKind::Max, 5000}));
}

TEST(LightCtChips, AChipIsLitWithinOnePercentOfItsValue)
{
    Chip neutral{ChipKind::Neutral, 4000};
    EXPECT_TRUE(lightct::chipLit(neutral, 4000));
    EXPECT_TRUE(lightct::chipLit(neutral, 4040));
    EXPECT_TRUE(lightct::chipLit(neutral, 3960));
    EXPECT_FALSE(lightct::chipLit(neutral, 4041));
    EXPECT_FALSE(lightct::chipLit(neutral, 3959));
    EXPECT_FALSE(lightct::chipLit(neutral, 0));
    EXPECT_TRUE(lightct::chipLit(Chip{ChipKind::Max, 3500}, 3500));
    EXPECT_FALSE(lightct::chipLit(Chip{ChipKind::Max, 3500}, 3536));
}

TEST(LightCtChips, HugeValuesNeverLightAChip)
{
    EXPECT_FALSE(lightct::chipLit(Chip{ChipKind::Warm, 2700}, INT_MAX));
    EXPECT_FALSE(lightct::withinOnePercent(INT_MAX, 4500));
    EXPECT_FALSE(lightct::withinOnePercent(INT_MIN, 4500));
    EXPECT_TRUE(lightct::withinOnePercent(4545, 4500));
}

TEST(LightCtValues, ClampMidAndText)
{
    EXPECT_EQ(lightct::clampKelvin(2000, 2200, 6500), 2200);
    EXPECT_EQ(lightct::clampKelvin(7000, 2200, 6500), 6500);
    EXPECT_EQ(lightct::clampKelvin(3200, 2200, 6500), 3200);
    EXPECT_EQ(lightct::midKelvin(2200, 6500), 4350);
    EXPECT_EQ(lightct::kelvinText(3200), "3200 K");
}

TEST(LightCtValues, TintFollowsTheStopsAndClampsOutside)
{
    EXPECT_EQ(lightct::whiteTint(2200), 0xffb25eu);
    EXPECT_EQ(lightct::whiteTint(1000), 0xffb25eu);
    EXPECT_EQ(lightct::whiteTint(2700), 0xffc890u);
    EXPECT_EQ(lightct::whiteTint(4000), 0xfff0dcu);
    EXPECT_EQ(lightct::whiteTint(5500), 0xf4f6ffu);
    EXPECT_EQ(lightct::whiteTint(6500), 0xc3d8ffu);
    EXPECT_EQ(lightct::whiteTint(9000), 0xc3d8ffu);
    // Halfway between 5500 (f4f6ff) and 6500 (c3d8ff)
    EXPECT_EQ(lightct::whiteTint(6000), 0xdce7ffu);
}

TEST(LightCtTile, DimmerStatus)
{
    EXPECT_EQ(lightct::tileStatus({.on = true, .brightness = 70, .ct = 3200}), "70% · 3200 K");
    EXPECT_EQ(lightct::tileStatus({.on = true, .brightness = 70}), "70% · --");
    EXPECT_EQ(lightct::tileStatus({.on = false, .brightness = 0, .ct = 3200}), "Éteinte");
}

TEST(LightCtTile, RgbStatus)
{
    EXPECT_EQ(lightct::tileStatus({.on = true, .rgb = true, .ct = 3200, .colorMode = "temp"}), "3200 K");
    EXPECT_EQ(lightct::tileStatus({.on = true, .rgb = true, .ct = 3200, .colorMode = "color"}), "Couleur");
    EXPECT_EQ(lightct::tileStatus({.on = false, .rgb = true, .ct = 3200, .colorMode = "temp"}), "Éteinte");
}

// Matches the detail view, which shows the white controls until the light reports "color"
TEST(LightCtTile, RgbWithoutModeShowsTheTemperature)
{
    EXPECT_EQ(lightct::tileStatus({.on = true, .rgb = true, .ct = 3200}), "3200 K");
    EXPECT_EQ(lightct::tileStatus({.on = true, .rgb = true}), "--");
}

TEST(LightCtTile, RgbOnOff)
{
    EXPECT_FALSE(lightct::rgbIsOn("0"));
    EXPECT_FALSE(lightct::rgbIsOn(""));
    EXPECT_FALSE(lightct::rgbIsOn("false"));
    EXPECT_TRUE(lightct::rgbIsOn("#ff8800"));
    EXPECT_TRUE(lightct::rgbIsOn("true"));
}

TEST(LightCtColour, OnlyAColourSetInColourModeIsRemembered)
{
    EXPECT_TRUE(lightct::remembersColor("#ff8800", "color"));
    EXPECT_FALSE(lightct::remembersColor("#fff0dc", "temp"));
    EXPECT_FALSE(lightct::remembersColor("#fff0dc", ""));
    EXPECT_FALSE(lightct::remembersColor("#000000", "color"));
    EXPECT_FALSE(lightct::remembersColor("0", "color"));
}

TEST(LightCtColour, ColourToRestore)
{
    EXPECT_EQ(lightct::colorToRestore("#00ff00", "#fff0dc"), "#00ff00");
    EXPECT_EQ(lightct::colorToRestore("", "#fff0dc"), "#fff0dc");
    // An on lamp whose state reads as no colour still gets one
    EXPECT_EQ(lightct::colorToRestore("", "true"), "#ffffff");
}

// As web and mobile: Couleur on an off lamp sends black, so the lamp stays off
TEST(LightCtColour, ColourOnAnOffLampSendsBlack)
{
    EXPECT_EQ(lightct::colorToRestore("", "0"), "#000000");
    EXPECT_EQ(lightct::colorToRestore("", "false"), "#000000");
    EXPECT_EQ(lightct::colorToRestore("", "#000000"), "#000000");
    EXPECT_EQ(lightct::colorToRestore("#00ff00", "0"), "#000000");
}
