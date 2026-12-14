#pragma once

#include "../calaos_protocol.h"
#include "../lvgl_timer.h"
#include "light_ct_logic.h"
#include "lvgl.h"
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

/**
 * Full-screen view of a light with a colour temperature, opened by a long press on
 * its tile: brightness and temperature sliders, the presets, On/Off, and for an RGB
 * light the Couleur/Blanc switch. UI thread only, like every LVGL call.
 *
 * Nothing changes on a tap alone: a sent value shows only once the server echoes
 * it, except a released slider that holds its position until the echo or a timeout.
 */
class LightDetail
{
public:
    struct Host
    {
        // A set_state value ("true", "set 40", "set_ct 3200"); false: it could not leave
        std::function<bool(const std::string&)> send;
        // The user closed the view. It must not be destroyed from inside this call.
        std::function<void()> closed;
    };

    // A sent value not echoed by then gives way to the server's
    static constexpr uint32_t kEchoTimeoutMs = 4000;

    LightDetail(const std::string& title, Host host);
    ~LightDetail();

    void update(const CalaosProtocol::IoState& state);
    void setTitle(const std::string& title);
    // The colour the Couleur button goes back to, kept by the tile across openings
    void rememberColor(const std::string& color);
    void refused();

private:
    enum class Op
    {
        Back,
        Power,
        Chip,
        Color,
        White
    };

    struct Binding
    {
        LightDetail* view;
        Op op;
        int value;
    };

    struct ChipView
    {
        lightct::Chip chip;
        lv_obj_t* button;
    };

    struct SliderView
    {
        lv_obj_t* slider = nullptr;
        lv_obj_t* value = nullptr;
        lv_obj_t* skeleton = nullptr;
        lv_obj_t* hatch = nullptr;
    };

    void buildHeader();
    void buildModeSwitch();
    void buildBody();
    void buildColorNote(lv_obj_t* parent);
    void buildChips(lv_obj_t* parent);
    SliderView slider(lv_obj_t* parent, const char* name, int min, int max, bool temperature);
    void hatch(SliderView& view, int height);
    lv_obj_t* addControl(std::deque<Binding>& bindings, lv_obj_t* obj, Op op, int value = 0);
    std::string structureKey() const;
    int sliderHeight() const;
    bool whiteBody() const;

    void refresh();
    void refreshMode();
    void refreshTemperature();
    void refreshBrightness();

    static void eventCb(lv_event_t* e);
    static void sliderCb(lv_event_t* e);
    void handle(Op op, int value);
    void sliderMoved(lv_obj_t* slider, bool released);
    int shownBrightness() const;
    int shownTemperature() const;
    bool send(const std::string& value);
    void awaitEcho();

    Host host_;
    std::string title_;
    int width_ = 0;
    int height_ = 0;

    bool dimmer_ = false;
    bool rgb_ = false;
    bool on_ = false;
    int brightness_ = 0;
    int ct_ = 0;
    int ctMin_ = 0;
    int ctMax_ = 0;
    // RGB only: the server's "color"/"temp", its state and the colour to go back to
    std::string mode_;
    std::string color_;
    std::string lastColor_;

    // A released slider's value, until the server echoes it
    int pendingCt_ = 0;
    int pendingBrightness_ = -1;
    std::unique_ptr<LvglTimer> echoTimer_;

    std::deque<Binding> headBindings_;
    std::deque<Binding> bindings_;
    std::string builtKey_;
    lv_obj_t* overlay_ = nullptr;
    lv_obj_t* column_ = nullptr;
    lv_obj_t* body_ = nullptr;
    lv_obj_t* back_ = nullptr;
    lv_obj_t* titleLabel_ = nullptr;
    lv_obj_t* power_ = nullptr;
    lv_obj_t* powerLabel_ = nullptr;
    lv_obj_t* modeRow_ = nullptr;
    lv_obj_t* modeDot_ = nullptr;
    lv_obj_t* colorButton_ = nullptr;
    lv_obj_t* whiteButton_ = nullptr;
    lv_obj_t* dragged_ = nullptr;
    SliderView brightnessView_;
    SliderView temperatureView_;
    std::vector<ChipView> chips_;

    friend struct LightDetailTestAccess;
};
