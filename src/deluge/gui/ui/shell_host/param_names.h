#pragma once

/// @file
/// @brief The words for a param: the short name the mod matrix shows and the name the popups and menus show, in the
///        language the user chose, from the param's place in its runtime collection and the filter modes and envelope
///        modes of the sound it is on.

#include "model/project_bridge/param_ids.h"

import std.compat;

namespace deluge::model {
struct EffectsOwner;
}

namespace deluge::gui::shell_host {

/// @brief The short name of a patched param, for the mod matrix display (at most 10 characters).
/// @param type    The patched param's number.
/// @param owner   The sound's owner, whose filter and envelope modes rename the params they change; null for the
///                mode-agnostic name.
/// @return The name.
[[nodiscard]] char const* getPatchedParamShortName(uint8_t type, const deluge::model::EffectsOwner* owner);

/// @brief The name of a param, as popups and menus show it.
/// @param param The param.
/// @param owner The param's owner, whose filter and envelope modes rename the params they change (the ladder filters
///              call the morph params drive and FM); null for the mode-agnostic name.
/// @return The name.
[[nodiscard]] char const* getParamDisplayName(const bridge::RuntimeParam& param,
                                              const deluge::model::EffectsOwner* owner = nullptr);

} // namespace deluge::gui::shell_host
