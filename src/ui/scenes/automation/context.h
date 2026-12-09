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

enum class ContextKind : uint8_t { InstrumentClip, AudioClip, Arrangement };
/// @brief What the scene is showing now.
enum class Mode : uint8_t { Overview, Param, Note };
enum class SidebarKind : uint8_t { Clip, AudioClip, Tracks };
enum class Timeline : uint8_t { Clip, Arrangement };
/// @brief What the vertical encoder moves.
enum class Vertical : uint8_t {
	ClipRows, ///< an instrument clip's rows; with Y_ENC its key, with SHIFT its colours
	Nothing,  ///< nothing: the lanes have no rows
	SongKey,  ///< with Y_ENC held, the song transposed; else nothing
};
/// @brief What CROSS_SCREEN does.
enum class CrossScreen : uint8_t {
	NoteEditorWrap, ///< the note editor's wrap editing; the overview and the param editor refuse it
	Follow,         ///< the follow mode, the screen following the play cursor
};
/// @brief Where SELECT's push opens the menu.
enum class MenuRoot : uint8_t { Clip, Song };
/// @brief Where a button leaves to.
enum class Leave : uint8_t {
	InstrumentClip,
	AudioClip,
	Arranger,
	Keyboard,          ///< the keyboard screen
	Performance,       ///< the performance view
	SessionOrArranger, ///< the arranger when the clip was entered from it, otherwise the session
	Refused,           ///< the button does nothing here
};

/// @brief What a context allows, asked where legacy tested `onArrangerView` or the clip's type.
struct Capabilities {
	bool note_editor = false;
	SidebarKind sidebar = SidebarKind::Clip;
	Timeline timeline = Timeline::Clip;
	bool type_buttons = false; ///< SCALE, SYNTH, KIT, MIDI, CV change the track or its scale
	bool length_arms = false;  ///< the audio clip's two length edits
	Leave keyboard_button = Leave::Refused;
	Leave clip_button = Leave::InstrumentClip;
	Leave session_button = Leave::SessionOrArranger;
	Vertical vertical = Vertical::ClipRows;
	CrossScreen cross_screen = CrossScreen::NoteEditorWrap;
	MenuRoot menu_root = MenuRoot::Clip;
	/// AFFECT ENTIRE lit whatever the owner: the knobs stand on the whole song.
	bool affect_entire_lit = false;
	bool operator==(const Capabilities&) const = default;
};

inline constexpr std::array<Capabilities, 3> kCapabilities{{
    {.note_editor = true,
     .sidebar = SidebarKind::Clip,
     .timeline = Timeline::Clip,
     .type_buttons = true,
     .keyboard_button = Leave::Keyboard,
     .clip_button = Leave::InstrumentClip,
     .session_button = Leave::SessionOrArranger},
    {.sidebar = SidebarKind::AudioClip,
     .timeline = Timeline::Clip,
     .length_arms = true,
     .keyboard_button = Leave::Refused,
     .clip_button = Leave::AudioClip,
     .session_button = Leave::SessionOrArranger,
     .vertical = Vertical::Nothing},
    {.sidebar = SidebarKind::Tracks,
     .timeline = Timeline::Arrangement,
     .keyboard_button = Leave::Performance,
     .clip_button = Leave::Arranger,
     .session_button = Leave::Arranger,
     .vertical = Vertical::SongKey,
     .cross_screen = CrossScreen::Follow,
     .menu_root = MenuRoot::Song,
     .affect_entire_lit = true},
}};

[[nodiscard]] constexpr const Capabilities& capabilities(ContextKind kind) {
	return kCapabilities[std::to_underlying(kind)];
}

/// @brief The scene's context: built when the scene opens from the host's `AutomationEntry` and the current clip, and
///        rebuilt on resume (undo, boot). A MIDI owner's 127 top is the owner's fact (`LaneFacts::midi_range`), not
///        the context's.
struct AutomationContext {
	ContextKind kind = ContextKind::InstrumentClip;
	std::optional<project::ClipAddress> clip{};
	bind::LaneOwner owner{};
	[[nodiscard]] constexpr const Capabilities& caps() const { return capabilities(kind); }
	[[nodiscard]] constexpr bool allows(Mode mode) const { return mode != Mode::Note || caps().note_editor; }
	bool operator==(const AutomationContext&) const = default;
};

} // namespace deluge::ui::scenes::automation
