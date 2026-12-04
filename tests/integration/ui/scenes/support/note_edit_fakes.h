#pragma once

/// @file
/// @brief Recording fakes of the note-editing and arrangement ports, for the scenes' specs: each records every call as
///        a line and answers reads from public maps and fields.

#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/track_audition.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief @p span as a call line writes it: `clip.row@pos`, with `+length` for a square.
[[nodiscard]] inline std::string describe(const project::NoteSpan& span) {
	std::string text =
	    std::format("{}.{}@{}", std::to_underlying(span.row.clip), std::to_underlying(span.row.row), span.pos);
	if (span.length > 0) {
		text += std::format("+{}", span.length);
	}
	return text;
}

/// @brief @p row as a call line writes it: `clip.row`, or `clip:pitch` for a pitch with no row.
[[nodiscard]] inline std::string describe(const project::RowAddress& row) {
	if (const auto* pitch = std::get_if<project::PitchRow>(&row)) {
		return std::format("{}:p{}", std::to_underlying(pitch->clip), pitch->pitch);
	}
	const auto& address = std::get<project::NoteRowAddress>(row);
	return std::format("{}.{}", std::to_underlying(address.clip), std::to_underlying(address.row));
}

/// @brief @p notes as a call line writes them: each span, space-separated.
[[nodiscard]] inline std::string describe(std::span<const project::NoteSpan> notes) {
	std::string text;
	for (const project::NoteSpan& span : notes) {
		text += (text.empty() ? "" : " ") + describe(span);
	}
	return text;
}

/// @brief How a change moves its param, as a call line writes it: `+n`, or `=divisor/steps` outright.
template <typename Change>
[[nodiscard]] std::string describe_change(const Change& change) {
	if (change.iterance.has_value()) {
		return std::format("={}/{}", change.iterance->divisor, change.iterance->steps.to_ulong());
	}
	return std::format("{:+}{}", change.offset, change.through_custom ? "" : " presets");
}

/// @brief A recording `bind::NoteEdits`: every call is a line in `calls`; reads answer from the maps.
struct RecordingNoteEdits final : bind::NoteEdits {
	mutable std::vector<std::string> calls;
	std::map<project::NoteSpan, uint8_t> velocities;
	std::map<project::NoteSpan, uint8_t> probabilities;
	std::map<project::NoteSpan, project::Iterance> iterances;
	std::map<project::NoteSpan, project::FillMode> fills;
	std::map<project::RowAddress, uint8_t> row_probabilities;
	std::map<project::RowAddress, project::Iterance> row_iterances;
	std::map<project::RowAddress, project::FillMode> row_fills;
	std::map<project::RowAddress, project::SequenceDirection> row_directions;

	[[nodiscard]] std::optional<uint8_t> velocity(project::NoteSpan notes) const override {
		calls.push_back("velocity " + describe(notes));
		return find(velocities, notes);
	}
	[[nodiscard]] std::optional<uint8_t> probability(project::NoteSpan notes) const override {
		calls.push_back("probability " + describe(notes));
		return find(probabilities, notes);
	}
	[[nodiscard]] std::optional<project::Iterance> iterance(project::NoteSpan notes) const override {
		calls.push_back("iterance " + describe(notes));
		return find(iterances, notes);
	}
	[[nodiscard]] std::optional<project::FillMode> fill(project::NoteSpan notes) const override {
		calls.push_back("fill " + describe(notes));
		return find(fills, notes);
	}
	void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) override {
		std::string line = std::format("change_notes {}", param_name(change.param));
		for (const project::NoteSpan& span : notes) {
			line += " " + describe(span);
		}
		calls.push_back(line + " " + describe_change(change));
	}
	[[nodiscard]] std::optional<uint8_t> row_probability(project::RowAddress row) const override {
		calls.push_back("row_probability " + describe(row));
		return find(row_probabilities, row);
	}
	[[nodiscard]] std::optional<project::Iterance> row_iterance(project::RowAddress row) const override {
		calls.push_back("row_iterance " + describe(row));
		return find(row_iterances, row);
	}
	[[nodiscard]] std::optional<project::FillMode> row_fill(project::RowAddress row) const override {
		calls.push_back("row_fill " + describe(row));
		return find(row_fills, row);
	}
	[[nodiscard]] std::optional<project::SequenceDirection> row_direction(project::RowAddress row) const override {
		calls.push_back("row_direction " + describe(row));
		return find(row_directions, row);
	}
	void change_row(project::RowAddress row, project::RowParamChange change) override {
		calls.push_back(
		    std::format("change_row {} {} {}", row_param_name(change.param), describe(row), describe_change(change)));
	}
	void set_row_direction(project::RowAddress row, project::SequenceDirection direction) override {
		calls.push_back(std::format("set_row_direction {} {}", describe(row), project::to_string(direction)));
	}

