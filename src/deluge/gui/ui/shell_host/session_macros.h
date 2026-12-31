#pragma once

/// @file
/// @brief The host's SessionMacros, built in `shell_host/session_macros.cpp`.

import std.compat;

import deluge.ui.gfx.color;

class Clip;
class Output;

namespace deluge::project {
struct SessionMacro;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class SessionMacros;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's SessionMacros: the current song's eight macros, run as `View::activateMacro` runs them.
[[nodiscard]] deluge::ui::scenes::bind::SessionMacros& session_macros();

/// @brief The session clip of @p output an output-cycle macro launches: the first after its first active one, round to
///        the first; the first when none is active; none when the output has no other session clip.
[[nodiscard]] ::Clip* next_session_clip_for(const ::Output* output);

/// @brief Session macro @p y's pad as a macros column draws it with no slot selected (main's `View::renderMacros`).
/// @param y    The macro's slot, one per row.
/// @param held Whether its pad is down.
/// @return The pad's colour.
[[nodiscard]] deluge::ui::gfx::Color session_macro_pad(uint8_t y, bool held);

/// @brief Sets the current song's session macro @p y to @p macro, as a plain Edit (edits::SetSessionMacro): a step of
///        its own, which an undo takes back; with none to open, the newest step takes it.
void set_session_macro(uint8_t y, const deluge::project::SessionMacro& macro);

} // namespace deluge::gui::shell_host
