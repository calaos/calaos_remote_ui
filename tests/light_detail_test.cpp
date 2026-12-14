#include "support/climate_fixtures.h"
#include "theme.h"
#include "widgets/light_ct_logic.h"
#include "widgets/light_detail.h"
#include "widgets/slider/lv_slider_private.h"

using namespace climatefx;

struct LightDetailTestAccess
{
    static lv_obj_t* overlay(LightDetail& d) { return d.overlay_; }
    static lv_obj_t* back(LightDetail& d) { return d.back_; }
    static lv_obj_t* power(LightDetail& d) { return d.power_; }
    static lv_obj_t* brightness(LightDetail& d) { return d.brightnessView_.slider; }
    static lv_obj_t* temperature(LightDetail& d) { return d.temperatureView_.slider; }
    static lv_obj_t* skeleton(LightDetail& d) { return d.temperatureView_.skeleton; }
    static lv_obj_t* hatch(LightDetail& d) { return d.temperatureView_.hatch; }
    static lv_obj_t* modeRow(LightDetail& d) { return d.modeRow_; }
    static lv_obj_t* modeDot(LightDetail& d) { return d.modeDot_; }
    static lv_obj_t* colorButton(LightDetail& d) { return d.colorButton_; }
    static lv_obj_t* whiteButton(LightDetail& d) { return d.whiteButton_; }
    static std::vector<lv_obj_t*> chips(LightDetail& d)
    {
        std::vector<lv_obj_t*> out;
        for (const auto& c : d.chips_)
            out.push_back(c.button);
        return out;
    }
};

using Access = LightDetailTestAccess;

namespace
{

CalaosProtocol::IoState lamp(const std::string& state = "70", int ct = 3200, int min = 2200, int max = 6500)
{
    CalaosProtocol::IoState s;
    s.id = "light_ct";
    s.type = "WIODevice";
    s.gui_type = "light_dimmer";
    s.name = "Salon";
    s.state = state;
    s.ct = ct;
    s.ct_min = min;
    s.ct_max = max;
    return s;
}

CalaosProtocol::IoState rgbLamp(const std::string& state = "#ff8800", const std::string& mode = "color",
                                int ct = 3200)
{
    CalaosProtocol::IoState s = lamp(state, ct);
    s.id = "light_rgb_ct";
    s.gui_type = "light_rgb";
    s.name = "Cuisine";
    s.color_mode = mode;
    return s;
}

class LightDetailView: public ::testing::Test
{
protected:
    void SetUp() override { headless::resize(720, 720); }
    void TearDown() override { view_.reset(); }

    LightDetail& open(const CalaosProtocol::IoState& state = lamp())
    {
        view_ = std::make_unique<LightDetail>(state.name, LightDetail::Host{
            [this](const std::string& v)
            {
                sent_.push_back(v);
                return accept_;
            },
            [this]()
            {
                closed_ = true;
            }});
        view_->update(state);
        lv_obj_update_layout(lv_layer_top());
        return *view_;
    }

    bool text(const std::string& t) { return showsText(Access::overlay(*view_), t); }

    void drag(lv_obj_t* slider, int value)
    {
        lv_slider_set_value(slider, value, LV_ANIM_OFF);
        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, nullptr);
    }

    void release(lv_obj_t* slider, int value)
    {
        drag(slider, value);
        lv_obj_send_event(slider, LV_EVENT_RELEASED, nullptr);
    }

    static bool lit(lv_obj_t* button)
    {
        return lv_color_eq(lv_obj_get_style_border_color(button, LV_PART_MAIN), theme_color_blue);
    }

    std::unique_ptr<LightDetail> view_;
    std::vector<std::string> sent_;
    bool accept_ = true;
    bool closed_ = false;
};

struct Size
{
    int w;
    int h;
};

class LightDetailSizes: public LightDetailView, public ::testing::WithParamInterface<Size>
{
};

} // namespace

