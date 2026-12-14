#pragma once

#include "../calaos_widget.h"
#include "../calaos_protocol.h"
#include "light_detail.h"
#include "lvgl.h"
#include <memory>

// Forward declaration
class ImageSequenceAnimator;

/**
 * @brief Light switch widget (1x1 grid size)
 *
 * Custom design:
 * - ON/OFF icon (bulb or power symbol)
 * - IO name at bottom
 * - Rectangle with border radius 10px, border theme_color_blue
 * - Click changes background color
 * - A light with a colour temperature also shows "70% · 3200 K" and opens
 *   LightDetail on a long press
 */
class LightSwitchWidget : public CalaosWidget
{
public:
    LightSwitchWidget(lv_obj_t* parent,
                     const CalaosProtocol::WidgetConfig& config,
                     const GridLayoutInfo& gridInfo);

    ~LightSwitchWidget() override;

protected:
    /**
     * @brief Update UI when IO state changes
     */
    void onStateUpdate(const CalaosProtocol::IoState& state) override;
    void onCommandRefused() override;

private:
    /**
     * @brief Create UI elements
     */
    void createUI();

    /**
     * @brief Parse state string to determine if light is ON
     * Handles both boolean ("true"/"false") and numeric (0-100) values
     * @param stateStr State string from server
     * @return true if light should be ON
     */
    bool parseIsOn(const std::string& stateStr) const;

    /**
     * @brief Update visual state (colors, icon)
     * @param isOn true if light is ON
     */
    void updateVisualState(bool isOn);

    /**
     * @brief LVGL click event callback
     */
    static void clickEventCb(lv_event_t* e);

    /**
     * @brief Handle click event
     */
    void onClicked();

    void updateStatus();
    void openDetail();
    void detailClosed();
    static void closeCb(void* self);
    void dropDetail();

    using ScheduleClose = lv_result_t (*)(lv_async_cb_t, void*);
    // lv_async_call, replaced in tests to fail as it does when out of memory
    static ScheduleClose scheduleClose;

    // UI elements
    lv_obj_t* iconImage;    // Animated icon image
    lv_obj_t* nameLabel;    // IO name
    lv_obj_t* statusLabel = nullptr;
    std::unique_ptr<LightDetail> detail_;
    // The view hid itself and waits to be destroyed
    bool closing_ = false;
    // Last colour set in colour mode; the detail gets it from here only
    std::string lastColor_;
    // The release that ends a long press must not toggle the light as well
    bool longPressed_ = false;
    std::unique_ptr<ImageSequenceAnimator> lightAnimator;

    bool updatingFromServer = false;  // Prevent feedback loop
    bool wasOn = false;               // Track previous ON state for animation

    friend struct LightSwitchWidgetTestAccess;
};
