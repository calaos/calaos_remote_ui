#pragma once

// Tolerant readers for the server's JSON. The server is not consistent about types
// (flags as "true" or true, states as strings, numbers or booleans), and one
// mistyped field must cost that field, never the surrounding message.

#include "calaos_protocol.h"
#include <nlohmann/json.hpp>
#include <cerrno>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <optional>
#include <string>

namespace CalaosProtocol
{
namespace wire
{

inline const nlohmann::json* find(const nlohmann::json& obj, const char* key)
{
    if (!obj.is_object())
        return nullptr;
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &*it;
}

inline bool scalarToString(const nlohmann::json& v, std::string& out)
{
    if (v.is_string())
        out = v.get<std::string>();
    else if (v.is_boolean())
        out = v.get<bool>() ? "true" : "false";
    else if (v.is_number())
        out = v.dump();
    else
        return false;
    return true;
}

// Absent or non-scalar gives `def`.
inline std::string stringOr(const nlohmann::json& obj, const char* key, const std::string& def = "")
{
    std::string out;
    const nlohmann::json* v = find(obj, key);
    return (v && scalarToString(*v, out)) ? out : def;
}

// Identifiers are never coerced: a numeric id is a protocol error, not an id.
inline bool idField(const nlohmann::json& obj, const char* key, std::string& out)
{
    const nlohmann::json* v = find(obj, key);
    if (!v || !v->is_string())
        return false;
    if (v->get<std::string>().empty())
        return false;
    out = v->get<std::string>();
    return true;
}

// The server sends "true"/"false" strings; any other string is false.
inline bool flagOr(const nlohmann::json& obj, const char* key, bool def)
{
    const nlohmann::json* v = find(obj, key);
    if (!v)
        return def;
    if (v->is_boolean())
        return v->get<bool>();
    if (v->is_string())
        return v->get<std::string>() == "true";
    return def;
}

// Unlike flagOr, tells "absent or unusable" apart from false.
inline std::optional<bool> flagValue(const nlohmann::json& obj, const char* key)
{
    const nlohmann::json* v = find(obj, key);
    if (v && v->is_boolean())
        return v->get<bool>();
    if (v && v->is_string())
        return v->get<std::string>() == "true";
    return std::nullopt;
}

inline std::optional<int> toInt(const nlohmann::json& v)
{
    if (v.is_number_integer() || v.is_number_unsigned())
    {
        const long long n = v.get<long long>();
        if (n < INT_MIN || n > INT_MAX)
            return std::nullopt;
        return static_cast<int>(n);
    }

    if (v.is_number_float())
    {
        const double d = v.get<double>();
        if (!std::isfinite(d) || d < INT_MIN || d > INT_MAX)
            return std::nullopt;
        return static_cast<int>(d);
    }

    if (v.is_string())
    {
        const std::string& s = v.get<std::string>();
        char* end = nullptr;
        errno = 0;
        const long n = std::strtol(s.c_str(), &end, 10);
        if (s.empty() || end == s.c_str() || *end != '\0' || errno == ERANGE || n < INT_MIN || n > INT_MAX)
            return std::nullopt;
        return static_cast<int>(n);
    }

    return std::nullopt;
}

inline std::optional<int> intField(const nlohmann::json& obj, const char* key)
{
    const nlohmann::json* v = find(obj, key);
    return v ? toInt(*v) : std::nullopt;
}

inline std::string objectToString(const nlohmann::json& obj, const char* key)
{
    const nlohmann::json* v = find(obj, key);
    if (!v || !v->is_object())
        return "{}";
    return v->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// A device without a family cannot be routed to a widget, so it is ignored.
inline std::optional<DeviceInfo> deviceField(const nlohmann::json& obj)
{
    const nlohmann::json* d = find(obj, "device");
    if (!d || !d->is_object())
        return std::nullopt;

    DeviceInfo info;
    info.family = stringOr(*d, "family");
    if (info.family.empty())
        return std::nullopt;

    info.impl = stringOr(*d, "impl");
    info.capabilities = objectToString(*d, "capabilities");
    info.state = objectToString(*d, "state");
    info.ios = objectToString(*d, "ios");
    return info;
}

// Reads the colour temperature fields of a light. Bounds count only as a valid pair, so
// a partial payload never wipes known bounds; an unknown color_mode is ignored.
inline void readColorTemp(const nlohmann::json& obj, IoState& io)
{
    // Out of this range a value is a bug of the device, and would overflow the UI maths
    constexpr int kMinKelvin = 1000;
    constexpr int kMaxKelvin = 20000;
    const auto plausible = [](int k) { return k >= kMinKelvin && k <= kMaxKelvin; };
    const auto lo = intField(obj, "color_temp_min");
    const auto hi = intField(obj, "color_temp_max");
    if (lo && hi && plausible(*lo) && plausible(*hi) && *hi > *lo)
    {
        io.ct_min = *lo;
        io.ct_max = *hi;
        io.ct_bounds_set = true;
    }

    const auto ct = intField(obj, "color_temp");
    if (ct && plausible(*ct))
        io.ct = *ct;

    const std::string mode = stringOr(obj, "color_mode");
    if (mode == "color" || mode == "temp")
        io.color_mode = mode;
}

// Reads the fields shared by the batch forms of remote_ui_io_states.
inline void readIoFields(const nlohmann::json& obj, IoState& io)
{
    io.type = stringOr(obj, "type");
    io.state = stringOr(obj, "state");
    io.gui_type = stringOr(obj, "gui_type");
    io.name = stringOr(obj, "name");
    const auto visible = flagValue(obj, "visible");
    const auto enabled = flagValue(obj, "enabled");
    io.visible = visible.value_or(true);
    io.enabled = enabled.value_or(true);
    io.visible_set = visible.has_value();
    io.enabled_set = enabled.has_value();
    io.device = deviceField(obj);
    readColorTemp(obj, io);
}

} // namespace wire
} // namespace CalaosProtocol
