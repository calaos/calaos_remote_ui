#include "light_switch_widget.h"
#include "../theme.h"
#include "logging.h"
#include "../image_sequence_animator.h"
#include "images_generated.h"
#include "light_ct_logic.h"
#include <cstdlib>

static const char* TAG = "widget.light_switch";

LightSwitchWidget::LightSwitchWidget(lv_obj_t* parent,
                                   const CalaosProtocol::WidgetConfig& config,
                                   const GridLayoutInfo& gridInfo):
    CalaosWidget(parent, config, gridInfo),
    iconImage(nullptr),
    nameLabel(nullptr),
    lightAnimator(nullptr),
    updatingFromServer(false),
    wasOn(false)
{
    ESP_LOGI(TAG, "Creating light switch widget: %s", config.io_id.c_str());
    createUI();

    // Set initial visual state
    bool isOn = parseIsOn(currentState.state);
    updateVisualState(isOn);
    wasOn = isOn;
    updateStatus();
}

LightSwitchWidget::~LightSwitchWidget()
{
    ESP_LOGI(TAG, "Destroying light switch widget: %s", config.io_id.c_str());
    lv_async_call_cancel(closeCb, this);
    detail_.reset();
}

void LightSwitchWidget::createUI()
{
    // Container styling
    setBgColor(theme_color_widget_bg_off);
    setBorderColor(theme_color_widget_border_off);
    setRadius(20);
    setBorderWidth(2);
    setPadding(16, 16, 16, 16);

    // Make clickable
    lv_obj_add_flag(get(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(get(), clickEventCb, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(get(), clickEventCb, LV_EVENT_LONG_PRESSED, this);
    lv_obj_add_event_cb(get(), clickEventCb, LV_EVENT_CLICKED, this);

    // Icon (centered top-middle) - using animated image sequence
    iconImage = lv_image_create(get());
    lv_obj_align(iconImage, LV_ALIGN_TOP_MID, 0, 20);

    // Create animation configuration for light switch
    std::vector<const lv_image_dsc_t*> lightOnFrames = {
        &light_on_00, &light_on_01, &light_on_02, &light_on_03,
        &light_on_04, &light_on_05, &light_on_06, &light_on_07, &light_on_08
    };

    auto animConfig = ImageSequenceAnimator::createOneShot(
        lightOnFrames, nullptr, 40  // 40ms per frame, no static image
    );

    // Create the animator
    lightAnimator = std::make_unique<ImageSequenceAnimator>(
        iconImage, animConfig
    );

    // Set up completion callback
    lightAnimator->onComplete([this]() {
        ESP_LOGI(TAG, "Light animation completed");
    });

    // Name label (centered bottom)
    nameLabel = lv_label_create(get());

    lv_label_set_text(nameLabel, getDisplayName().c_str());
    lv_obj_set_style_text_font(nameLabel, &roboto_regular_24, 0);
    lv_obj_set_style_text_color(nameLabel, theme_color_blue, 0);
    lv_obj_set_style_text_align(nameLabel, LV_TEXT_ALIGN_CENTER, 0);

    // Enable text scrolling for long names
    lv_label_set_long_mode(nameLabel, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(nameLabel, LV_PCT(100));

    lv_obj_align(nameLabel, LV_ALIGN_BOTTOM_MID, 0, -10);

    // Between the icon and the name, only for a light with a colour temperature
    statusLabel = lv_label_create(get());
    lv_obj_set_style_text_font(statusLabel, &roboto_regular_22, 0);
    lv_obj_set_style_text_color(statusLabel, theme_color_muted, 0);
    lv_obj_set_style_text_align(statusLabel, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(statusLabel, LV_LABEL_LONG_DOT);
    lv_obj_set_width(statusLabel, LV_PCT(100));
    lv_obj_align(statusLabel, LV_ALIGN_BOTTOM_MID, 0,
                 -10 - lv_font_get_line_height(&roboto_regular_24) - 2);
    lv_obj_add_flag(statusLabel, LV_OBJ_FLAG_HIDDEN);
}

void LightSwitchWidget::updateVisualState(bool isOn)
{
    if (isOn)
    {
        // ON state: Blue background with opacity, animated icon
        setBgColor(theme_color_widget_bg_on);
        setBorderColor(theme_color_widget_border_on);

        // Only play animation when transitioning from OFF to ON
        if (!wasOn && lightAnimator)
            lightAnimator->play();
    }
    else
    {
        // OFF state: Dark gray background, static off icon
        setBgColor(theme_color_widget_bg_off);
        setBorderColor(theme_color_widget_border_off);

        // Stop animation and directly show light_off image
        if (lightAnimator)
            lightAnimator->stop();

        // Directly set the OFF image
        lv_image_set_src(iconImage, &light_off);
    }

    wasOn = isOn;
}

void LightSwitchWidget::clickEventCb(lv_event_t* e)
{
    LightSwitchWidget* widget = static_cast<LightSwitchWidget*>(lv_event_get_user_data(e));
    if (!widget)
        return;
    switch (lv_event_get_code(e))
    {
        case LV_EVENT_PRESSED:
            widget->longPressed_ = false;
            break;
        case LV_EVENT_LONG_PRESSED:
            // A light without colour temperature keeps toggling on any press
            if (widget->currentState.hasColorTemp())
            {
                widget->longPressed_ = true;
                widget->openDetail();
            }
            break;
        case LV_EVENT_CLICKED:
            if (!widget->longPressed_)
                widget->onClicked();
            widget->longPressed_ = false;
            break;
        default:
            break;
    }
}

void LightSwitchWidget::onClicked()
{
    if (updatingFromServer)
    {
        ESP_LOGW(TAG, "Ignoring click during server update");
        return;
    }

    // Toggle state using parseIsOn to handle both light and light_dimmer
    bool currentOn = parseIsOn(currentState.state);
    bool newState = !currentOn;

    ESP_LOGI(TAG, "Light switch clicked: %s -> %s",
            currentOn ? "ON" : "OFF", newState ? "ON" : "OFF");

    sendStateChange(newState ? "true" : "false");
}

void LightSwitchWidget::onStateUpdate(const CalaosProtocol::IoState& state)
{
    updatingFromServer = true;

    ESP_LOGI(TAG, "State update for %s: %s", config.io_id.c_str(), state.state.c_str());

    // Update current state
    currentState = state;

    // Update name label
    lv_label_set_text(nameLabel, getDisplayName(state).c_str());

    // Update visual state
    bool isOn = parseIsOn(state.state);
    updateVisualState(isOn);
    updateStatus();

    if (detail_)
    {
        detail_->setTitle(getDisplayName(state));
        detail_->update(state);
        if (!lastColor_.empty())
            detail_->rememberColor(lastColor_);
    }

    updatingFromServer = false;
}

void LightSwitchWidget::onCommandRefused()
{
    if (detail_)
        detail_->refused();
}

void LightSwitchWidget::updateStatus()
{
    if (currentState.gui_type == "light_rgb" && lightct::remembersColor(currentState.state, currentState.color_mode))
        lastColor_ = currentState.state;

    const bool ct = currentState.hasColorTemp();
    if (ct)
    {
        lightct::TileInput in;
        in.on = parseIsOn(currentState.state);
        in.rgb = currentState.gui_type == "light_rgb";
        in.brightness = currentState.gui_type == "light_dimmer" ? std::atoi(currentState.state.c_str()) : 100;
        in.ct = currentState.ct;
        in.colorMode = currentState.color_mode;
        const std::string text = lightct::tileStatus(in);
        if (text != lv_label_get_text(statusLabel))
            lv_label_set_text(statusLabel, text.c_str());
    }
    if (ct == lv_obj_has_flag(statusLabel, LV_OBJ_FLAG_HIDDEN))
    {
        if (ct)
            lv_obj_remove_flag(statusLabel, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(statusLabel, LV_OBJ_FLAG_HIDDEN);
    }
}

void LightSwitchWidget::openDetail()
{
    if (closing_)
        dropDetail();
    if (detail_)
        return;

    LightDetail::Host host;
    host.send = [this](const std::string& value)
    {
        return sendStateChange(value);
    };
    host.closed = [this]()
    {
        detailClosed();
    };

    detail_ = std::make_unique<LightDetail>(getDisplayName(), host);
    detail_->update(currentState);
    if (!lastColor_.empty())
        detail_->rememberColor(lastColor_);
}

LightSwitchWidget::ScheduleClose LightSwitchWidget::scheduleClose = lv_async_call;

void LightSwitchWidget::detailClosed()
{
    if (closing_)
        return;
    closing_ = true;
    // The back button is part of the view: it cannot be destroyed under its own click.
    // Unscheduled, the hidden view stays until the next long press drops it.
    if (scheduleClose(closeCb, this) != LV_RESULT_OK)
        ESP_LOGW(TAG, "Light detail of %s not freed until reopened", config.io_id.c_str());
}

void LightSwitchWidget::closeCb(void* self)
{
    static_cast<LightSwitchWidget*>(self)->dropDetail();
}

void LightSwitchWidget::dropDetail()
{
    lv_async_call_cancel(closeCb, this);
    detail_.reset();
    closing_ = false;
}

bool LightSwitchWidget::parseIsOn(const std::string& stateStr) const
{
    // Parse based on gui_type
    if (currentState.gui_type == "light_dimmer")
    {
        // light_dimmer: integer percentage (0-100), ON if > 0
        try
        {
            int value = std::stoi(stateStr);
            return value > 0;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    // light_rgb: "#RRGGBB" when lit, "0" or "false" when off
    if (currentState.gui_type == "light_rgb")
        return lightct::rgbIsOn(stateStr);

    // gui_type="light" or others: boolean "true"/"false"
    return (stateStr == "true");
}
