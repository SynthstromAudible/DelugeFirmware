#pragma once

/// @file
/// @brief What the session view reads of the song and the transport: the session clips in their order with each one's
///        launch state, the grid's tracks, the sections, a clip's single-row image, and what the resting screen shows.

#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/pad_colour.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief One session clip as the session view draws and launches it.
struct SessionClipFact {
	project::ClipAddress clip;
	uint32_t output_id = 0; ///< the track: the clip's output, by the model's id
	project::TrackKind kind{project::TrackKind::SYNTH};
	bool audio = false; ///< an audio clip (its output is an audio track)
	uint8_t section = 0;
	project::LaunchStyle launch_style = project::LaunchStyle::DEFAULT;
	bool active = false;              ///< plays when nothing solos
	bool soloing = false;             ///< solos now
	bool armed = false;               ///< armed to launch or to stop
	bool armed_to_solo = false;       ///< armed to start soloing
	bool armed_for_recording = false; ///< record-armed
	bool wants_linear_record = false; ///< would begin a linear recording at its next launch
	bool recording = false;           ///< records linearly now
	bool overdub_clone = false;       ///< an audio clip whose overdubs clone its output
	bool pending_overdub = false;     ///< a pending overdub, not yet recording
	uint32_t loop_length = 0;         ///< ticks: the clip's loop
	bool has_mute_command = false;    ///< a MIDI command is learned to its launch
	bool input_learned = false;       ///< its instrument's MIDI input is learned
	int16_t output_hue = 0;           ///< the track's hue, 0 while none is set
	/// @brief The track's name as its held clip's screen shows it: its own (a preset's), else a MIDI track's channel
	///        with its suffix letter ("Lower", "Upper", "Transpose" past the channels) or a CV track's ("1 and 2" for
	///        both), else empty.
	std::string track_name;
	std::string clip_name;                  ///< the clip's own name, empty for none
	project::TrackKindDetail kind_detail{}; ///< a MIDI or CV track's channel, an audio track's mode
	bool operator==(const SessionClipFact&) const = default;
};

/// @brief One section as its pad draws it.
struct SectionFact {
	PadColour colour;
	int32_t repeats = 0;  ///< repetitions before the next section launches; 0 infinite, -1 and -2 the special arms
	bool learned = false; ///< a MIDI command is learned to its launch
	bool operator==(const SectionFact&) const = default;
};

/// @brief What the resting screen shows.
struct SessionScreen {
	std::string song_name;               ///< empty for an unsaved song
	std::string tempo;                   ///< as the transport writes it for the OLED
	std::string root_and_scale;          ///< the song's root note and scale name
	bool resampling_at_loop_end = false; ///< arrangement playback stops its output recording at the loop's end
	bool stem_export = false;            ///< a stem export is running (its own screen shows)
	int32_t repeats_til_launch = 1;      ///< the session's repeats before a queued launch
	bool recording = false;              ///< the transport records (a pending overdub, a linear recording)
	bool recording_arrangement = false;  ///< the session's clips are recorded into the arrangement
	std::string zoom;                    ///< the session's zoom as a note length a column ("16th-notes")
	bool operator==(const SessionScreen&) const = default;
};

/// @brief The grid layout's settings.
struct GridSettings {
	/// The mode a mode pad's release leaves: none (the last one pressed stays), Launch or Edit.
	enum class DefaultMode : uint8_t { Selection, Launch, Edit } default_mode = DefaultMode::Selection;
	bool green_selection = false;       ///< Launch mode holds a pad to select its clip, launching on a short release
	bool empty_pads_unarm = false;      ///< Launch mode: an empty pad stops its track's clips
	bool empty_pads_create_rec = false; ///< Launch mode, recording: an empty pad makes a clip and launches it
	bool loop_pads = false;             ///< the mode column's loop and layering pads
	bool launch_playhead = false;       ///< the top row counts down a queued launch's last sixteen sixteenths
	bool operator==(const GridSettings&) const = default;
};

/// @brief An audio clip's row as the model's peak scan reads it: one brightness per source column.
struct RowWaveform {
	std::array<int32_t, 16> brightness{}; ///< 0..`widgets::grid::kWaveformMaxBrightness`; 0 where no data is
	PadColour colour{};                   ///< the clip's colour, which the brightness scales
	bool reversed = false;                ///< the sample plays reversed: column x shows source column 15 - x
	bool operator==(const RowWaveform&) const = default;
};

/// @brief A clip's single row as the rows layout draws it.
struct RowImage {
	std::array<PadColour, 16> pads{};
	bool complete = true; ///< false while its samples are still loading: the session draws it again until it is whole
	std::optional<RowWaveform> waveform; ///< an audio clip's row, which the scene draws; `pads` unused then
	bool operator==(const RowImage&) const = default;
};

/// @brief Where a clip on the rows plays now, for its tick square (`SessionView::graphicsRoutine`).
struct RowPlay {
	bool shown = false;              ///< playback runs, the clip plays, no count-in: a square to show
	bool tempoless = false;          ///< no clock (a tempoless record): the square sits at the last column
	int32_t live_pos = 0;            ///< the play position, the recorded-to clip's folded into this one's loop
	int32_t local_scroll = 0;        ///< the clip's own scroll (the session's, kept within its loop)
	bool recording_linearly = false; ///< recording linearly: the record colour, and the screen may follow it
	bool armed = false;              ///< armed to launch or stop
	bool operator==(const RowPlay&) const = default;
};

