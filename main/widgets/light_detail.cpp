#include "light_detail.h"
#include "../theme.h"
#include "climate_ui.h"
#include "logging.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

static const char* TAG = "widget.light.detail";

using namespace climate_ui;

namespace
{

// NotificationToast's full-screen background, as the Climate view
const lv_color_t kScreenBg = LV_COLOR_MAKE(0x14, 0x14, 0x14);

// Back, On/Off and the presets, in screen pixels: above the 44 px minimum
constexpr int kTarget = 52;
constexpr int kRailWidth = 44;
constexpr int kKnobBar = 6;
constexpr int kHatchStep = 14;
constexpr int kModeDot = 28;
// One stroke shared by every hatch line: lv_line keeps the pointer
const lv_point_precise_t kHatchStroke[2] = {{0, kRailWidth}, {kRailWidth, 0}};

const lv_font_t* const kValueFont = &roboto_regular_32;
const lv_font_t* const kNameFont = &roboto_regular_22;

// "70" for a dimmer, "true"/"false" for a plain light; no exceptions in new code
int parseBrightness(const CalaosProtocol::IoState& state, bool dimmer)
{
    if (!dimmer)
        return state.state == "true" ? 100 : 0;
    char* end = nullptr;
    const long v = std::strtol(state.state.c_str(), &end, 10);
    if (end == state.state.c_str())
        return 0;
    return static_cast<int>(std::clamp(v, 0L, 100L));
}

} // namespace

