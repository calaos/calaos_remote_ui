#include <gtest/gtest.h>
#include "support/ws_harness.h"
#include "app_store.h"

using nlohmann::json;
using CalaosProtocol::MSG_CONFIG_UPDATE;
using CalaosProtocol::MSG_IO_COLOR_TEMP;
using CalaosProtocol::MSG_IO_STATES;

namespace
{
const IoStatesReceivedData* batchOf(const std::vector<AppEvent>& events)
{
    return firstData<IoStatesReceivedData>(events, AppEventType::IoStatesReceived);
}

CalaosProtocol::IoState stored(const std::string& id)
{
    return AppStore::getInstance().getStateCopy().ioStates.at(id);
}

json item(const std::string& id, const json& extra = json::object())
{
    json j = {{"id", id}, {"type", "light_dimmer"}, {"name", "Lampe"}};
    j.update(extra);
    return j;
}

std::vector<AppEvent> config(const json& items)
{
    return receive(MSG_CONFIG_UPDATE, {{"io_items", items}});
}
}

TEST(ColorTempProtocol, IoItemsCarryTheBounds)
{
    auto events = config(json::array({item("ct_items", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    auto* b = batchOf(events);
    ASSERT_NE(b, nullptr);
    const auto& io = b->ioStates.at("ct_items");
    EXPECT_EQ(io.ct_min, 2200);
    EXPECT_EQ(io.ct_max, 6500);
    EXPECT_TRUE(io.hasColorTemp());
    EXPECT_EQ(io.ct, 0);
    EXPECT_TRUE(stored("ct_items").hasColorTemp());
}

TEST(ColorTempProtocol, IoItemsWithoutBoundsMeanNoColorTemp)
{
    auto events = config(json::array({item("ct_old")}));
    const auto& io = batchOf(events)->ioStates.at("ct_old");
    EXPECT_FALSE(io.hasColorTemp());
    EXPECT_TRUE(io.ct_bounds_set);
    EXPECT_FALSE(stored("ct_old").hasColorTemp());
}

TEST(ColorTempProtocol, InvalidBoundsAreNoColorTemp)
{
    config(json::array({
        item("ct_inv1", {{"color_temp_min", 5000}, {"color_temp_max", 3000}}),
        item("ct_inv2", {{"color_temp_min", "abc"}, {"color_temp_max", 6500}}),
        item("ct_inv3", {{"color_temp_min", 2700}}),
        item("ct_inv4", {{"color_temp_min", 0}, {"color_temp_max", 6500}}),
    }));
    EXPECT_FALSE(stored("ct_inv1").hasColorTemp());
    EXPECT_FALSE(stored("ct_inv2").hasColorTemp());
    EXPECT_FALSE(stored("ct_inv3").hasColorTemp());
    EXPECT_FALSE(stored("ct_inv4").hasColorTemp());
}

TEST(ColorTempProtocol, ColorTempMessageAddsValueAndModeWithoutTouchingState)
{
    config(json::array({item("ct_msg", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    receive(MSG_IO_STATES, {{"ct_msg", {{"state", "70"}, {"visible", "false"}}}});

    auto events = receive(MSG_IO_COLOR_TEMP, {{"ct_msg", {{"color_temp", 3200}, {"color_temp_min", 2200},
                                                         {"color_temp_max", 6500}, {"color_mode", "temp"}}}});
    auto* b = batchOf(events);
    ASSERT_NE(b, nullptr);
    EXPECT_FALSE(b->replace);
    EXPECT_FALSE(b->ioStates.at("ct_msg").state_set);

    const auto io = stored("ct_msg");
    EXPECT_EQ(io.ct, 3200);
    EXPECT_EQ(io.color_mode, "temp");
    EXPECT_EQ(io.state, "70");
    EXPECT_FALSE(io.visible);
    EXPECT_EQ(io.name, "Lampe");
}

TEST(ColorTempProtocol, ColorTempMessageToleratesJunk)
{
    config(json::array({item("ct_junk", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    receive(MSG_IO_COLOR_TEMP, {{"ct_junk", {{"color_temp", 4000}, {"color_mode", "color"}}}});

    receive(MSG_IO_COLOR_TEMP, {{"ct_junk", {{"color_temp", "warm"}, {"color_mode", "hsv"},
                                             {"color_temp_min", 3000}}},
                                {"", {{"color_temp", 1}}},
                                {"ct_scalar", 5}});
    const auto io = stored("ct_junk");
    EXPECT_EQ(io.ct, 4000);
    EXPECT_EQ(io.color_mode, "color");
    EXPECT_EQ(io.ct_min, 2200);
    EXPECT_EQ(io.ct_max, 6500);


    auto events = receive(MSG_IO_COLOR_TEMP, json::array({1, 2}));
    EXPECT_EQ(batchOf(events), nullptr);
}

TEST(ColorTempProtocol, IoChangedCarriesColorTemp)
{
    config(json::array({item("ct_ev", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    auto events = receive(CalaosProtocol::MSG_EVENT,
                          {{"type_str", "io_changed"},
                           {"data", {{"id", "ct_ev"}, {"state", "40"}, {"color_temp", 2700}, {"color_mode", "temp"}}}});
    auto* d = firstData<IoStateReceivedData>(events, AppEventType::IoStateReceived);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(d->ioState.ct, 2700);
    EXPECT_FALSE(d->ioState.ct_bounds_set);

    const auto io = stored("ct_ev");
    EXPECT_EQ(io.state, "40");
    EXPECT_EQ(io.ct, 2700);
    EXPECT_TRUE(io.hasColorTemp());
}

TEST(ColorTempProtocol, IoChangedWithoutColorTempKeepsTheKnownValue)
{
    config(json::array({item("ct_keep", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    receive(MSG_IO_COLOR_TEMP, {{"ct_keep", {{"color_temp", 5000}, {"color_mode", "temp"}}}});
    receive(CalaosProtocol::MSG_EVENT, {{"type_str", "io_changed"}, {"data", {{"id", "ct_keep"}, {"state", "0"}}}});

    const auto io = stored("ct_keep");
    EXPECT_EQ(io.state, "0");
    EXPECT_EQ(io.ct, 5000);
    EXPECT_EQ(io.color_mode, "temp");
}

TEST(ColorTempProtocol, ConfigReloadWithoutBoundsDropsColorTemp)
{
    config(json::array({item("ct_drop", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    receive(MSG_IO_COLOR_TEMP, {{"ct_drop", {{"color_temp", 5000}, {"color_mode", "temp"}}}});
    config(json::array({item("ct_drop")}));

    const auto io = stored("ct_drop");
    EXPECT_FALSE(io.hasColorTemp());
    EXPECT_EQ(io.ct, 0);
    EXPECT_TRUE(io.color_mode.empty());
}

TEST(ColorTempProtocol, ConfigReloadKeepsTheKnownValue)
{
    config(json::array({item("ct_reload", {{"color_temp_min", 2200}, {"color_temp_max", 6500}})}));
    receive(MSG_IO_COLOR_TEMP, {{"ct_reload", {{"color_temp", 3500}}}});
    config(json::array({item("ct_reload", {{"color_temp_min", 2700}, {"color_temp_max", 6500}})}));

    const auto io = stored("ct_reload");
    EXPECT_EQ(io.ct_min, 2700);
    EXPECT_EQ(io.ct, 3500);
}

TEST(ColorTempProtocol, ImplausibleKelvinsAreIgnored)
{
    config(json::array({
        item("ct_huge", {{"color_temp_min", 2200}, {"color_temp_max", 2147483647}}),
        item("ct_low", {{"color_temp_min", 500}, {"color_temp_max", 6500}}),
        item("ct_wide", {{"color_temp_min", 1000}, {"color_temp_max", 20000}}),
    }));
    EXPECT_FALSE(stored("ct_huge").hasColorTemp());
    EXPECT_FALSE(stored("ct_low").hasColorTemp());
    EXPECT_TRUE(stored("ct_wide").hasColorTemp());

    receive(MSG_IO_COLOR_TEMP, {{"ct_wide", {{"color_temp", 3200}}}});
    receive(MSG_IO_COLOR_TEMP, {{"ct_wide", {{"color_temp", 2000000000}, {"color_temp_min", 2700},
                                             {"color_temp_max", 2000000000}}}});
    receive(MSG_IO_COLOR_TEMP, {{"ct_wide", {{"color_temp", 999}}}});
    const auto io = stored("ct_wide");
    EXPECT_EQ(io.ct, 3200);
    EXPECT_EQ(io.ct_min, 1000);
    EXPECT_EQ(io.ct_max, 20000);
}