/// @brief The rows layout's horizontal timeline.
struct SessionNavigation {
	ClipNavigation clip;     ///< the song's clip navigation
	uint32_t max_zoom = 0;   ///< the longest session clip's zoom limit
	uint32_t max_length = 0; ///< the longest session clip's length
	bool operator==(const SessionNavigation&) const = default;
};

/// @brief The session view's reads. The app answers from the song and the transport; a spec from its fixtures.
class SessionFacts {
public:
	virtual ~SessionFacts() = default;
	/// @brief Every session clip, in the session's order (the rows layout's order, bottom up).
	[[nodiscard]] virtual std::vector<SessionClipFact> clips() const = 0;
	/// @brief The grid layout's tracks, left to right: each output that has an active clip, by id.
	[[nodiscard]] virtual std::vector<uint32_t> grid_tracks() const = 0;
	/// @brief The first session clip on @p output_id in @p section, as the grid draws and presses it.
	[[nodiscard]] virtual std::optional<SessionClipFact> clip_at(uint32_t output_id, uint8_t section) const = 0;
	/// @brief Section @p s's pad.
	[[nodiscard]] virtual SectionFact section(uint8_t s) const = 0;
	/// @brief Audio clip @p clip's waveform as one row at the song's clip zoom, scrolled into its own loop as the rows
	///        layout draws it, the columns past its end left black; any pending overdub's row, its own red. Black for
	///        an instrument clip, whose row is drawn from its notes (`ClipRowFacts::clip_row_cells`).
	[[nodiscard]] virtual RowImage row_image(project::ClipAddress clip) const = 0;
	/// @brief The resting screen's text.
	[[nodiscard]] virtual SessionScreen screen() const = 0;
	/// @brief Sixteenth notes until the queued launch, or none while nothing is queued or the session is not playing.
	[[nodiscard]] virtual std::optional<int32_t> launch_countdown() const = 0;
	/// @brief Whether the arrangement, not the session, is playing.
	[[nodiscard]] virtual bool arrangement_playing() const = 0;
	/// @brief Whether the session is playing (a pending overdub is made only then).
	[[nodiscard]] virtual bool session_playing() const = 0;
	/// @brief Whether any clip solos.
	[[nodiscard]] virtual bool any_soloing() const = 0;
	/// @brief The grid layout's settings, read now.
	[[nodiscard]] virtual GridSettings grid_settings() const = 0;
	/// @brief Whether the session shows the grid layout (else the rows layout).
	[[nodiscard]] virtual bool grid_layout() const = 0;
	/// @brief The grid layout's scroll: tracks scrolled off the left, sections scrolled off the top.
	[[nodiscard]] virtual int32_t grid_scroll_x() const = 0;
	[[nodiscard]] virtual int32_t grid_scroll_y() const = 0;
	/// @brief The rows layout's timeline: the song's clip navigation, which the clip views share, and the longest
	///        session clip's zoom limit and length (`SessionView::getMaxZoom`, `getMaxLength`).
	[[nodiscard]] virtual SessionNavigation navigation() const = 0;
	/// @brief The host is animating the way into a clip or back (the row expanding or collapsing, the grid's
	///        explode or implode): the session takes no input until it ends, as legacy's transition modes refuse it.
	[[nodiscard]] virtual bool transitioning() const = 0;
	/// @brief Where @p clip plays now, for its row's tick square.
	[[nodiscard]] virtual RowPlay row_play(project::ClipAddress clip) const = 0;
	/// @brief The kind New Clip Type starts on (`NewClipType::setupAndCheckAvailability`): the last kind made when the
	///        settings say so (@p last), otherwise the settings' default, CV and audio kept.
	[[nodiscard]] virtual project::TrackKind new_track_kind(std::optional<project::TrackKind> last) const = 0;
	/// @brief The rows layout's scroll: the session index of the clip on the bottom row (negative while the first clip
	///        sits higher up).
	[[nodiscard]] virtual int32_t rows_scroll() const = 0;
	/// @brief The kind a new clip on an empty row takes: the last kind made (@p last) when the setting says so, the
	///        default new clip kind otherwise, a synth for an audio or CV default.
	[[nodiscard]] virtual project::TrackKind new_clip_kind(std::optional<project::TrackKind> last) const = 0;
	/// @brief Whether any clip of the song is armed to launch or to stop.
	[[nodiscard]] virtual bool any_armed() const = 0;
	/// @brief Whether the arm flash, which the transport runs while clips are armed, is in its dark phase.
	[[nodiscard]] virtual bool arm_flash_on() const = 0;
	/// @brief The song's current clip (`currentSong->getCurrentClip()`), which the grid's pulse follows, or none.
	[[nodiscard]] virtual std::optional<project::ClipAddress> current_clip() const = 0;
	/// @brief Whether the session view is the current UI
	///        (`getCurrentUI() == &sessionView` (`origin/main:src/deluge/gui/ui/ui.h`)): the grid's pulse stops under
	/// any other (`SessionView::gridCheckForPulseStop`).
	[[nodiscard]] virtual bool frontmost() const = 0;
};

} // namespace deluge::ui::scenes::bind
