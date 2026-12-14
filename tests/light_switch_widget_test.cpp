#include "support/climate_fixtures.h"
#include "theme.h"
#include "widgets/light_switch_widget.h"

#include <algorithm>

using namespace climatefx;

struct LightSwitchWidgetTestAccess
{
    static LightDetail* detail(CalaosWidget& w) { return static_cast<LightSwitchWidget&>(w).detail_.get(); }
    static void scheduleCloseWith(LightSwitchWidget::ScheduleClose fn) { LightSwitchWidget::scheduleClose = fn; }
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

// Clicks the back button even once the view hid itself: a second click must be harmless
void back()
{
    lv_obj_t* title = nullptr;
    visit(lv_layer_top(), [&](lv_obj_t* o)
    {
        if (!title && lv_obj_check_type(o, &lv_label_class) && std::string(lv_label_get_text(o)) == "Salon")
            title = o;
    });
    ASSERT_NE(title, nullptr);
    // The back button opens the header, before the title
    lv_obj_t* button = lv_obj_get_child(lv_obj_get_parent(title), 0);
    lv_obj_send_event(button, LV_EVENT_CLICKED, nullptr);
}

lv_obj_t* colourButton()
{
    lv_obj_t* colour = nullptr;
    visit(lv_layer_top(), [&](lv_obj_t* o)
    {
        if (!colour && lv_obj_check_type(o, &lv_label_class) && std::string(lv_label_get_text(o)) == "Couleur")
            colour = lv_obj_get_parent(o);
    });
    return colour;
}

int scheduled = 0;

lv_result_t countClose(lv_async_cb_t cb, void* self)
{
    scheduled++;
    return lv_async_call(cb, self);
}

lv_result_t refuseClose(lv_async_cb_t, void*)
{
    scheduled++;
    return LV_RESULT_INVALID;
}

class LightTile: public ::testing::Test
{
protected:
    void SetUp() override
    {
        headless::resize(720, 720);
        scheduled = 0;
    }
    void TearDown() override { Access::scheduleCloseWith(lv_async_call); }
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

    back();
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

TEST_F(LightTile, TheDetailGoesBackToTheColourSeenBeforeWhite)
{
    lamp("lt_back", "#ff8800", 3200, "light_rgb", "color");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_back", 1, 1);
    // The server reports the switch to white as one io_changed: the white approximation and
    // the mode together
    receive(CalaosProtocol::MSG_EVENT,
            {{"type_str", "io_changed"},
             {"data", {{"id", "lt_back"}, {"state", "#fff0dc"}, {"color_temp", 3200}, {"color_mode", "temp"}}}});
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);

