#pragma once

/// @file
/// @brief What the arranger and the automation view's arranger context read of the arrangement: the song's tracks
///        with their arrangement state, each track's instances, the play position, the arrangement's extent and
///        navigation, and which track each sidebar row shows.

#include "project/topology/ids.h"
#include "project/track_kind.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace deluge::ui::scenes::bind {

/// @brief The arranger's pad rows, one track each.
inline constexpr size_t kArrangementRowsOnScreen = 8;

/// @brief One of the song's tracks as the arrangement shows it.
struct ArrangementTrack {
	project::TrackId track{};
	project::TrackKind kind{project::TrackKind::SYNTH};
	bool muted = false;   ///< muted in the arrangement
	bool soloing = false; ///< soloing in the arrangement
	bool armed_for_recording = false;
	bool wants_arrangement_record = false; ///< armed, and would record into the arrangement
	bool recording = false;                ///< recording into the arrangement now
	bool input_learned = false;            ///< a MIDI input is learned to it
	std::string name;                      ///< as the held track's screen shows it
	int32_t kind_detail = 0; ///< what its kind's name reads: a MIDI or CV track's channel, an audio track's monitoring
	                         ///< mode (`track_kind_name`'s second argument)
	bool operator==(const ArrangementTrack&) const = default;
};

/// @brief A track's arrangement status alone, as its row's tick square reads it.
struct ArrangementTrackStatus {
	bool muted = false;     ///< muted in the arrangement
	bool soloing = false;   ///< soloing in the arrangement
	bool recording = false; ///< recording into the arrangement now
	bool operator==(const ArrangementTrackStatus&) const = default;
};

/// @brief What an instance plays.
enum class InstanceClip : uint8_t {
	EMPTY,            ///< no clip: an instance made from a section clip before its pad is released
	SESSION,          ///< a clip the session also holds
	ARRANGEMENT_ONLY, ///< a clip only the arrangement plays (a white instance)
};

/// @brief One arrangement instance of a track.
struct ArrangementInstance {
	project::InstanceId instance{};
	std::optional<project::ClipId> clip{}; ///< none for an empty instance
	InstanceClip clip_kind = InstanceClip::EMPTY;
	bool audio = false;
	uint8_t section = 0;     ///< the clip's section (its colour)
	int32_t pos = 0;         ///< ticks
	int32_t length = 0;      ///< ticks
	int32_t clip_length = 0; ///< the clip's loop length, where its repeats start
	bool recording = false;  ///< its clip records linearly into the arrangement now: drawn up to the play position
	bool operator==(const ArrangementInstance&) const = default;
};

/// @brief Where the arrangement is scrolled and zoomed.
struct ArrangementNavigation {
	int32_t x_scroll = 0; ///< ticks at the left edge
	uint32_t x_zoom = 0;  ///< ticks a column
	int32_t y_scroll = 0; ///< the track on the bottom row, by its index in the song (negative: rows below the first)
	bool operator==(const ArrangementNavigation&) const = default;
};

/// @brief What the arranger and the automation view's arranger context read of the arrangement.
class ArrangementRows {
public:
	virtual ~ArrangementRows() = default;
	/// @brief The song's tracks, in its order.
	[[nodiscard]] virtual std::vector<ArrangementTrack> tracks() const = 0;
	/// @brief @p track's arrangement status, read without its names; none for a track the song does not hold.
	[[nodiscard]] virtual std::optional<ArrangementTrackStatus> track_status(project::TrackId track) const = 0;
	/// @brief @p track's instances overlapping [@p from, @p to), by position. A recording instance reaches the play
	///        position while the arrangement plays.
	[[nodiscard]] virtual std::vector<ArrangementInstance> instances(project::TrackId track, int32_t from,
	                                                                 int32_t to) const = 0;
	/// @brief The arrangement's play position; none when it does not play.
	[[nodiscard]] virtual std::optional<int32_t> play_position() const = 0;
	/// @brief Where the last playback started, while that playback is the arrangement's (also once it has stopped);
	///        none when the song plays or last played the session.
	[[nodiscard]] virtual std::optional<int32_t> arrangement_playback_start() const = 0;
	/// @brief The track at @p place in the song's order, counting every track, one with no id too; a place past
	///        either end names the first track. None for a track with no id, or a song with no tracks.
	[[nodiscard]] virtual std::optional<project::TrackId> track_at(int32_t place) const = 0;
	/// @brief How far the arrangement reaches, in ticks: where the horizontal scroll stops.
	[[nodiscard]] virtual int32_t length() const = 0;
	/// @brief The widest zoom, in ticks a column.
	[[nodiscard]] virtual uint32_t max_zoom() const = 0;
	[[nodiscard]] virtual ArrangementNavigation navigation() const = 0;
	/// @brief The sidebar's rows at the vertical scroll: each row's track, none past the last.
	[[nodiscard]] virtual std::array<std::optional<project::TrackId>, kArrangementRowsOnScreen>
	rows_on_screen() const = 0;
	/// @brief Whether any track solos in the arrangement (the others' status pads dull).
	[[nodiscard]] virtual bool any_soloing() const = 0;
	/// @brief Whether the sidebar shows the VU meter.
	[[nodiscard]] virtual bool vu_meter() const = 0;
};

} // namespace deluge::ui::scenes::bind
