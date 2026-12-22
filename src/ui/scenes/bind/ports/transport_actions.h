#pragma once

/// @file
/// @brief What a scene asks the transport to do: the PLAY, RECORD, TAP TEMPO and tempo-encoder actions, undo, the
///        output recording, fill and the tempo grab.

#include "project/clip_address.h"
import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief How a tempo turn edits the tempo.
enum class TempoStep : uint8_t {
	Coarse, ///< One step of the tempo's 16-step parameter scale.
	Fine,   ///< One whole BPM.
};

/// @brief The transport's actions, which the host performs as the legacy buttons do, popups included.
class TransportActions {
public:
	virtual ~TransportActions() = default;
	/// @brief The PLAY button: start or stop playback, with the internal button-press latency.
	virtual void play() = 0;
	/// @brief The RECORD button's short press: arm or disarm recording.
	virtual void record() = 0;
	/// @brief A TAP TEMPO press.
	/// @param normal Whether taps set the tempo the normal way; false for the alternative behaviour.
	virtual void tap_tempo(bool normal) = 0;
	/// @brief Turn the metronome on or off, with its popup.
	virtual void toggle_metronome() = 0;
	/// @brief Clear the song's tempo automation, with its popup.
	virtual void clear_tempo_automation() = 0;
	/// @brief Show the swing interval in a popup.
	virtual void show_swing_interval() = 0;
	/// @brief Show the tempo in a popup.
	virtual void show_tempo() = 0;
	/// @brief Nudge the clock a step: the song's playback runs ahead of or behind the clock it follows. Nothing with no
	///        clock running.
	/// @param offset The turn, -1 or 1.
	virtual void nudge_clock(int8_t offset) = 0;
	/// @brief A TAP TEMPO-held tempo turn: show the swing interval and amount in a popup, or, with that popup already
	///        up, step the interval and show it again.
	/// @param offset The turn as the encoder gave it (not clamped to a single step).
	virtual void turn_swing_interval(int8_t offset) = 0;
	/// @brief A SHIFT-held tempo turn: show the swing amount and interval in a popup, or, with that popup already up,
	///        step the amount and show it again.
	/// @param offset The turn, -1 or 1.
	virtual void turn_swing_amount(int8_t offset) = 0;
	/// @brief A LEARN-held tempo turn: double or halve the clock-out scale, or the song's speed against an external
	///        clock.
	/// @param offset The turn, -1 or 1.
	virtual void edit_clock_out_scale(int8_t offset) = 0;
	/// @brief A plain tempo turn: nothing against an external clock; else edit the tempo when its popup is up or the
	///        song screen shows it, and otherwise show it in a popup.
	/// @param offset The turn, -1 or 1.
	/// @param step Whether an edit is a coarse or a fine step.
	/// @param song_screen Whether the screen is the session view or the arranger's song screen, which edit at once.
	virtual void turn_tempo(int8_t offset, TempoStep step, bool song_screen) = 0;
	/// @brief Undo, or redo, now: the reversion runs before this returns, and may redraw the views.
	/// @param redo Redo rather than undo.
	virtual void undo(bool redo) = 0;
	/// @brief Start recording the device's output to a file.
	virtual void begin_output_recording() = 0;
	/// @brief End the output recording soon, with the internal button-press latency.
	virtual void end_recording_soon() = 0;
	/// @brief End the output recording when the playing loop ends; nothing when no playback mode is running.
	virtual void stop_output_recording_at_loop_end() = 0;
	/// @brief SELECT turned @p offset with nothing held in the arranger while the song plays: the session's repeats
	///        before its switch into the arrangement, or, turned back while the arrangement plays, its output recording
	///        no longer ended at the loop's end.
	virtual void select_turn_while_playing(int8_t offset) = 0;
	/// @brief Hold fill mode on or off; nothing with no song.
	/// @param on Fill on.
	virtual void fill(bool on) = 0;
	/// @name The engine's half of the global MIDI commands, which the UI has let by.
	/// @{
	/// @brief PLAY by MIDI: start or stop playback with the MIDI key latency.
	virtual void play_by_midi() = 0;
	/// @brief PLAYBACK_RESTART: back to the start, unless the arrangement records.
	virtual void restart_playback() = 0;
	/// @brief UNDO or REDO by MIDI: pended for the slow routine, which runs it when the card is free.
	/// @param redo Redo rather than undo.
	virtual void request_reversion(bool redo) = 0;
	/// @brief LOOP or LAYER: loop-record, from the song view's held clip when there is one.
	/// @param layering Continuous layering rather than the plain loop.
	virtual void loop(bool layering) = 0;
	/// @brief TRANSPOSE: the song's key moves by the note, held or let go.
	/// @param on Held rather than let go.
	/// @param note The note or CC that held it.
	virtual void transpose(bool on, int32_t note) = 0;
	/// @brief NEXT_SONG: load the next song, or hold it until the card is free.
	virtual void next_song() = 0;
	/// @}
	/// @}
	/// @brief Set the tempo from @p clip's sample length; nothing where it names no audio clip.
	/// @param clip The clip whose sample length gives the tempo.
	virtual void grab_tempo(project::ClipAddress clip) = 0;
};

} // namespace deluge::ui::scenes::bind
