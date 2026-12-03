#pragma once

/// @file
/// @brief The automation scene's context (what it is editing over) and the constant table of what each context allows.

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::ui::scenes::automation {

enum class ContextKind : uint8_t { INSTRUMENT_CLIP, AUDIO_CLIP, ARRANGEMENT };
/// @brief What the scene is showing now.
enum class Mode : uint8_t { OVERVIEW, PARAM, NOTE };
enum class SidebarKind : uint8_t { CLIP, AUDIO_CLIP, TRACKS };
enum class Timeline : uint8_t { CLIP, ARRANGEMENT };
/// @brief Where a button leaves to.
enum class Leave : uint8_t {
	INSTRUMENT_CLIP,
	AUDIO_CLIP,
	ARRANGER,
	KEYBOARD,            ///< the keyboard screen
	PERFORMANCE,         ///< the performance view
	SESSION_OR_ARRANGER, ///< the arranger when the clip was entered from it, otherwise the session
	REFUSED,             ///< the button does nothing here
};

/// @brief What a context allows, asked where legacy tested `onArrangerView` or the clip's type.
struct Capabilities {
	bool note_editor = false;
	SidebarKind sidebar = SidebarKind::CLIP;
	Timeline timeline = Timeline::CLIP;
	bool type_buttons = false; ///< SCALE, SYNTH, KIT, MIDI, CV change the track or its scale
	bool length_arms = false;  ///< the audio clip's two length edits
	Leave keyboard_button = Leave::REFUSED;
	Leave clip_button = Leave::INSTRUMENT_CLIP;
	Leave session_button = Leave::SESSION_OR_ARRANGER;
	bool operator==(const Capabilities&) const = default;
};

inline constexpr std::array<Capabilities, 3> kCapabilities{{
    {.note_editor = true,
     .sidebar = SidebarKind::CLIP,
     .timeline = Timeline::CLIP,
     .type_buttons = true,
     .keyboard_button = Leave::KEYBOARD,
     .clip_button = Leave::INSTRUMENT_CLIP,
     .session_button = Leave::SESSION_OR_ARRANGER},
    {.sidebar = SidebarKind::AUDIO_CLIP,
     .timeline = Timeline::CLIP,
     .length_arms = true,
     .keyboard_button = Leave::REFUSED,
     .clip_button = Leave::AUDIO_CLIP,
     .session_button = Leave::SESSION_OR_ARRANGER},
    {.sidebar = SidebarKind::TRACKS,
     .timeline = Timeline::ARRANGEMENT,
     .keyboard_button = Leave::PERFORMANCE,
     .clip_button = Leave::ARRANGER,
     .session_button = Leave::ARRANGER},
}};

[[nodiscard]] constexpr const Capabilities& capabilities(ContextKind kind) {
	return kCapabilities[std::to_underlying(kind)];
}

/// @brief The scene's context: built when the scene opens from the host's `AutomationEntry` and the current clip, and
///        rebuilt on resume (undo, boot). A MIDI owner's 127 top is the owner's fact (`LaneFacts::midi_range`), not
///        the context's.
struct AutomationContext {
	ContextKind kind = ContextKind::INSTRUMENT_CLIP;
	std::optional<project::ClipAddress> clip{};
	bind::LaneOwner owner{};
	[[nodiscard]] constexpr const Capabilities& caps() const { return capabilities(kind); }
	[[nodiscard]] constexpr bool allows(Mode mode) const { return mode != Mode::NOTE || caps().note_editor; }
	bool operator==(const AutomationContext&) const = default;
};

} // namespace deluge::ui::scenes::automation