private:
	template <typename Key, typename Value>
	[[nodiscard]] static std::optional<Value> find(const std::map<Key, Value>& map, const Key& key) {
		const auto it = map.find(key);
		return it != map.end() ? std::optional{it->second} : std::nullopt;
	}
	[[nodiscard]] static std::string_view param_name(project::NoteParam param) {
		switch (param) {
		case project::NoteParam::VELOCITY:
			return "VELOCITY";
		case project::NoteParam::PROBABILITY:
			return "PROBABILITY";
		case project::NoteParam::ITERANCE:
			return "ITERANCE";
		case project::NoteParam::FILL:
			return "FILL";
		}
		return "?";
	}
	[[nodiscard]] static std::string_view row_param_name(project::RowParam param) {
		switch (param) {
		case project::RowParam::PROBABILITY:
			return "PROBABILITY";
		case project::RowParam::ITERANCE:
			return "ITERANCE";
		case project::RowParam::FILL:
			return "FILL";
		}
		return "?";
	}
};

/// @brief A recording `bind::NoteRowEdits`: every call is a line in `calls`; `create_row` answers from `made_rows`.
struct RecordingNoteRowEdits final : bind::NoteRowEdits {
	std::vector<std::string> calls;
	std::map<project::PitchRow, project::NoteRowAddress> made_rows;

	void change_length(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("change_length {} {:+}", describe(row), offset));
	}
	void rotate(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("rotate {} {:+}", describe(row), offset));
	}
	void change_euclidean_events(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("change_euclidean_events {} {:+}", describe(row), offset));
	}
	void change_note_repeat(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("change_note_repeat {} {:+}", describe(row), offset));
	}
	std::optional<project::NoteRowAddress> create_row(project::PitchRow at) override {
		calls.push_back("create_row " + describe(project::RowAddress{at}));
		const auto it = made_rows.find(at);
		return it != made_rows.end() ? std::optional{it->second} : std::nullopt;
	}
	void mute_pad(project::RowAddress row) override { calls.push_back("mute_pad " + describe(row)); }
	void scroll_rows(project::ClipAddress clip, int32_t rows) override {
		calls.push_back(std::format("scroll_rows {} {:+}", clip.clip_id, rows));
	}
};

/// @brief A recording `bind::NoteWrites`: every call is a line in `calls`; each answers from its public field.
struct RecordingNoteWrites final : bind::NoteWrites {
	std::vector<std::string> calls;
	std::optional<bind::PlacedNote> placed; ///< what `place` answers
	bool written = true;                    ///< what `remove`, `set_tail`, `change_lengths` and `nudge` answer
	std::optional<bind::MovedNotes> moved;  ///< what `move_by_semitone` and `ride_scroll` answer

	std::optional<bind::PlacedNote> place(project::RowAddress row, uint32_t pos, uint32_t length,
	                                      std::optional<uint8_t> velocity) override {
		calls.push_back(std::format("place {}@{}+{} v{}", describe(row), pos, length,
		                            velocity.has_value() ? std::format("{}", *velocity) : std::string{"-"}));
		return placed;
	}
	bool remove(project::NoteSpan notes) override {
		calls.push_back("remove " + describe(notes));
		return written;
	}
	bool set_tail(project::NoteSpan note, uint32_t end) override {
		calls.push_back(std::format("set_tail {} {}", describe(note), end));
		return written;
	}
	bool change_lengths(std::span<const project::NoteSpan> notes, int32_t squares) override {
		calls.push_back(std::format("change_lengths {} {:+}", describe(notes), squares));
		return written;
	}
	bool nudge(std::span<const project::NoteSpan> notes, int32_t offset) override {
		calls.push_back(std::format("nudge {} {:+}", describe(notes), offset));
		return written;
	}
	std::optional<bind::MovedNotes> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) override {
		calls.push_back(std::format("move_by_semitone {} {:+}", describe(notes), offset));
		return moved;
	}
	std::optional<bind::MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                            int32_t rows) override {
		calls.push_back(std::format("ride_scroll {} {} {:+}", describe(notes), clip.clip_id, rows));
		return moved;
	}
};

/// @brief A recording `bind::ClipCommands`: every call is a line in `calls`; each answers `done`.
struct RecordingClipCommands final : bind::ClipCommands {
	std::vector<std::string> calls;
	bool done = true; ///< what `transpose_key`, `save_kit_row` and `double_length` answer

