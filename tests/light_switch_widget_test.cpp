#include "support/climate_fixtures.h"
#include "theme.h"
#include "widgets/light_switch_widget.h"

using namespace climatefx;

struct LightSwitchWidgetTestAccess
{
    static LightDetail* detail(CalaosWidget& w) { return static_cast<LightSwitchWidget&>(w).detail_.get(); }
};

using Access = LightSwitchWidgetTestAccess;

namespace
{

void lamp(const std::string& id, const std::string& state, int ct = 3200, const std::string& guiType = "light_dimmer",
          const std::string& mode = "temp")
{
    receive(CalaosProtocol::MSG_IO_STATES, {{id, {{"state", state}, {"gui_type", guiType}, {"name", "Salon"}}}});
    receive(CalaosProtocol::MSG_IO_COLOR_TEMP,
            {{id, {{"color_temp", ct}, {"color_temp_min", 2200}, {"color_temp_max", 6500}, {"color_mode", mode}}}});
}

void plainLamp(const std::string& id, const std::string& state)
{
    receive(CalaosProtocol::MSG_IO_STATES, {{id, {{"state", state}, {"gui_type", "light_dimmer"}, {"name", "Salon"}}}});
}

void tap(CalaosWidget& w)
{
    lv_obj_send_event(w.get(), LV_EVENT_PRESSED, nullptr);
    lv_obj_send_event(w.get(), LV_EVENT_CLICKED, nullptr);
}

void longPress(CalaosWidget& w)
{
    lv_obj_send_event(w.get(), LV_EVENT_PRESSED, nullptr);
    lv_obj_send_event(w.get(), LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_send_event(w.get(), LV_EVENT_CLICKED, nullptr);
}

class LightTile: public ::testing::Test
{
protected:
    void SetUp() override { headless::resize(720, 720); }
};

struct Screen
{
    const char* name;
    int w, h;
    Cell cell;
};

} // namespace

TEST_F(LightTile, ShowsBrightnessAndTemperature)
{
    lamp("lt_status", "70");
    auto w = placeAs("LightSwitch", "lt_status", 1, 1);
    EXPECT_TRUE(showsText(w->get(), "70% · 3200 K"));
    EXPECT_TRUE(showsText(w->get(), "Salon"));

    lamp("lt_status", "0");
    EXPECT_TRUE(showsText(w->get(), "Éteinte"));
    EXPECT_FALSE(showsText(w->get(), "70% · 3200 K"));
}

TEST_F(LightTile, ALightWithoutColourTemperatureKeepsItsTile)
{
    plainLamp("lt_plain", "70");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_plain", 1, 1);
    EXPECT_TRUE(labels(w->get(), "70% · 3200 K").empty());
    EXPECT_FALSE(showsText(w->get(), "Éteinte"));

    longPress(*w);
    EXPECT_EQ(Access::detail(*w), nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "false");
}

TEST_F(LightTile, ATapStillToggles)
{
    lamp("lt_tap", "70");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_tap", 1, 1);
    tap(*w);
    EXPECT_EQ(Access::detail(*w), nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "false");
}

TEST_F(LightTile, ALongPressOpensTheDetailWithoutToggling)
{
    lamp("lt_long", "70");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_long", 1, 1);
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    EXPECT_TRUE(out.sent.empty());
    EXPECT_TRUE(showsText(lv_layer_top(), "Salon"));
    EXPECT_TRUE(showsText(lv_layer_top(), "3200 K"));

    // A second long press does not stack another view
    LightDetail* first = Access::detail(*w);
    longPress(*w);
    EXPECT_EQ(Access::detail(*w), first);
    EXPECT_TRUE(out.sent.empty());
}

TEST_F(LightTile, TheDetailFollowsTheServerAndClosesOnBack)
{
    lamp("lt_follow", "70");
    auto w = placeAs("LightSwitch", "lt_follow", 1, 1);
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);

    lamp("lt_follow", "70", 5000);
    EXPECT_TRUE(showsText(lv_layer_top(), "5000 K"));
    EXPECT_TRUE(showsText(w->get(), "70% · 5000 K"));

    // The back button opens the header, before the title
    std::vector<lv_obj_t*> titles = labels(lv_layer_top(), "Salon");
    ASSERT_EQ(titles.size(), 1u);
    lv_obj_t* back = lv_obj_get_child(lv_obj_get_parent(titles[0]), 0);
    lv_obj_send_event(back, LV_EVENT_CLICKED, nullptr);
    headless::advance(50);
    EXPECT_EQ(Access::detail(*w), nullptr);
    EXPECT_FALSE(showsText(lv_layer_top(), "5000 K"));
}

TEST_F(LightTile, AnRgbLampWithAColourIsOn)
{
    lamp("lt_rgb", "#ff8800", 3200, "light_rgb", "color");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_rgb", 1, 1);
    EXPECT_TRUE(showsText(w->get(), "Couleur"));
    tap(*w);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "false");

    lamp("lt_rgb", "0", 3200, "light_rgb", "temp");
    EXPECT_TRUE(showsText(w->get(), "Éteinte"));
}

TEST_F(LightTile, FitsEveryPanel)
{
    const Screen screens[] = {{"720x720", 720, 720, kSquare}, {"800x480", 800, 480, kLandscape},
                              {"1280x800", 1280, 800, kTall}};
    lamp("lt_fit", "70");
    for (const Screen& s : screens)
    {
        headless::resize(s.w, s.h);
        lv_obj_set_style_bg_color(headless::screen(), lv_color_make(0x17, 0x17, 0x17), 0);
        auto w = placeAs("LightSwitch", "lt_fit", 1, 1, s.cell);
        lv_area_t cell;
        lv_obj_get_coords(w->get(), &cell);
        for (const std::string& o : overflows(w->get(), cell))
            ADD_FAILURE() << s.name << ": " << o;
        // The status sits between the icon and the name
        lv_obj_t* status = labels(w->get(), "70% · 3200 K").at(0);
        lv_obj_t* name = labels(w->get(), "Salon").at(0);
        lv_area_t a, b;
        lv_obj_get_coords(status, &a);
        lv_obj_get_coords(name, &b);
        EXPECT_LT(a.y2, b.y1) << s.name;
        shootScreen(std::string("light_tile_") + s.name);
    }
}

TEST_F(LightTile, OffAndUnknownFitEveryPanel)
{
    const Screen screens[] = {{"720x720", 720, 720, kSquare}, {"800x480", 800, 480, kLandscape},
                              {"1280x800", 1280, 800, kTall}};
    lamp("lt_off", "0");
    lamp("lt_unknown", "70", 0);
    for (const Screen& s : screens)
    {
        headless::resize(s.w, s.h);
        lv_obj_set_style_bg_color(headless::screen(), lv_color_make(0x17, 0x17, 0x17), 0);
        auto off = placeAs("LightSwitch", "lt_off", 1, 1, s.cell);
        auto unknown = placeAs("LightSwitch", "lt_unknown", 1, 1, s.cell, 1, 0);
        for (CalaosWidget* w : {off.get(), unknown.get()})
        {
            lv_area_t cell;
            lv_obj_get_coords(w->get(), &cell);
            for (const std::string& o : overflows(w->get(), cell))
                ADD_FAILURE() << s.name << ": " << o;
        }
        EXPECT_TRUE(showsText(off->get(), "Éteinte")) << s.name;
        EXPECT_TRUE(showsText(unknown->get(), "70% · --")) << s.name;
        shootScreen(std::string("light_tile_off_unknown_") + s.name);
    }
}