TEST_P(LightDetailSizes, FitsWithTargetsOfAtLeast44Pixels)
{
    headless::resize(GetParam().w, GetParam().h);
    LightDetail& d = open();
    lv_obj_t* overlay = Access::overlay(d);

    EXPECT_TRUE(text("Salon"));
    EXPECT_TRUE(text("Allumée"));
    EXPECT_TRUE(text("70%"));
    EXPECT_TRUE(text("3200 K"));
    EXPECT_TRUE(text("Lum."));
    EXPECT_TRUE(text("Temp."));
    EXPECT_TRUE(text("Chaud 2700 K"));
    EXPECT_TRUE(text("Neutre 4000 K"));
    EXPECT_TRUE(text("Froid 6500 K"));

    lv_area_t screen = {0, 0, GetParam().w - 1, GetParam().h - 1};
    for (const std::string& o : overflows(overlay, screen))
        ADD_FAILURE() << o;

    std::vector<lv_obj_t*> targets = Access::chips(d);
    targets.push_back(Access::back(d));
    targets.push_back(Access::power(d));
    targets.push_back(Access::brightness(d));
    targets.push_back(Access::temperature(d));
    for (lv_obj_t* t : targets)
    {
        EXPECT_GE(lv_obj_get_width(t), 44);
        EXPECT_GE(lv_obj_get_height(t), 44);
    }
    EXPECT_GE(lv_obj_get_height(Access::brightness(d)), 180);
    EXPECT_GE(lv_obj_get_height(Access::temperature(d)), 180);

    shootScreen("light_detail_" + std::to_string(GetParam().w) + "x" + std::to_string(GetParam().h));
}

INSTANTIATE_TEST_SUITE_P(Panels, LightDetailSizes,
                         ::testing::Values(Size{1280, 800}, Size{1280, 720}, Size{720, 720}),
                         [](const auto& info)
                         {
                             return std::to_string(info.param.w) + "x" + std::to_string(info.param.h);
                         });

class LightDetailRgbSizes: public LightDetailView, public ::testing::WithParamInterface<Size>
{
};

TEST_P(LightDetailRgbSizes, WhiteModeFitsUnderTheSwitch)
{
    headless::resize(GetParam().w, GetParam().h);
    LightDetail& d = open(rgbLamp("#ff8800", "temp"));

    EXPECT_TRUE(text("Couleur"));
    EXPECT_TRUE(text("Blanc"));
    EXPECT_TRUE(text("3200 K"));
    EXPECT_TRUE(text("Temp."));
    EXPECT_FALSE(text("Lum."));
    EXPECT_EQ(Access::brightness(d), nullptr);

    lv_area_t screen = {0, 0, GetParam().w - 1, GetParam().h - 1};
    for (const std::string& o : overflows(Access::overlay(d), screen))
        ADD_FAILURE() << o;
    for (lv_obj_t* t : {Access::colorButton(d), Access::whiteButton(d), Access::temperature(d)})
    {
        EXPECT_GE(lv_obj_get_width(t), 44);
        EXPECT_GE(lv_obj_get_height(t), 44);
    }
    EXPECT_GE(lv_obj_get_height(Access::temperature(d)), 150);

    const std::string size = std::to_string(GetParam().w) + "x" + std::to_string(GetParam().h);
    shootScreen("light_detail_rgb_white_" + size);

    view_->update(rgbLamp("#ff8800", "color"));
    lv_obj_update_layout(lv_layer_top());
    for (const std::string& o : overflows(Access::overlay(d), screen))
        ADD_FAILURE() << o;
    shootScreen("light_detail_rgb_color_" + size);
}

INSTANTIATE_TEST_SUITE_P(Panels, LightDetailRgbSizes,
                         ::testing::Values(Size{1280, 800}, Size{1280, 720}, Size{720, 720}),
                         [](const auto& info)
                         {
                             return std::to_string(info.param.w) + "x" + std::to_string(info.param.h);
                         });

class LightDetailStateSizes: public LightDetailView, public ::testing::WithParamInterface<Size>
{
protected:
    void show(const CalaosProtocol::IoState& state)
    {
        headless::resize(GetParam().w, GetParam().h);
        open(state);
        lv_area_t screen = {0, 0, GetParam().w - 1, GetParam().h - 1};
        for (const std::string& o : overflows(Access::overlay(*view_), screen))
            ADD_FAILURE() << o;
    }

    std::string size() const { return std::to_string(GetParam().w) + "x" + std::to_string(GetParam().h); }
};

TEST_P(LightDetailStateSizes, OffLampKeepsItsControls)
{
    show(lamp("0", 3200));
    EXPECT_TRUE(text("Éteinte"));
    EXPECT_TRUE(text("0%"));
    EXPECT_TRUE(text("3200 K"));
    shootScreen("light_detail_off_" + size());
}

TEST_P(LightDetailStateSizes, NarrowBoundsWithALitChip)
{
    show(lamp("70", 4000, 3000, 5000));
    ASSERT_EQ(Access::chips(*view_).size(), 3u);
    EXPECT_TRUE(text("Min 3000 K"));
    EXPECT_TRUE(text("Max 5000 K"));
    EXPECT_FALSE(lit(Access::chips(*view_)[0]));
    EXPECT_TRUE(lit(Access::chips(*view_)[1]));
    shootScreen("light_detail_narrow_" + size());
}

