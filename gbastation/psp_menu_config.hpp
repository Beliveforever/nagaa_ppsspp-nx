// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "woplay/emulation/session.hpp"
#include <algorithm>
#include <charconv>

extern "C" const char *psp_native_option(const char *key);

namespace woplay_psp {
namespace em = gbastation::emulation;

// Work on the menu copy only. The installer must still accept legacy @native
// and decimal strings, including settings created by a previous core version.
inline em::Module menuModule(em::Module module) {
    for (auto &option : module.options) {
        if (!option.definition.contains("native_value")) continue;
        auto &choices = option.choices;
        choices.erase(std::remove(choices.begin(), choices.end(), em::Json("@native")), choices.end());
        if (option.definition.value("menu_percent", false)) option.type = "int";
    }
    return module;
}

inline void resolveMenu(const em::Module &module, em::Json &values) {
    for (const auto &option : module.options) {
        const auto &def = option.definition;
        if (!def.contains("native_value")) continue;
        const auto fallback = def.at("native_value").get<std::string>();
        auto &stored = values[option.key];
        auto text = stored.is_string() ? stored.get<std::string>() : std::string{};
        if (text.empty() || text == "@native") text = psp_native_option(option.key.c_str());
        if (text.empty()) text = fallback;
        if (def.value("menu_percent", false)) {
            int n = 0;
            const auto end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data(), end, n);
            if (parsed.ec != std::errc{} || parsed.ptr != end) n = std::stoi(fallback);
            stored = std::clamp(n, def.at("menu_min").get<int>(), def.at("menu_max").get<int>());
        } else {
            if (text == "true" || text == "TRUE") text = "True";
            if (text == "false" || text == "FALSE") text = "False";
            const auto &choices = option.choices;
            stored = std::find(choices.begin(), choices.end(), em::Json(text)) != choices.end() ? text : fallback;
        }
    }
}

inline em::Json storageValue(const em::Module &module, const std::string &key, const em::Json &value) {
    if (value.is_number_integer())
        for (const auto &option : module.options)
            if (option.key == key && option.definition.value("menu_percent", false))
                return std::to_string(value.get<int>());
    return value;
}
}
