#pragma once

#include "woplay/emulation/session.hpp"
#include <stdexcept>

namespace woplay_psp {
namespace em = gbastation::emulation;

// The pause menu owns this key outside the typed module schema. A game without
// an override must continue to follow later changes to the global policy.
inline constexpr char resumeKey[] = "resume_on_launch";

inline std::string resumeValue(const em::Json& config, const std::string& fallback) {
    const auto value = config.find(resumeKey);
    if (value == config.end()) return fallback;
    if (*value == "always" || *value == true) return "always";
    if (*value == "never" || *value == false) return "never";
    return fallback;
}

inline std::string resumePolicy(const em::Module& module, const std::string& uuid) {
    const auto global = resumeValue(em::readJson(module.configFile), "never");
    if (uuid.empty()) return global;
    return resumeValue(em::readJson(em::coreGameConfigFile(module, uuid)), global);
}

inline void setResumePolicy(const em::Module& module, const std::string& uuid, const std::string& policy) {
    if (policy != "always" && policy != "never") throw std::invalid_argument("Invalid PSP resume policy");
    em::updateCoreConfig(module, uuid, [&](em::Json& config) { config[resumeKey] = policy; });
}

inline void changeResumeScope(const em::Module& module, const std::string& uuid, bool promote) {
    if (uuid.empty()) return;
    if (promote) setResumePolicy(module, {}, resumePolicy(module, uuid));
    em::updateCoreConfig(module, uuid, [](em::Json& config) { config.erase(resumeKey); });
}
} // namespace woplay_psp
