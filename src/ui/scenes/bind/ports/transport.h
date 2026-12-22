#pragma once

/// @file
/// @brief What a scene reads of the transport: playback, the clocks, recording, the metronome, the count-in and what
///        undo allows.

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief What the transport records into.
enum class TransportRecording : uint8_t {
	OFF = 0,         ///< not recording
	NORMAL = 1,      ///< recording into the session's clips
	ARRANGEMENT = 2, ///< recording to the arrangement
};

/// @brief The transport's live state, answered by the host.
class Transport {
public:
	virtual ~Transport() = default;
	/// @brief Whether playback is on: any of the playback state's bits is set.
	[[nodiscard]] virtual bool playing() const = 0;
	/// @brief Whether the internal or an external clock is driving playback.
	[[nodiscard]] virtual bool clocks_active() const = 0;
	/// @brief What the transport records into.
	[[nodiscard]] virtual TransportRecording recording() const = 0;
	/// @brief Whether the metronome is on.
	[[nodiscard]] virtual bool metronome_on() const = 0;
	/// @brief Whether an undo or redo may run now: a song is loaded, the current UI is the root view, and the UI mode
	///        is one a reversion allows; not in a record count-in or while a stem export runs.
	[[nodiscard]] virtual bool undo_allowed() const = 0;
	/// @brief Whether RECORD may arm or disarm recording now: the UI mode is none, horizontal zoom or scroll, or
	///        auditioning, the root's own hold does not refuse, and no stem export runs. The RECORD button and a MIDI
	///        RECORD command meet this gate alike.
	[[nodiscard]] virtual bool record_allowed() const = 0;
	/// @brief Whether a MIDI TAP taps now: the current UI is the root, no UI mode is on, and neither a record count-in
	///        nor a stem export runs.
	[[nodiscard]] virtual bool midi_tap_allowed() const = 0;
	/// @brief Whether LOOP or LAYER may act now: an undo may run, or a record count-in does.
	[[nodiscard]] virtual bool loop_allowed() const = 0;
	/// @brief Whether any session clip waits to overdub at its next launch, which a song save refuses; false with no
	/// song.
	[[nodiscard]] virtual bool overdubs_pending() const = 0;
	/// @brief The count-in's digit while a recording counts in.
	/// @return The digit; 0 when no count-in shows.
	[[nodiscard]] virtual int32_t count_in_visual() const = 0;
	/// @brief Whether a recording is counting in.
	[[nodiscard]] virtual bool count_in_active() const = 0;
	/// @brief The taps made in the run in progress, whatever made them (the button or a MIDI command); 0 when no run is
	///        in progress. The TAP TEMPO LED blinks while it is above 0 and starts its blink again whenever it changes.
	[[nodiscard]] virtual uint16_t tap_presses() const = 0;
	/// @brief Whether fill is held: the FILL action's button, or a MIDI FILL command, has turned it on and not yet off.
	[[nodiscard]] virtual bool fill_held() const = 0;
	/// @brief Whether the playback mode is the arrangement's.
	[[nodiscard]] virtual bool arrangement_mode() const = 0;
	/// @brief Where the last playback started, while that playback is the arrangement's (also once it has stopped);
	///        none when the song plays or last played the session.
	[[nodiscard]] virtual std::optional<int32_t> arrangement_playback_start() const = 0;
};

} // namespace deluge::ui::scenes::bind