TEST_P(LightDetailStateSizes, OneMaxChipForTwoPresetsAbove)
{
    show(lamp("70", 3500, 2200, 3500));
    ASSERT_EQ(Access::chips(*view_).size(), 2u);
    EXPECT_TRUE(lit(Access::chips(*view_)[1]));
    shootScreen("light_detail_one_max_" + size());
}

TEST_P(LightDetailStateSizes, UnknownTemperatureShowsTheSkeleton)
{
    show(lamp("70", 0));
    EXPECT_TRUE(shown(Access::skeleton(*view_)));
    EXPECT_TRUE(shown(Access::hatch(*view_)));
    shootScreen("light_detail_unknown_" + size());
}

INSTANTIATE_TEST_SUITE_P(Panels, LightDetailStateSizes,
                         ::testing::Values(Size{1280, 800}, Size{1280, 720}, Size{720, 720}),
                         [](const auto& info)
                         {
                             return std::to_string(info.param.w) + "x" + std::to_string(info.param.h);
                         });

TEST_F(LightDetailView, ADimmerHasNoColourSwitch)
{
    LightDetail& d = open();
    EXPECT_FALSE(shown(Access::modeRow(d)));
    EXPECT_FALSE(text("Couleur"));
}

TEST_F(LightDetailView, TheSwitchFollowsTheServerMode)
{
    LightDetail& d = open(rgbLamp("#ff8800", "color"));
    EXPECT_TRUE(shown(Access::modeRow(d)));
    EXPECT_TRUE(lit(Access::colorButton(d)));
    EXPECT_FALSE(lit(Access::whiteButton(d)));
    EXPECT_EQ(Access::temperature(d), nullptr);
    EXPECT_TRUE(Access::chips(d).empty());
    // Colour mode: a disc of the current colour
    EXPECT_EQ(lv_obj_get_style_radius(Access::modeDot(d), LV_PART_MAIN), LV_RADIUS_CIRCLE);
    EXPECT_TRUE(lv_color_eq(lv_obj_get_style_bg_color(Access::modeDot(d), LV_PART_MAIN), lv_color_hex(0xff8800)));

    lv_obj_send_event(Access::whiteButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 3200");
    // Nothing moves before the echo
    EXPECT_TRUE(lit(Access::colorButton(d)));
    EXPECT_EQ(Access::temperature(d), nullptr);

    view_->update(rgbLamp("#ff8800", "temp"));
    EXPECT_FALSE(lit(Access::colorButton(d)));
    EXPECT_TRUE(lit(Access::whiteButton(d)));
    ASSERT_NE(Access::temperature(d), nullptr);
    EXPECT_EQ(Access::chips(d).size(), 3u);
    // White mode: a rounded square of the white tint
    EXPECT_EQ(lv_obj_get_style_radius(Access::modeDot(d), LV_PART_MAIN), 6);
    EXPECT_TRUE(lv_color_eq(lv_obj_get_style_bg_color(Access::modeDot(d), LV_PART_MAIN),
                            lv_color_hex(lightct::whiteTint(3200))));
}

TEST_F(LightDetailView, WhiteWithoutAKnownTemperatureAsksForTheMiddle)
{
    LightDetail& d = open(rgbLamp("#ff8800", "color", 0));
    lv_obj_send_event(Access::whiteButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 4350");
}

TEST_F(LightDetailView, ColourGoesBackToTheRememberedColour)
{
    LightDetail& d = open(rgbLamp("#fff0dc", "temp"));
    d.rememberColor("#00ff00");
    lv_obj_send_event(Access::colorButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "#00ff00");

    // The active segment sends nothing
    lv_obj_send_event(Access::whiteButton(d), LV_EVENT_CLICKED, nullptr);
    EXPECT_EQ(sent_.size(), 1u);
}

// The tile is the only memory: a colour seen by the detail alone is not remembered
TEST_F(LightDetailView, TheDetailRemembersNoColourByItself)
{
    LightDetail& d = open(rgbLamp("#00ff00", "color"));
    view_->update(rgbLamp("#ffe0c0", "temp"));
    lv_obj_send_event(Access::colorButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "#ffe0c0");
}

TEST_F(LightDetailView, WithoutARememberedColourColourSendsTheCurrentOne)
{
    LightDetail& d = open(rgbLamp("#fff0dc", "temp"));
    EXPECT_FALSE(lv_obj_has_state(Access::colorButton(d), LV_STATE_DISABLED));
    lv_obj_send_event(Access::colorButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "#fff0dc");
}

TEST_F(LightDetailView, ColourOnAnOffLampSendsBlack)
{
    LightDetail& d = open(rgbLamp("0", "temp"));
    EXPECT_TRUE(text("Éteinte"));
    EXPECT_FALSE(lv_obj_has_state(Access::colorButton(d), LV_STATE_DISABLED));
    d.rememberColor("#00ff00");
    lv_obj_send_event(Access::colorButton(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "#000000");
}

TEST_F(LightDetailView, TheKnobStaysInsideTheRailAtBothBounds)
{
    LightDetail& d = open();
    for (lv_obj_t* s : {Access::brightness(d), Access::temperature(d)})
    {
        const lv_area_t& rail = lv_obj_get_parent(s)->coords;
        for (int32_t v : {lv_slider_get_max_value(s), lv_slider_get_min_value(s)})
        {
            lv_slider_set_value(s, v, LV_ANIM_OFF);
            headless::render();
            const lv_area_t& knob = reinterpret_cast<lv_slider_t*>(s)->right_knob_area;
            EXPECT_GE(knob.y1, rail.y1) << v;
            EXPECT_LE(knob.y2, rail.y2) << v;
            if (s == Access::temperature(d))
                shootScreen(std::string("light_detail_knob_temp_") + (v == lv_slider_get_min_value(s) ? "min" : "max"));
        }
    }
}

TEST_F(LightDetailView, AnUnknownModeKeepsTheTemperatureControls)
{
    LightDetail& d = open(rgbLamp("#ff8800", ""));
    EXPECT_FALSE(lit(Access::colorButton(d)));
    EXPECT_FALSE(lit(Access::whiteButton(d)));
    EXPECT_NE(Access::temperature(d), nullptr);
}

TEST_F(LightDetailView, AnRgbLampIsOnWithAColour)
{
    open(rgbLamp("#ff8800", "temp"));
    EXPECT_TRUE(text("Allumée"));
    lv_obj_send_event(Access::power(*view_), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "false");
}

TEST_F(LightDetailView, ARefusalGivesTheSliderBackAtOnce)
{
    LightDetail& d = open();
    release(Access::temperature(d), 3500);
    EXPECT_TRUE(text("3500 K"));
    view_->refused();
    EXPECT_TRUE(text("3200 K"));
    EXPECT_EQ(lv_slider_get_value(Access::temperature(d)), 3200);
}

TEST_F(LightDetailView, AChipLightsWithinOnePercent)
{
    LightDetail& d = open(lamp("70", 4030));
    EXPECT_TRUE(lit(Access::chips(d)[1]));
    view_->update(lamp("70", 4050));
    EXPECT_FALSE(lit(Access::chips(d)[1]));
}

TEST_F(LightDetailView, TemperatureLeavesOnReleaseOnly)
{
    LightDetail& d = open();
    drag(Access::temperature(d), 3500);
    EXPECT_TRUE(sent_.empty());
    EXPECT_TRUE(text("3500 K"));

    lv_obj_send_event(Access::temperature(d), LV_EVENT_RELEASED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 3500");
}

TEST_F(LightDetailView, BrightnessLeavesOnRelease)
{
    LightDetail& d = open();
    release(Access::brightness(d), 40);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set 40");
}

TEST_F(LightDetailView, ABrightnessEchoRoundedByOneIsAccepted)
{
    LightDetail& d = open();
    release(Access::brightness(d), 40);
    view_->update(lamp("41"));
    EXPECT_TRUE(text("41%"));
    EXPECT_EQ(lv_slider_get_value(Access::brightness(d)), 41);

    release(Access::brightness(d), 60);
    view_->update(lamp("62"));
    EXPECT_TRUE(text("60%"));
}

TEST_F(LightDetailView, ReleasedSliderHoldsUntilTheEchoThenGivesWay)
{
    LightDetail& d = open();
    release(Access::temperature(d), 3500);
    view_->update(lamp());
    EXPECT_TRUE(text("3500 K"));

    headless::advance(LightDetail::kEchoTimeoutMs + 100);
    EXPECT_TRUE(text("3200 K"));
    EXPECT_EQ(lv_slider_get_value(Access::temperature(d)), 3200);
}

TEST_F(LightDetailView, AnEchoRoundedByMiredsIsAccepted)
{
    LightDetail& d = open();
    release(Access::temperature(d), 3500);
    view_->update(lamp("70", 3497));
    EXPECT_TRUE(text("3497 K"));
    headless::advance(LightDetail::kEchoTimeoutMs + 100);
    EXPECT_TRUE(text("3497 K"));
    EXPECT_EQ(lv_slider_get_value(Access::temperature(d)), 3497);
}

TEST_F(LightDetailView, UnsentReleaseGoesBackAtOnce)
{
    LightDetail& d = open();
    accept_ = false;
    release(Access::temperature(d), 3500);
    EXPECT_TRUE(text("3200 K"));
    EXPECT_EQ(lv_slider_get_value(Access::temperature(d)), 3200);
}

TEST_F(LightDetailView, ChipSendsAndLightsOnlyOnTheEcho)
{
    LightDetail& d = open();
    lv_obj_t* warm = Access::chips(d)[0];
    lv_obj_send_event(warm, LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 2700");
    EXPECT_FALSE(lit(warm));
    EXPECT_TRUE(text("3200 K"));

    view_->update(lamp("70", 2700));
    EXPECT_TRUE(lit(warm));
    EXPECT_TRUE(text("2700 K"));
}

TEST_F(LightDetailView, OutOfRangePresetsBecomeMinAndMax)
{
    LightDetail& d = open(lamp("70", 3200, 3000, 5000));
    EXPECT_TRUE(text("Min 3000 K"));
    EXPECT_TRUE(text("Neutre 4000 K"));
    EXPECT_TRUE(text("Max 5000 K"));
    EXPECT_FALSE(text("Chaud 2700 K"));

    lv_obj_send_event(Access::chips(d)[0], LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 3000");
}

TEST_F(LightDetailView, ANarrowRangeKeepsOneMinAndOneMax)
{
    LightDetail& d = open(lamp("70", 3000, 2200, 3500));
    EXPECT_EQ(Access::chips(d).size(), 2u);
    EXPECT_TRUE(text("Chaud 2700 K"));
    EXPECT_TRUE(text("Max 3500 K"));
}

TEST_F(LightDetailView, NewBoundsRebuildTheChips)
{
    LightDetail& d = open();
    view_->update(lamp("70", 3200, 3000, 5000));
    EXPECT_TRUE(text("Min 3000 K"));
    EXPECT_EQ(lv_slider_get_min_value(Access::temperature(d)), 3000);
}

TEST_F(LightDetailView, UnknownTemperatureShowsTheSkeletonAndKeepsChipsActive)
{
    LightDetail& d = open(lamp("70", 0));
    EXPECT_TRUE(shown(Access::skeleton(d)));
    EXPECT_TRUE(shown(Access::hatch(d)));
    EXPECT_FALSE(text("0 K"));

    lv_obj_send_event(Access::chips(d)[1], LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "set_ct 4000");

    view_->update(lamp("70", 4000));
    EXPECT_FALSE(shown(Access::skeleton(d)));
    EXPECT_FALSE(shown(Access::hatch(d)));
    EXPECT_TRUE(text("4000 K"));
}

TEST_F(LightDetailView, AnOffLampKeepsItsControls)
{
    LightDetail& d = open(lamp("0", 3200));
    EXPECT_TRUE(text("Éteinte"));
    EXPECT_TRUE(text("0%"));
    EXPECT_TRUE(text("3200 K"));

    release(Access::temperature(d), 4500);
    release(Access::brightness(d), 40);
    ASSERT_EQ(sent_.size(), 2u);
    EXPECT_EQ(sent_[0], "set_ct 4500");
    EXPECT_EQ(sent_[1], "set 40");
}

TEST_F(LightDetailView, PowerAsksTheOppositeAndWaitsForTheEcho)
{
    LightDetail& d = open();
    lv_obj_send_event(Access::power(d), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(sent_.size(), 1u);
    EXPECT_EQ(sent_[0], "false");
    EXPECT_TRUE(text("Allumée"));

    view_->update(lamp("0"));
    EXPECT_TRUE(text("Éteinte"));
    lv_obj_send_event(Access::power(d), LV_EVENT_CLICKED, nullptr);
    EXPECT_EQ(sent_.back(), "true");
}

TEST_F(LightDetailView, BackClosesTheView)
{
    LightDetail& d = open();
    lv_obj_send_event(Access::back(d), LV_EVENT_CLICKED, nullptr);
    EXPECT_TRUE(closed_);
    EXPECT_FALSE(shown(Access::overlay(d)));
    EXPECT_TRUE(sent_.empty());
}