LightDetail::LightDetail(const std::string& title, Host host):
    host_(std::move(host)),
    title_(title)
{
    width_ = lv_display_get_horizontal_resolution(lv_display_get_default());
    height_ = lv_display_get_vertical_resolution(lv_display_get_default());

    echoTimer_ = std::make_unique<LvglTimer>([this]()
    {
        echoTimer_->pause();
        pendingCt_ = 0;
        pendingBrightness_ = -1;
        refresh();
    }, kEchoTimeoutMs);
    echoTimer_->pause();

    // Under the toast, the OTA screen and the screensaver, which must stay on top
    overlay_ = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay_);
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(overlay_, width_, height_);
    lv_obj_set_style_bg_color(overlay_, kScreenBg, 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_move_to_index(overlay_, 0);

    column_ = box(overlay_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(column_, width_, height_);
    lv_obj_set_style_pad_all(column_, width_ >= 1000 ? 32 : 20, 0);
    lv_obj_set_style_pad_row(column_, 24, 0);
    lv_obj_set_flex_align(column_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    buildHeader();
    buildModeSwitch();
    buildBody();
    refresh();
}

LightDetail::~LightDetail()
{
    if (overlay_)
        lv_obj_delete(overlay_);
}

void LightDetail::rememberColor(const std::string& color)
{
    uint32_t rgb = 0;
    if (!lightct::parseColor(color, &rgb))
        return;
    lastColor_ = color;
    refreshMode();
}

void LightDetail::setTitle(const std::string& title)
{
    title_ = title;
    setText(titleLabel_, title_);
}

void LightDetail::update(const CalaosProtocol::IoState& state)
{
    dimmer_ = state.gui_type == "light_dimmer";
    rgb_ = state.gui_type == "light_rgb";
    if (rgb_)
    {
        on_ = lightct::rgbIsOn(state.state);
        brightness_ = on_ ? 100 : 0;
        uint32_t rgb = 0;
        // In white mode the state is only the device's approximation of the white
        if (state.color_mode != "temp" && lightct::parseColor(state.state, &rgb))
            lastColor_ = state.state;
        mode_ = state.color_mode;
    }
    else
    {
        brightness_ = parseBrightness(state, dimmer_);
        on_ = brightness_ > 0;
        mode_.clear();
    }
    const bool ct = state.hasColorTemp();
    ctMin_ = ct ? state.ct_min : 0;
    ctMax_ = ct ? state.ct_max : 0;
    ct_ = ct ? state.ct : 0;

    if (pendingCt_ > 0 && ct_ > 0 && lightct::withinOnePercent(ct_, pendingCt_))
        pendingCt_ = 0;
    // A device that stores 0-255 echoes the percent sent off by one
    if (pendingBrightness_ >= 0 && std::abs(brightness_ - pendingBrightness_) <= 1)
        pendingBrightness_ = -1;
    if (pendingCt_ == 0 && pendingBrightness_ < 0)
        echoTimer_->pause();

    if (structureKey() != builtKey_)
        buildBody();
    refresh();
}

void LightDetail::refused()
{
    ESP_LOGW(TAG, "Command refused, back to the server state");
    echoTimer_->pause();
    pendingCt_ = 0;
    pendingBrightness_ = -1;
    refresh();
}

std::string LightDetail::structureKey() const
{
    std::string key = dimmer_ ? "d" : "";
    if (rgb_)
        key += whiteBody() ? "w" : "c";
    return key + std::to_string(ctMin_) + "-" + std::to_string(ctMax_);
}

// An RGB light whose mode is not known yet still gets its temperature controls
bool LightDetail::whiteBody() const
{
    return !rgb_ || mode_ != "color";
}

int LightDetail::sliderHeight() const
{
    const int margin = width_ >= 1000 ? 32 : 20;
    const int values = lv_font_get_line_height(kValueFont) + lv_font_get_line_height(kNameFont);
    const int room = height_ - 2 * margin - kTarget - 24 - values - 2 * 12;
    // 720x720 keeps the mockup's 180-240 px; the wide panels get longer rails
    return std::clamp(room, 180, width_ >= 1000 ? 360 : 240);
}

lv_obj_t* LightDetail::addControl(std::deque<Binding>& bindings, lv_obj_t* obj, Op op, int value)
{
    bindings.push_back({this, op, value});
    lv_obj_add_event_cb(obj, eventCb, LV_EVENT_CLICKED, &bindings.back());
    return obj;
}

void LightDetail::buildHeader()
{
    lv_obj_t* head = box(column_, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(head, LV_PCT(100));
    lv_obj_set_style_pad_column(head, 16, 0);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    back_ = stepButton(head, false, kTarget);
    lv_obj_clean(back_);
    lv_obj_center(chevronLeft(back_, theme_color_white));
    addControl(headBindings_, back_, Op::Back);

    titleLabel_ = label(head, &roboto_regular_32, theme_color_blue, title_.c_str());
    lv_obj_set_flex_grow(titleLabel_, 1);
    lv_label_set_long_mode(titleLabel_, LV_LABEL_LONG_DOT);

    power_ = choiceButton(head, kTarget);
    lv_obj_set_style_min_width(power_, 96, 0);
    powerLabel_ = label(power_, &roboto_regular_24, theme_color_white, "Off");
    addControl(headBindings_, power_, Op::Power);
}

void LightDetail::buildModeSwitch()
{
    modeRow_ = box(column_, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(modeRow_, LV_PCT(100));
    lv_obj_set_style_pad_column(modeRow_, 16, 0);
    lv_obj_set_flex_align(modeRow_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    modeDot_ = lv_obj_create(modeRow_);
    lv_obj_remove_style_all(modeDot_);
    lv_obj_remove_flag(modeDot_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(modeDot_, kModeDot, kModeDot);
    lv_obj_set_style_bg_opa(modeDot_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(modeDot_, theme_color_white, 0);

    colorButton_ = choiceButton(modeRow_, kTarget);
    lv_obj_set_style_min_width(colorButton_, 150, 0);
    label(colorButton_, &roboto_regular_24, theme_color_white, "Couleur");
    addControl(headBindings_, colorButton_, Op::Color);

    whiteButton_ = choiceButton(modeRow_, kTarget);
    lv_obj_set_style_min_width(whiteButton_, 150, 0);
    label(whiteButton_, &roboto_regular_24, theme_color_white, "Blanc");
    addControl(headBindings_, whiteButton_, Op::White);
}

void LightDetail::buildColorNote(lv_obj_t* parent)
{
    // remote_ui has no colour picker: the colour itself is set elsewhere
    lv_obj_t* note = label(parent, &roboto_regular_24, theme_color_muted,
                           "Couleur réglable depuis l'application ou l'interface web");
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

void LightDetail::buildBody()
{
    builtKey_ = structureKey();

    // The bindings go after the objects that point to them
    if (body_)
        lv_obj_delete(body_);
    bindings_.clear();
    chips_.clear();
    brightnessView_ = {};
    temperatureView_ = {};
    dragged_ = nullptr;

    body_ = box(column_, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(body_, LV_PCT(100));
    lv_obj_set_flex_grow(body_, 1);
    lv_obj_set_style_pad_column(body_, width_ >= 1000 ? 56 : 36, 0);

    if (!whiteBody())
    {
        buildColorNote(body_);
        return;
    }
    const bool ct = ctMax_ > ctMin_;
    if (dimmer_)
        brightnessView_ = slider(body_, "Lum.", 0, 100, false);
    if (ct)
    {
        temperatureView_ = slider(body_, "Temp.", ctMin_, ctMax_, true);
        buildChips(body_);
    }
}

LightDetail::SliderView LightDetail::slider(lv_obj_t* parent, const char* name, int min, int max,
                                            bool temperature)
{
    SliderView view;
    const int height = sliderHeight();

    lv_obj_t* group = box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(group, 12, 0);

    // Fixed height: the skeleton and the text take the same room
    lv_obj_t* head = box(group, LV_FLEX_FLOW_ROW);
    lv_obj_set_height(head, lv_font_get_line_height(kValueFont));
    view.value = label(head, kValueFont, theme_color_white);
    view.skeleton = lv_obj_create(head);
    lv_obj_remove_style_all(view.skeleton);
    lv_obj_remove_flag(view.skeleton, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(view.skeleton, 80, 14);
    lv_obj_set_style_radius(view.skeleton, 4, 0);
    lv_obj_set_style_bg_color(view.skeleton, theme_color_dim, 0);
    lv_obj_set_style_bg_opa(view.skeleton, LV_OPA_COVER, 0);
    lv_obj_add_flag(view.skeleton, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* rail = lv_obj_create(group);
    lv_obj_remove_style_all(rail);
    lv_obj_remove_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(rail, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(rail, kRailWidth, height);
    lv_obj_set_ext_click_area(rail, 12);

    lv_obj_t* s = lv_slider_create(rail);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, kRailWidth, height);
    lv_obj_set_ext_click_area(s, 12);
    lv_slider_set_range(s, min, max);
    lv_obj_set_style_radius(s, 12, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s, 12, LV_PART_INDICATOR);
    if (temperature)
    {
        // Cold at the top, warm at the bottom, as the tint chips
        lv_obj_set_style_bg_color(s, lv_color_hex(lightct::whiteTint(max)), LV_PART_MAIN);
        lv_obj_set_style_bg_grad_color(s, lv_color_hex(lightct::whiteTint(min)), LV_PART_MAIN);
        lv_obj_set_style_bg_grad_dir(s, LV_GRAD_DIR_VER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s, theme_color_black, LV_PART_KNOB);
    }
    else
    {
        lv_obj_set_style_bg_color(s, theme_color_widget_bg_off, LV_PART_MAIN);
        lv_obj_set_style_border_color(s, theme_color_widget_border_off, LV_PART_MAIN);
        lv_obj_set_style_border_width(s, 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s, theme_color_blue, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s, theme_color_white, LV_PART_KNOB);
    }
    // The knob is a rail-wide square: negative paddings flatten it to a bar
    const int flatten = -(kRailWidth - kKnobBar) / 2;
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(s, 3, LV_PART_KNOB);
    lv_obj_set_style_pad_top(s, flatten, LV_PART_KNOB);
    lv_obj_set_style_pad_bottom(s, flatten, LV_PART_KNOB);
    lv_obj_set_style_pad_left(s, 4, LV_PART_KNOB);
    lv_obj_set_style_pad_right(s, 4, LV_PART_KNOB);
    // The knob is centred on the end of the range: without this inset the rail clips its
    // outer half at both bounds
    lv_obj_set_style_pad_top(s, kKnobBar / 2, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s, kKnobBar / 2, LV_PART_MAIN);
    lv_obj_add_event_cb(s, sliderCb, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(s, sliderCb, LV_EVENT_RELEASED, this);
    lv_obj_add_event_cb(s, sliderCb, LV_EVENT_PRESS_LOST, this);
    view.slider = s;

    if (temperature)
        hatch(view, height);

    label(group, kNameFont, theme_color_muted, name);
    return view;
}

void LightDetail::hatch(SliderView& view, int height)
{
    // Not clickable, so a touch on the hatched rail still reaches the slider
    view.hatch = lv_obj_create(lv_obj_get_parent(view.slider));
    lv_obj_remove_style_all(view.hatch);
    lv_obj_remove_flag(view.hatch, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(view.hatch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(view.hatch, kRailWidth, height);
    lv_obj_set_style_radius(view.hatch, 12, 0);
    lv_obj_set_style_clip_corner(view.hatch, true, 0);
    lv_obj_set_style_bg_color(view.hatch, theme_color_widget_bg_off, 0);
    lv_obj_set_style_bg_opa(view.hatch, LV_OPA_50, 0);

    for (int y = 0; y < height + kRailWidth; y += kHatchStep)
    {
        lv_obj_t* line = lv_line_create(view.hatch);
        lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
        lv_line_set_points(line, kHatchStroke, 2);
        lv_obj_set_pos(line, 0, y - kRailWidth);
        lv_obj_set_style_line_width(line, 2, 0);
        lv_obj_set_style_line_color(line, theme_color_muted, 0);
        lv_obj_set_style_line_opa(line, LV_OPA_60, 0);
    }
    lv_obj_add_flag(view.hatch, LV_OBJ_FLAG_HIDDEN);
}

void LightDetail::buildChips(lv_obj_t* parent)
{
    lv_obj_t* list = box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 16, 0);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    for (const lightct::Chip& chip : lightct::chips(ctMin_, ctMax_))
    {
        lv_obj_t* button = choiceButton(list, kTarget);
        lv_obj_set_style_min_width(button, 220, 0);
        lv_obj_set_flex_align(button, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(button, 14, 0);

        lv_obj_t* dot = lv_obj_create(button);
        lv_obj_remove_style_all(dot);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(dot, 18, 18);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(lightct::whiteTint(chip.kelvin)), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);

        label(button, &roboto_regular_24, theme_color_white, lightct::chipText(chip).c_str());
        addControl(bindings_, button, Op::Chip, chip.kelvin);
        chips_.push_back({chip, button});
    }
}

void LightDetail::refresh()
{
    setText(powerLabel_, on_ ? "On" : "Off");
    setChoiceActive(power_, on_);
    refreshMode();
    refreshBrightness();
    refreshTemperature();
    // Lit by what the server says, not by what was just sent
    for (const ChipView& c : chips_)
        setChoiceActive(c.button, lightct::chipLit(c.chip, ct_));
}

void LightDetail::refreshMode()
{
    setVisible(modeRow_, rgb_);
    if (!rgb_)
        return;
    // The segment follows the server's mode, never the tap
    setChoiceActive(colorButton_, mode_ == "color");
    setChoiceActive(whiteButton_, mode_ == "temp");
    // Opened in white mode with no colour seen since boot: nothing to go back to
    setEnabled(colorButton_, mode_ == "color" || !lastColor_.empty());

    // The shape tells the mode apart, not only the colour
    uint32_t rgb = 0;
    if (mode_ == "color")
    {
        lv_obj_set_style_radius(modeDot_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(modeDot_, 2, 0);
        lv_obj_set_style_bg_color(modeDot_, lightct::parseColor(lastColor_, &rgb) ? lv_color_hex(rgb) : theme_color_dim,
                                  0);
    }
    else
    {
        lv_obj_set_style_radius(modeDot_, 6, 0);
        lv_obj_set_style_border_width(modeDot_, 0, 0);
        lv_obj_set_style_bg_color(modeDot_, ct_ > 0 ? lv_color_hex(lightct::whiteTint(ct_)) : theme_color_dim, 0);
    }
}

void LightDetail::refreshBrightness()
{
    lv_obj_t* s = brightnessView_.slider;
    if (!s)
        return;
    const int value = shownBrightness();
    char text[8];
    std::snprintf(text, sizeof(text), "%d%%", value);
    setText(brightnessView_.value, text);
    if (dragged_ != s)
        lv_slider_set_value(s, value, LV_ANIM_OFF);
}

void LightDetail::refreshTemperature()
{
    lv_obj_t* s = temperatureView_.slider;
    if (!s)
        return;
    const int kelvin = shownTemperature();
    const bool known = kelvin > 0;

    if (known)
        setText(temperatureView_.value, lightct::kelvinText(kelvin));
    setVisible(temperatureView_.value, known);
    setVisible(temperatureView_.skeleton, !known);
    setVisible(temperatureView_.hatch, !known);
    lv_obj_set_style_opa(s, known ? LV_OPA_COVER : LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_opa(s, known ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_KNOB);
    if (known && dragged_ != s)
        lv_slider_set_value(s, lightct::clampKelvin(kelvin, ctMin_, ctMax_), LV_ANIM_OFF);
}

int LightDetail::shownBrightness() const
{
    if (dragged_ && dragged_ == brightnessView_.slider)
        return lv_slider_get_value(dragged_);
    if (pendingBrightness_ >= 0)
        return pendingBrightness_;
    return on_ ? brightness_ : 0;
}

int LightDetail::shownTemperature() const
{
    if (dragged_ && dragged_ == temperatureView_.slider)
        return lv_slider_get_value(dragged_);
    if (pendingCt_ > 0)
        return pendingCt_;
    return ct_;
}

void LightDetail::eventCb(lv_event_t* e)
{
    auto* binding = static_cast<Binding*>(lv_event_get_user_data(e));
    if (!binding || !binding->view)
        return;
    const Binding copy = *binding;
    copy.view->handle(copy.op, copy.value);
}

void LightDetail::sliderCb(lv_event_t* e)
{
    auto* view = static_cast<LightDetail*>(lv_event_get_user_data(e));
    if (!view)
        return;
    const lv_event_code_t code = lv_event_get_code(e);
    view->sliderMoved(static_cast<lv_obj_t*>(lv_event_get_target(e)),
                      code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST);
}

void LightDetail::handle(Op op, int value)
{
    switch (op)
    {
        case Op::Back:
            lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
            if (host_.closed)
                host_.closed();
            return;
        // On, Off and the presets show nothing before the echo
        case Op::Power:
            send(on_ ? "false" : "true");
            return;
        case Op::Chip:
        {
            // The server lights an off lamp itself on set_ct
            char cmd[24];
            std::snprintf(cmd, sizeof(cmd), "set_ct %d", lightct::clampKelvin(value, ctMin_, ctMax_));
            send(cmd);
            return;
        }
        case Op::Color:
            if (mode_ == "color")
                return;
            if (lastColor_.empty())
            {
                ESP_LOGW(TAG, "No colour known to go back to");
                return;
            }
            send(lastColor_);
            return;
        case Op::White:
        {
            if (mode_ == "temp")
                return;
            const int kelvin = ct_ > 0 ? lightct::clampKelvin(ct_, ctMin_, ctMax_) : lightct::midKelvin(ctMin_, ctMax_);
            char cmd[24];
            std::snprintf(cmd, sizeof(cmd), "set_ct %d", kelvin);
            send(cmd);
            return;
        }
    }
}

void LightDetail::sliderMoved(lv_obj_t* s, bool released)
{
    const bool temperature = s == temperatureView_.slider;
    if (!released)
    {
        // Only the value text follows the finger; the command waits for the release
        dragged_ = s;
        if (temperature)
            refreshTemperature();
        else
            refreshBrightness();
        return;
    }

    dragged_ = nullptr;
    char cmd[24];
    if (temperature)
    {
        const int kelvin = lightct::clampKelvin(lv_slider_get_value(s), ctMin_, ctMax_);
        std::snprintf(cmd, sizeof(cmd), "set_ct %d", kelvin);
        pendingCt_ = send(cmd) ? kelvin : 0;
    }
    else
    {
        const int percent = std::clamp(static_cast<int>(lv_slider_get_value(s)), 0, 100);
        std::snprintf(cmd, sizeof(cmd), "set %d", percent);
        pendingBrightness_ = send(cmd) ? percent : -1;
    }
    if (pendingCt_ > 0 || pendingBrightness_ >= 0)
        awaitEcho();
    refresh();
}

bool LightDetail::send(const std::string& value)
{
    ESP_LOGI(TAG, "Sending %s", value.c_str());
    if (host_.send && host_.send(value))
        return true;
    ESP_LOGW(TAG, "Could not send %s", value.c_str());
    return false;
}

void LightDetail::awaitEcho()
{
    echoTimer_->reset();
    echoTimer_->resume();
}