	bool transpose_key(project::ClipAddress clip, int32_t offset) override {
		calls.push_back(std::format("transpose_key {} {:+}", clip.clip_id, offset));
		return done;
	}
	bool save_kit_row(project::NoteRowAddress row) override {
		calls.push_back("save_kit_row " + describe(project::RowAddress{row}));
		return done;
	}
	void learn_mute_pad(project::RowAddress row, bool on) override {
		calls.push_back(std::format("learn_mute_pad {} {}", describe(row), on ? "on" : "off"));
	}
	void learn_audition_pad(project::RowAddress row, bool on) override {
		calls.push_back(std::format("learn_audition_pad {} {}", describe(row), on ? "on" : "off"));
	}
	void stop_quantize(project::ClipAddress clip) override {
		calls.push_back(std::format("stop_quantize {}", clip.clip_id));
	}
	bool double_length(project::ClipAddress clip) override {
		calls.push_back(std::format("double_length {}", clip.clip_id));
		return done;
	}
};

/// @brief A fake `bind::ArrangementRows`: every read answers from its public field; `instances` from `instances_by`,
///        those overlapping the range asked.
struct FakeArrangementRows final : bind::ArrangementRows {
	std::vector<bind::ArrangementTrack> track_list;
	std::map<project::TrackId, std::vector<bind::ArrangementInstance>> instances_by;
	std::optional<int32_t> position;
	std::optional<int32_t> playback_start;
	int32_t length_ticks = 0;
	uint32_t zoom_limit = 0;
	bind::ArrangementNavigation nav{};
	std::array<std::optional<project::TrackId>, bind::kArrangementRowsOnScreen> rows{};
	bool soloing = false;
	bool vu = false;

	[[nodiscard]] std::vector<bind::ArrangementTrack> tracks() const override { return track_list; }
	[[nodiscard]] std::optional<bind::ArrangementTrackStatus> track_status(project::TrackId track) const override {
		const auto it = std::ranges::find(track_list, track, &bind::ArrangementTrack::track);
		if (it == track_list.end()) {
			return std::nullopt;
		}
		return bind::ArrangementTrackStatus{.muted = it->muted, .soloing = it->soloing, .recording = it->recording};
	}
	[[nodiscard]] std::vector<bind::ArrangementInstance> instances(project::TrackId track, int32_t from,
	                                                               int32_t to) const override {
		std::vector<bind::ArrangementInstance> list;
		if (const auto it = instances_by.find(track); it != instances_by.end()) {
			for (const bind::ArrangementInstance& instance : it->second) {
				if (instance.pos < to && instance.pos + instance.length > from) {
					list.push_back(instance);
				}
			}
		}
		return list;
	}
	[[nodiscard]] std::optional<int32_t> play_position() const override { return position; }
	[[nodiscard]] std::optional<int32_t> arrangement_playback_start() const override { return playback_start; }
	[[nodiscard]] std::optional<project::TrackId> track_at(int32_t place) const override {
		if (track_list.empty()) {
			return std::nullopt;
		}
		return place >= 0 && static_cast<size_t>(place) < track_list.size()
		           ? track_list[static_cast<size_t>(place)].track
		           : track_list.front().track;
	}
	[[nodiscard]] int32_t length() const override { return length_ticks; }
	[[nodiscard]] uint32_t max_zoom() const override { return zoom_limit; }
	[[nodiscard]] bind::ArrangementNavigation navigation() const override { return nav; }
	[[nodiscard]] std::array<std::optional<project::TrackId>, bind::kArrangementRowsOnScreen>
	rows_on_screen() const override {
		return rows;
	}
	[[nodiscard]] bool any_soloing() const override { return soloing; }
	[[nodiscard]] bool vu_meter() const override { return vu; }
};

/// @brief A recording `bind::ArrangementScroll`: every write is a line in `calls`; with `rows` set, a navigation
///        written is what it reads back.
struct RecordingArrangementScroll final : bind::ArrangementScroll {
	std::vector<std::string> calls;
	bool follow = false;
	FakeArrangementRows* rows = nullptr; ///< the fake whose navigation a write moves, if any

	void set_navigation(bind::ArrangementNavigation navigation) override {
		calls.push_back(
		    std::format("set_navigation {} {} {}", navigation.x_scroll, navigation.x_zoom, navigation.y_scroll));
		if (rows != nullptr) {
			rows->nav = navigation;
		}
	}
	[[nodiscard]] bool follow_mode() const override { return follow; }
	void set_follow_mode(bool on) override {
		calls.push_back(std::format("set_follow_mode {}", on ? "on" : "off"));
		follow = on;
	}
};

