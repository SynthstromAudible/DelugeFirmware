#pragma once

/// @file
/// @brief The host's half of the instrument clip view's steps (`InstrumentClipScene`'s `root_*`): the model writes its
///        opening makes, the state the host still keeps for its focus, a drum randomize's walk, the auditions, the drum
///        recorder's RECORD, a non-audio drum's knobs and LEARN's knob push.

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief What the instrument clip view's steps ask of the host.
class InstrumentClipRoot {
public:
	virtual ~InstrumentClipRoot() = default;

	/// @brief The view opens on the current clip (`main`'s `openedInBackground`): the engine takes its turn, the clip
	///        comes back to this view, off the keyboard and the automation view, and during an explode's closing fade
	///        its pads go where the fade ends.
	virtual void opening() = 0;
	/// @brief Its focus came back (`main`'s `focusRegained`): a randomize left from another visit ends, auditions sound
	///        again, the pad driver's tick squares go, the knobs go on the clip, a MIDI-transpose clip leaves scale
	///        mode, and TRIPLETS, KEYBOARD and the clip's own LEDs show.
	virtual void focus() = 0;
	/// @brief A frame: a drum randomize's walk.
	virtual void frame() = 0;
	/// @return Whether a pad is refused while the song's essential samples load
	/// (`UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES`,
	///         in which `main`'s view acts in none of its pad arms): the view is current, or a drum randomize walks.
	[[nodiscard]] virtual bool pads_refused() const = 0;
	/// @brief Playback began or ended: every audition reassessed, so a note held through the change is
	///        edit-auditioned again.
	virtual void playback_changed() = 0;
	/// @return Whether RECORD's press opens the drum recorder: over an auditioned kit row or a new one, with no
	///         recorder or take going and no count-in.
	[[nodiscard]] virtual bool record_opens_drum_recorder() const = 0;
	/// @brief Gold knob @p which turned by @p offset while a kit's MIDI or gate drum auditions: the drum's own channel
	///        or note turns, and its name shows.
	virtual void drum_knob_turned(int32_t which, int32_t offset) = 0;
	/// @brief Gold knob @p which pushed (@p on) or let go: LEARN's press copies the knob's automation (with SHIFT,
	///        pastes it).
	/// @return Whether LEARN took it.
	virtual bool learn_knob_pushed(uint8_t which, bool on) = 0;
};

} // namespace deluge::ui::scenes::bind