    lv_obj_t* colour = colourButton();
    ASSERT_NE(colour, nullptr);
    EXPECT_FALSE(lv_obj_has_state(colour, LV_STATE_DISABLED));
    lv_obj_send_event(colour, LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "#ff8800");
}

// Boot order: the page builds the tiles, then io_states (no mode yet), then io_color_temp
TEST_F(LightTile, AWhiteSeenBeforeTheModeIsNotRemembered)
{
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_boot", 1, 1);
    receive(CalaosProtocol::MSG_IO_STATES,
            {{"lt_boot", {{"state", "#fff0dc"}, {"gui_type", "light_rgb"}, {"name", "Salon"}}}});
    receive(CalaosProtocol::MSG_IO_COLOR_TEMP,
            {{"lt_boot", {{"color_temp", 3200}, {"color_temp_min", 2200}, {"color_temp_max", 6500},
                          {"color_mode", "temp"}}}});
    receive(CalaosProtocol::MSG_EVENT, {{"type_str", "io_changed"},
                                        {"data", {{"id", "lt_boot"}, {"state", "#ffe0c0"}, {"color_mode", "temp"}}}});
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    lv_obj_t* colour = colourButton();
    ASSERT_NE(colour, nullptr);
    lv_obj_send_event(colour, LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "#ffe0c0");
}

// Same boot order, lamp in colour mode: the mode arrives with io_color_temp, and only then is
// the colour remembered
TEST_F(LightTile, AColourSeenAtBootIsRememberedOnceTheModeArrives)
{
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_boot_rgb", 1, 1);
    receive(CalaosProtocol::MSG_IO_STATES,
            {{"lt_boot_rgb", {{"state", "#00ff00"}, {"gui_type", "light_rgb"}, {"name", "Salon"}}}});
    receive(CalaosProtocol::MSG_IO_COLOR_TEMP,
            {{"lt_boot_rgb", {{"color_temp", 3200}, {"color_temp_min", 2200}, {"color_temp_max", 6500},
                              {"color_mode", "color"}}}});
    receive(CalaosProtocol::MSG_EVENT,
            {{"type_str", "io_changed"},
             {"data", {{"id", "lt_boot_rgb"}, {"state", "#ffe0c0"}, {"color_temp", 3200}, {"color_mode", "temp"}}}});
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    lv_obj_t* colour = colourButton();
    ASSERT_NE(colour, nullptr);
    lv_obj_send_event(colour, LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "#00ff00");
}

TEST_F(LightTile, AnOpenDetailLearnsAColourSetMeanwhile)
{
    lamp("lt_live", "#fff0dc", 3200, "light_rgb", "temp");
    Outbox out;
    auto w = placeAs("LightSwitch", "lt_live", 1, 1);
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    receive(CalaosProtocol::MSG_EVENT, {{"type_str", "io_changed"},
                                        {"data", {{"id", "lt_live"}, {"state", "#00ff00"}, {"color_mode", "color"}}}});
    receive(CalaosProtocol::MSG_EVENT, {{"type_str", "io_changed"},
                                        {"data", {{"id", "lt_live"}, {"state", "#ffe0c0"}, {"color_mode", "temp"}}}});
    lv_obj_send_event(colourButton(), LV_EVENT_CLICKED, nullptr);
    ASSERT_EQ(out.sent.size(), 1u);
    EXPECT_EQ(out.command(0), "#00ff00");
}

TEST_F(LightTile, AWideRgbTileWithoutColourTemperatureSaysItIsOn)
{
    receive(CalaosProtocol::MSG_IO_STATES,
            {{"lt_wide_rgb_plain", {{"state", "#ff8800"}, {"gui_type", "light_rgb"}, {"name", "Salon"}}}});
    auto w = placeAs("LightSwitch", "lt_wide_rgb_plain", 2, 1);
    EXPECT_TRUE(showsText(w->get(), "Allumée"));
    receive(CalaosProtocol::MSG_IO_STATES,
            {{"lt_wide_rgb_plain", {{"state", "0"}, {"gui_type", "light_rgb"}, {"name", "Salon"}}}});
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

TEST_F(LightTile, AWideTileShowsTheSameStatus)
{
    lamp("lt_wide", "70");
    lamp("lt_wide_rgb", "#ff8800", 3200, "light_rgb", "color");
    auto w = placeAs("LightSwitch", "lt_wide", 2, 1);
    auto rgb = placeAs("LightSwitch", "lt_wide_rgb", 2, 1, kSquare, 0, 1);
    EXPECT_TRUE(showsText(w->get(), "70% · 3200 K"));
    EXPECT_TRUE(showsText(rgb->get(), "Couleur"));

    lamp("lt_wide", "0");
    EXPECT_TRUE(showsText(w->get(), "Éteinte"));
    lamp("lt_wide_rgb", "#ffffff", 4000, "light_rgb", "temp");
    EXPECT_TRUE(showsText(rgb->get(), "4000 K"));
    lamp("lt_wide_rgb", "0", 4000, "light_rgb", "temp");
    EXPECT_TRUE(showsText(rgb->get(), "Éteinte"));
}

TEST_F(LightTile, AWideTileWithoutColourTemperatureKeepsItsText)
{
    plainLamp("lt_wide_plain", "70");
    auto w = placeAs("LightSwitch", "lt_wide_plain", 2, 1);
    EXPECT_TRUE(showsText(w->get(), "70%"));
    plainLamp("lt_wide_plain", "0");
    EXPECT_TRUE(showsText(w->get(), "Éteinte"));
}

TEST_F(LightTile, WideTilesFitEveryPanel)
{
    const Screen screens[] = {{"720x720", 720, 720, kSquare}, {"800x480", 800, 480, kLandscape},
                              {"1280x800", 1280, 800, kTall}, {"1280x720", 1280, 720, {213, 240}}};
    lamp("lt_wfit", "70");
    lamp("lt_wfit_off", "0");
    lamp("lt_wfit_rgb", "#ff8800", 3200, "light_rgb", "color");
    for (const Screen& s : screens)
    {
        headless::resize(s.w, s.h);
        lv_obj_set_style_bg_color(headless::screen(), lv_color_make(0x17, 0x17, 0x17), 0);
        const int widest = std::min(4, s.w / s.cell.w);
        std::vector<std::unique_ptr<CalaosWidget>> tiles;
        for (int span = 2; span <= widest; span++)
        {
            const int row = span - 2;
            if (row >= s.h / s.cell.h)
                break;
            const char* id = row == 0 ? "lt_wfit" : row == 1 ? "lt_wfit_off" : "lt_wfit_rgb";
            tiles.push_back(placeAs("LightSwitch", id, span, 1, s.cell, 0, row));
        }
        ASSERT_FALSE(tiles.empty()) << s.name;
        for (auto& w : tiles)
        {
            lv_area_t cell;
            lv_obj_get_coords(w->get(), &cell);
            for (const std::string& o : overflows(w->get(), cell))
                ADD_FAILURE() << s.name << ": " << o;
        }
        EXPECT_TRUE(showsText(tiles[0]->get(), "70% · 3200 K")) << s.name;
        shootScreen(std::string("light_tile_wide_") + s.name);
    }
}

TEST_F(LightTile, WideUnknownTilesFitEveryPanel)
{
    const Screen screens[] = {{"720x720", 720, 720, kSquare}, {"800x480", 800, 480, kLandscape},
                              {"1280x800", 1280, 800, kTall}, {"1280x720", 1280, 720, {213, 240}}};
    lamp("lt_wunk", "70", 0);
    lamp("lt_wunk_rgb", "#ff8800", 0, "light_rgb", "");
    for (const Screen& s : screens)
    {
        headless::resize(s.w, s.h);
        lv_obj_set_style_bg_color(headless::screen(), lv_color_make(0x17, 0x17, 0x17), 0);
        auto unknown = placeAs("LightSwitch", "lt_wunk", 2, 1, s.cell, 0, 0);
        auto rgb = placeAs("LightSwitch", "lt_wunk_rgb", 2, 1, s.cell, 0, 1);
        for (CalaosWidget* w : {unknown.get(), rgb.get()})
        {
            lv_area_t cell;
            lv_obj_get_coords(w->get(), &cell);
            for (const std::string& o : overflows(w->get(), cell))
                ADD_FAILURE() << s.name << ": " << o;
        }
        EXPECT_TRUE(showsText(unknown->get(), "70% · --")) << s.name;
        EXPECT_TRUE(showsText(rgb->get(), "--")) << s.name;
        shootScreen(std::string("light_tile_wide_unknown_") + s.name);
    }
}

TEST_F(LightTile, BackTwiceClosesOnce)
{
    Access::scheduleCloseWith(countClose);
    lamp("lt_twice", "70");
    auto w = placeAs("LightSwitch", "lt_twice", 1, 1);
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    back();
    back();
    EXPECT_EQ(scheduled, 1);
    headless::advance(50);
    EXPECT_EQ(Access::detail(*w), nullptr);

    // A new view closes again
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    back();
    EXPECT_EQ(scheduled, 2);
    headless::advance(50);
    EXPECT_EQ(Access::detail(*w), nullptr);
}

TEST_F(LightTile, ACloseThatCannotBeScheduledStillLetsTheDetailReopen)
{
    Access::scheduleCloseWith(refuseClose);
    lamp("lt_oom", "70");
    auto w = placeAs("LightSwitch", "lt_oom", 1, 1);
    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    back();
    headless::advance(50);
    EXPECT_FALSE(showsText(lv_layer_top(), "3200 K"));

    longPress(*w);
    ASSERT_NE(Access::detail(*w), nullptr);
    EXPECT_TRUE(showsText(lv_layer_top(), "3200 K"));
    back();
    EXPECT_EQ(scheduled, 2);
}

TEST_F(LightTile, ReopeningBeforeThePendingCloseRunsShowsTheView)
{
    lamp("lt_quick", "70");
    auto w = placeAs("LightSwitch", "lt_quick", 1, 1);
    longPress(*w);
    back();
    longPress(*w);
    headless::advance(50);
    ASSERT_NE(Access::detail(*w), nullptr);
    EXPECT_TRUE(showsText(lv_layer_top(), "3200 K"));
}
