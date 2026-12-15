#pragma once

/// @file
/// @brief What the keyboard reads of the clip it plays and the notes around it: the clip's instrument and key, its
///        keyboard state, its colours, and the notes incoming MIDI lights.

#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "music/western/spelling.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"

#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::bind {

/// @brief The clip the keyboard plays, as it reads it.
struct KeyboardClip {
	project::ClipAddress clip;
	project::TrackKind kind{project::TrackKind::SYNTH};
	bool in_scale_mode = false;
	music::PitchClassSet scale_notes;
	int8_t root_note = 0;          ///< the song's root, normalised to one octave
	uint8_t default_velocity = 64; ///< the instrument's
	int32_t kit_rows = 0;          ///< a kit clip's rows
	bool active_on_instrument = false;
	bool affect_entire = false;
	int32_t colour_offset = 0;               ///< the clip's colour offset (velocity drums' hues)
	std::optional<music::ScaleChoice> scale; ///< the song's scale, a preset or its user scale
	music::western::Spelling spelling =
	    music::western::Spelling::Sharps; ///< how note names are spelled in the song's key
	bool on_automation = false;           ///< the clip's own view is its automation view (where KEYBOARD goes back to)
	bool operator==(const KeyboardClip&) const = default;
};

/// @brief A pad's colour as the clip draws a note.
struct PadColour {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	bool operator==(const PadColour&) const = default;
};

/// @brief Where the recording playhead is on the pads' top row.
struct TickSquare {
	uint8_t x = 255;     ///< the column, 255 for none (not recording, or the count-in)
	bool linear = false; ///< the clip is recording linearly (its square drawn in the linear colour)
	bool operator==(const TickSquare&) const = default;
};

/// @brief The device and community settings the keyboard reads.
struct KeyboardSettings {
	bool highlight_incoming_notes = false; ///< `HighlightIncomingNotes`
	bool sidebar_menu_exit = false;        ///< `EnableKeyboardViewSidebarMenuExit`
	bool velocity_glide = false;           ///< `keyboardFunctionsVelocityGlide`: a velocity column release keeps it
	bool modwheel_glide = false;           ///< `keyboardFunctionsModwheelGlide`: a mod column release keeps it
	uint8_t default_velocity = 64;         ///< the device's default velocity (velocity drums' one-pad zoom)
	bool norns_layout = false;             ///< `DisplayNornsLayout`: norns is in the layout cycle
	bool chord_layouts = false;            ///< `DisplayChordKeyboard`: the two chord layouts are in the cycle
	bool operator==(const KeyboardSettings&) const = default;
};

/// @brief The keyboard's reads. The app answers from the song; a spec from its fixtures.
class KeyboardFacts {
public:
	virtual ~KeyboardFacts() = default;
	/// @brief The clip on screen, or none when the current clip is not an instrument clip.
	[[nodiscard]] virtual std::optional<KeyboardClip> current() const = 0;
	/// @brief @p clip's keyboard state.
	[[nodiscard]] virtual std::optional<project::KeyboardState> keyboard_state(project::ClipAddress clip) const = 0;
	/// @brief The colour @p clip draws @p note (or kit row) in.
	[[nodiscard]] virtual PadColour note_colour(project::ClipAddress clip, int32_t note) const = 0;
	/// @brief The notes incoming MIDI lights (each its velocity, 0 for off), and the norns layout's, by note code.
	[[nodiscard]] virtual std::span<const uint8_t> highlighted_notes() const = 0;
	[[nodiscard]] virtual std::span<const uint8_t> norns_notes() const = 0;
	/// @brief Bumps on every write of either, so the scene repaints.
	[[nodiscard]] virtual uint32_t highlights_generation() const = 0;
	/// @brief Whether a sound editor page that picks a note range is open with @p note inside its range (the layouts
	///        brighten it).
	[[nodiscard]] virtual bool note_in_open_range(int32_t note) const = 0;
	/// @brief The settings above, read now.
	[[nodiscard]] virtual KeyboardSettings settings() const = 0;
	/// @brief The recording playhead's square on the pads' top row (legacy's `graphicsRoutine` rule).
	[[nodiscard]] virtual TickSquare recording_tick_square() const = 0;
	/// @brief Whether a played note's name may show: only while a clip screen is the current UI, not a menu or
	///        browser over the view (legacy's `drawNoteCode` gate).
	[[nodiscard]] virtual bool note_names_shown() const = 0;
};

} // namespace deluge::ui::scenes::bind