/// @brief A recording `bind::ArrangementEdits`: every call is a line in `calls`, tracks, instances and clips by id
///        (`-` for none); `refusal`, when set, is what every call answers; otherwise an add answers `next_instance` and
///        a clip-making call `next_clip`.
struct RecordingArrangementEdits final : bind::ArrangementEdits {
	std::vector<std::string> calls;
	std::optional<bind::EditRefusal> refusal;
	project::InstanceId next_instance{1};
	project::ClipId next_clip{1};

	std::expected<project::InstanceId, bind::EditRefusal>
	add_instance(bind::InstancePlace at, std::optional<project::ClipId> clip, int32_t length) override {
		calls.push_back(
		    std::format("add_instance {}@{} {} +{}", std::to_underlying(at.track), at.pos, id_text(clip), length));
		return answer(next_instance);
	}
	std::expected<void, bind::EditRefusal> remove_instance(project::TrackId track, project::InstanceId id) override {
		calls.push_back(std::format("remove_instance {}.{}", std::to_underlying(track), std::to_underlying(id)));
		return answer();
	}
	std::expected<void, bind::EditRefusal> resize_instance(project::TrackId track, project::InstanceId id,
	                                                       int32_t length) override {
		calls.push_back(
		    std::format("resize_instance {}.{} {}", std::to_underlying(track), std::to_underlying(id), length));
		return answer();
	}
	std::expected<void, bind::EditRefusal> move_instance(project::TrackId track, project::InstanceId id,
	                                                     bind::InstancePlace to) override {
		calls.push_back(std::format("move_instance {}.{} {}@{}", std::to_underlying(track), std::to_underlying(id),
		                            std::to_underlying(to.track), to.pos));
		return answer();
	}
	std::expected<void, bind::EditRefusal> set_instance_clip(project::TrackId track, project::InstanceId id,
	                                                         std::optional<project::ClipId> clip) override {
		calls.push_back(std::format("set_instance_clip {}.{} {}", std::to_underlying(track), std::to_underlying(id),
		                            id_text(clip)));
		return answer();
	}
	std::expected<project::ClipId, bind::EditRefusal> clone_to_white(project::TrackId track,
	                                                                 project::InstanceId id) override {
		calls.push_back(std::format("clone_to_white {}.{}", std::to_underlying(track), std::to_underlying(id)));
		return answer(next_clip);
	}
	std::expected<project::ClipId, bind::EditRefusal> give_clip(project::TrackId track,
	                                                            project::InstanceId id) override {
		calls.push_back(std::format("give_clip {}.{}", std::to_underlying(track), std::to_underlying(id)));
		return answer(next_clip);
	}
	std::expected<project::ClipAddress, bind::EditRefusal>
	move_to_session(project::TrackId track, project::InstanceId id, uint8_t row) override {
		calls.push_back(
		    std::format("move_to_session {}.{} row {}", std::to_underlying(track), std::to_underlying(id), row));
		return answer(project::ClipAddress{.clip_id = static_cast<uint32_t>(next_clip)});
	}
	std::expected<void, bind::EditRefusal> shift_time(int32_t from, int32_t amount) override {
		calls.push_back(std::format("shift_time {} {:+}", from, amount));
		return answer();
	}
	void clear_arrangement() override { calls.push_back("clear_arrangement"); }
	void focus_instance(project::TrackId track, project::InstanceId id) override {
		calls.push_back(std::format("focus_instance {}.{}", std::to_underlying(track), std::to_underlying(id)));
	}
	void end_hold() override { calls.push_back("end_hold"); }

private:
	[[nodiscard]] static std::string id_text(std::optional<project::ClipId> clip) {
		return clip ? std::format("{}", std::to_underlying(*clip)) : std::string{"-"};
	}
	template <typename T>
	[[nodiscard]] std::expected<T, bind::EditRefusal> answer(T value) const {
		if (refusal) {
			return std::unexpected{*refusal};
		}
		return value;
	}
	[[nodiscard]] std::expected<void, bind::EditRefusal> answer() const {
		if (refusal) {
			return std::unexpected{*refusal};
		}
		return {};
	}
};

/// @brief A recording `bind::TrackAudition`: every call is a line in `calls`, the track by its id.
struct RecordingTrackAudition final : bind::TrackAudition {
	std::vector<std::string> calls;

	void begin_audition(project::TrackId track) override {
		calls.push_back(std::format("begin_audition {}", std::to_underlying(track)));
	}
	void end_audition(project::TrackId track) override {
		calls.push_back(std::format("end_audition {}", std::to_underlying(track)));
	}
	void point_knobs(project::TrackId track) override {
		calls.push_back(std::format("point_knobs {}", std::to_underlying(track)));
	}
};

} // namespace deluge::ui::scenes::spec
