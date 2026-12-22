#pragma once

/// @file
/// @brief Recording fakes of the note-editing and arrangement ports, for the scenes' specs: each records every call as
///        a line and answers reads from public maps and fields.

#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/iterance.h"
#include "project/keyboard_state.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/drum_creator.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/services/note_edit_session.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import deluge.music.core;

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
	bind::SeenVelocity turn_velocity(std::span<const project::NoteSpan> notes, int32_t offset,
	                                 bind::TurnWrite write) override {
		record_notes(notes, {.param = project::NoteParam::VELOCITY, .offset = offset}, write);
		return std::nullopt;
	}
	std::optional<bind::TurnValue> change_notes(std::span<const project::NoteSpan> notes,
	                                            project::NoteParamChange change, bind::TurnWrite write) override {
		record_notes(notes, change, write);
		return std::nullopt;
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
	std::expected<std::optional<bind::TurnValue>, bind::ErrorCode>
	change_row(project::RowAddress row, project::RowParamChange change, bind::TurnWrite write) override {
		calls.push_back(std::format("change_row {} {} {}{}", row_param_name(change.param), describe(row),
		                            describe_change(change), write_name(write)));
		return std::optional<bind::TurnValue>{};
	}
	void set_row_direction(project::RowAddress row, project::SequenceDirection direction) override {
		calls.push_back(std::format("set_row_direction {} {}", describe(row), project::to_string(direction)));
	}

private:
	/// @return " read" or " change", the tail of a turn's line.
	[[nodiscard]] static std::string_view write_name(bind::TurnWrite write) {
		return write == bind::TurnWrite::Change ? " change" : " read";
	}
	void record_notes(std::span<const project::NoteSpan> notes, const project::NoteParamChange& change,
	                  bind::TurnWrite write) {
		std::string line = std::format("change_notes {}", param_name(change.param));
		for (const project::NoteSpan& span : notes) {
			line += " " + describe(span);
		}
		calls.push_back(line + " " + describe_change(change) + std::string{write_name(write)});
	}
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
	bind::RowScroll scrolled; ///< what `scroll_rows` answers

	bind::RowEditRead<int32_t> change_length(project::RowAddress row, int32_t offset, uint32_t /*now_ms*/) override {
		calls.push_back(std::format("change_length {} {:+}", describe(row), offset));
		return std::nullopt;
	}
	bind::RowEditRead<int32_t> rotate(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("rotate {} {:+}", describe(row), offset));
		return std::nullopt;
	}
	bind::RowEditRead<bind::EventsTurn> change_euclidean_events(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("change_euclidean_events {} {:+}", describe(row), offset));
		return std::nullopt;
	}
	bind::RowEditRead<int32_t> change_note_repeat(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("change_note_repeat {} {:+}", describe(row), offset));
		return std::nullopt;
	}
	bind::RowEditRead<project::NoteRowAddress> create_row(project::PitchRow at) override {
		calls.push_back("create_row " + describe(project::RowAddress{at}));
		const auto it = made_rows.find(at);
		return it != made_rows.end() ? std::optional{it->second} : std::nullopt;
	}
	void mute_pad(project::RowAddress row) override { calls.push_back("mute_pad " + describe(row)); }
	bind::RowScroll scroll_rows(project::ClipAddress clip, int32_t rows) override {
		calls.push_back(std::format("scroll_rows {} {:+}", clip.clip_id, rows));
		return scrolled;
	}
	void shift_colour(project::RowAddress row, int32_t offset) override {
		calls.push_back(std::format("shift_colour {} {:+}", describe(row), offset));
	}
};

/// @brief A recording `bind::NoteHolds`: every call is a line in `calls`.
struct RecordingNoteHolds final : bind::NoteHolds {
	std::vector<std::string> calls;

	void hold(const bind::HeldNotes& held) override {
		calls.push_back(std::format("hold {} y{} w{}{}", describe(held.notes), held.y, held.width,
		                            held.slot.has_value() ? std::format(" s{}", *held.slot) : std::string{}));
	}
	void release(uint8_t y, bool last) override {
		calls.push_back(std::format("release y{}{}", y, last ? " last" : ""));
	}
	void end_press(uint8_t y) override { calls.push_back(std::format("end_press y{}", y)); }
	void set_default_velocity(project::ClipAddress clip, uint8_t velocity) override {
		calls.push_back(std::format("default_velocity {} v{}", clip.clip_id, velocity));
	}
	void press_without_row(project::ClipAddress clip) override {
		calls.push_back(std::format("press_without_row {}", clip.clip_id));
	}
	bool note_after = true; ///< what `note_from` answers
	[[nodiscard]] bool note_from(project::NoteRowAddress /*row*/, uint32_t /*pos*/) const override {
		return note_after;
	}
};

/// @brief A recording `bind::AuditionVoices`: the sound and the screen are lines in `calls`; a hold and a selection
///        name row @p row in the session as the host does. Its facts and target answer from its public fields.
struct RecordingAuditionVoices final : bind::AuditionVoices {
	std::vector<std::string> calls;
	services::NoteEditSession* session = nullptr;
	project::RowAddress row{};
	bind::AuditionFacts answered_facts{};
	bind::AuditionTarget answered_target{.found = true};

	[[nodiscard]] bind::AuditionFacts facts(project::ClipAddress /*clip*/) const override { return answered_facts; }
	void prepare(project::ClipAddress /*clip*/, bool /*close_nudge*/) override {}
	bool make_active(project::ClipAddress /*clip*/) override { return true; }
	[[nodiscard]] bind::AuditionTarget target(project::ClipAddress /*clip*/, uint8_t /*y*/,
	                                          bool /*active*/) const override {
		return answered_target;
	}
	void range_follow(project::ClipAddress /*clip*/, uint8_t y) override {
		calls.push_back(std::format("range y{}", y));
	}
	void record(project::ClipAddress /*clip*/, uint8_t y, std::optional<uint8_t> velocity, bool /*early*/) override {
		calls.push_back(std::format("record y{} {}", y, velocity ? "on" : "off"));
	}
	void hold(project::ClipAddress /*clip*/, uint8_t y) override {
		if (session != nullptr) {
			session->audition_press(y, row);
		}
	}
	void select(project::ClipAddress /*clip*/, uint8_t y) override {
		if (session != nullptr) {
			session->select_row(y, row);
		}
	}
	void let_go(project::ClipAddress /*clip*/, uint8_t /*y*/, bool /*forget*/) override {}
	void sound(project::ClipAddress /*clip*/, uint8_t y, uint8_t velocity, uint32_t /*sync_length*/) override {
		calls.push_back(std::format("sound y{} v{}", y, velocity));
	}
	void silence(project::ClipAddress /*clip*/, uint8_t y) override { calls.push_back(std::format("silence y{}", y)); }
	void preview(bool /*allowed*/) override {}
	void enter_auditioning() override {}
	void pressed(project::ClipAddress /*clip*/, uint8_t /*y*/, bool /*row_changed*/) override {}
	bind::ShownNote shown(project::ClipAddress /*clip*/, uint8_t y) override {
		calls.push_back(std::format("show y{}", y));
		return std::nullopt;
	}
	void auditions_ended() override { calls.push_back("ended"); }
	void close_row_edits() override {}
	void auditions_cancelled() override { calls.push_back("cancelled"); }
	void render_sidebar(uint32_t /*rows*/) override {}
};

/// @brief A recording `bind::NoteWrites`: every call is a line in `calls`; each answers from its public field.
struct RecordingNoteWrites final : bind::NoteWrites {
	std::vector<std::string> calls;
	std::optional<bind::PlacedNote> placed;  ///< what `place` answers
	bool written = true;                     ///< what `remove`, `set_tail`, `change_lengths` and `nudge` answer
	std::optional<bind::MovedNotes> moved;   ///< what `move_by_semitone` and `ride_scroll` answer
	std::optional<bind::SquareHold> pressed; ///< what `press_square` answers
	std::optional<uint32_t> tailed;          ///< what `press_tail` answers
	std::optional<bind::NoteShown> shown;    ///< the note `move_by_semitone` names
	/// The error `place`, `nudge`, `press_square` and `nudge_held` answer, and `move_by_semitone` reports
	std::optional<bind::ErrorCode> error;

	std::expected<std::optional<bind::PlacedNote>, bind::ErrorCode>
	place(project::RowAddress row, uint32_t pos, uint32_t length, std::optional<uint8_t> velocity) override {
		calls.push_back(std::format("place {}@{}+{} v{}", describe(row), pos, length,
		                            velocity.has_value() ? std::format("{}", *velocity) : std::string{"-"}));
		if (error) {
			return std::unexpected(*error);
		}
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
	std::expected<bool, bind::ErrorCode> nudge(std::span<const project::NoteSpan> notes, int32_t offset) override {
		calls.push_back(std::format("nudge {} {:+}", describe(notes), offset));
		if (error) {
			return std::unexpected(*error);
		}
		return written;
	}
	std::optional<bind::SemitoneMove> move_by_semitone(std::span<const project::NoteSpan> notes,
	                                                   int8_t offset) override {
		calls.push_back(std::format("move_by_semitone {} {:+}", describe(notes), offset));
		if (!moved && !shown && !error) {
			return std::nullopt;
		}
		return bind::SemitoneMove{.moved = moved, .shown = shown, .error = error};
	}
	std::optional<bind::MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                            int32_t rows) override {
		calls.push_back(std::format("ride_scroll {} {} {:+}", describe(notes), clip.clip_id, rows));
		return moved;
	}
	std::expected<std::optional<bind::SquareHold>, bind::ErrorCode>
	press_square(project::NoteRowAddress row, uint32_t start, uint32_t end, bool extend_previous) override {
		calls.push_back(std::format("press_square {} {}..{}{}", describe(project::RowAddress{row}), start, end,
		                            extend_previous ? " extend" : ""));
		if (error) {
			return std::unexpected(*error);
		}
		return pressed;
	}
	std::optional<uint32_t> press_tail(project::NoteRowAddress row, bool blurred, uint32_t pos, uint32_t length,
	                                   uint32_t square_start, uint32_t square_end) override {
		calls.push_back(std::format("press_tail {}{} {}+{} {}..{}", describe(project::RowAddress{row}),
		                            blurred ? " blurred" : "", pos, length, square_start, square_end));
		return tailed;
	}
	std::expected<bool, bind::ErrorCode> nudge_held(int32_t offset) override {
		calls.push_back(std::format("nudge_held {:+}", offset));
		if (error) {
			return std::unexpected(*error);
		}
		return written;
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
	void start_quantize(project::ClipAddress clip) override {
		calls.push_back(std::format("start_quantize {}", clip.clip_id));
	}
	bool stop_quantize(project::ClipAddress clip) override {
		calls.push_back(std::format("stop_quantize {}", clip.clip_id));
		return quantize_stops;
	}
	/// What `stop_quantize` answers.
	bool quantize_stops = true;
	bool open_note_editor(project::ClipAddress clip) override {
		calls.push_back(std::format("open_note_editor {}", clip.clip_id));
		return done;
	}
	void refresh_note_menu(bind::NoteMenuRefresh what) override {
		calls.push_back(std::format("refresh_note_menu {}", std::to_underlying(what)));
	}
	bool open_note_row_editor(project::ClipAddress clip, bool play_direction) override {
		calls.push_back(
		    std::format("open_note_row_editor {}{}", clip.clip_id, play_direction ? " play_direction" : ""));
		return done;
	}
	bind::DoubleResult double_length(project::ClipAddress clip) override {
		calls.push_back(std::format("double_length {}", clip.clip_id));
		if (done) {
			return {};
		}
		return std::unexpected{bind::DoubleFailure{.why = bind::DoubleRefusal::MaxLength}};
	}
};

/// @brief @p window as a call line writes it: `clip[start,end)`.
[[nodiscard]] inline std::string describe(const bind::ClipWindow& window) {
	return std::format("{}[{},{})", window.clip.clip_id, window.start, window.end);
}

/// @brief A recording `bind::NoteClipboard`: every call is a line in `calls`; the copies answer `copied`, the pastes
///        `pasted`, the reads the fields.
struct RecordingNoteClipboard final : bind::NoteClipboard {
	std::vector<std::string> calls;
	bind::CopyResult copied = bind::CopyResult::Copied;   ///< what the copies answer
	bind::PasteResult pasted = bind::PasteResult::Pasted; ///< what the pastes answer
	bool notes_held = false;                              ///< what `holds_notes` answers
	bool automation_held = false;                         ///< what `holds_automation` answers

	bind::CopyResult copy_notes(bind::ClipWindow window, bool selected_drum_only) override {
		calls.push_back(std::format("copy_notes {}{}", describe(window), selected_drum_only ? " drum" : ""));
		return copied;
	}
	bind::PasteResult paste_notes(bind::ClipWindow window, bool overwrite) override {
		calls.push_back(std::format("paste_notes {}{}", describe(window), overwrite ? "" : " on-top"));
		return pasted;
	}
	bind::CopyResult copy_automation(bind::ClipWindow window, uint8_t mod_encoder) override {
		calls.push_back(std::format("copy_automation {} knob {}", describe(window), mod_encoder));
		return copied;
	}
	bind::PasteResult paste_automation(bind::ClipWindow window, uint8_t mod_encoder) override {
		calls.push_back(std::format("paste_automation {} knob {}", describe(window), mod_encoder));
		return pasted;
	}
	[[nodiscard]] bool holds_notes() const override { return notes_held; }
	[[nodiscard]] bool holds_automation() const override { return automation_held; }
};
/// @brief A recording `bind::ClipEdits`: every call is a line in `calls`; each answers `done`, a made row `made`, a
///        flip `flipped` and a quantize turn `quantized`.
struct RecordingClipEdits final : bind::ClipEdits {
	std::vector<std::string> calls;
	bool done = true;                                 ///< what the calls that say whether they did it answer
	std::optional<bind::ScaleOutcome> scale_outcome;  ///< what the scale commands answer; none: `ran` as `done`
	project::NoteRowAddress made{};                   ///< the row `create_drum_row` answers it made, when `done`
	std::optional<project::KitRowId> flipped{};       ///< the kit row `flip_drum` answers
	std::vector<project::NoteRowAddress> quantized{}; ///< the rows `quantize` answers it changed

	bind::ScaleOutcome enter_scale_mode(project::ClipAddress clip, bind::ScaleEntry entry) override {
		calls.push_back(std::format("enter_scale_mode {} {}", clip.clip_id,
		                            entry.root_note ? std::to_string(*entry.root_note) : "-"));
		return scale_outcome.value_or(bind::ScaleOutcome{.ran = done});
	}
	bool exit_scale_mode(project::ClipAddress clip, bind::ScalePresentation) override {
		calls.push_back(std::format("exit_scale_mode {}", clip.clip_id));
		return done;
	}
	bool hold_scale_button(project::ClipAddress clip) override {
		calls.push_back(std::format("hold_scale_button {}", clip.clip_id));
		return done;
	}
	void release_scale_button() override { calls.push_back("release_scale_button"); }
	bind::ScaleOutcome root_from_row(project::ClipAddress clip, uint8_t y) override {
		calls.push_back(std::format("root_from_row {} {}", clip.clip_id, y));
		return scale_outcome.value_or(bind::ScaleOutcome{.ran = done});
	}
	bind::ScaleOutcome learn_user_scale(project::ClipAddress clip) override {
		calls.push_back(std::format("learn_user_scale {}", clip.clip_id));
		return scale_outcome.value_or(bind::ScaleOutcome{.ran = done});
	}
	bool change_root_note(project::ClipAddress clip, int8_t root) override {
		calls.push_back(std::format("change_root_note {} {}", clip.clip_id, root));
		return done;
	}
	bool cycle_scale() override {
		calls.push_back("cycle_scale");
		return done;
	}
	bool set_scale(music::ScaleChoice scale) override {
		calls.push_back(std::format("set_scale {}", music::choice_name(music::built_in_scales(), scale)));
		return done;
	}
	bool change_device(project::ClipAddress clip, project::TrackKind kind) override {
		calls.push_back(std::format("change_device {} {}", clip.clip_id, static_cast<int32_t>(kind)));
		return done;
	}
	std::expected<bool, bind::ErrorCode> add_kit_row(project::ClipAddress clip) override {
		calls.push_back(std::format("add_kit_row {}", clip.clip_id));
		return done;
	}
	void toggle_wrap_editing(project::ClipAddress clip, std::optional<project::RowAddress> row) override {
		calls.push_back(
		    std::format("toggle_wrap_editing {}{}", clip.clip_id, row.has_value() ? " " + describe(*row) : ""));
	}
	void set_affect_entire(project::ClipAddress clip, bool on) override {
		calls.push_back(std::format("set_affect_entire {} {}", clip.clip_id, on ? "on" : "off"));
	}
	void set_on_keyboard(project::ClipAddress clip, bool on) override {
		calls.push_back(std::format("set_on_keyboard {} {}", clip.clip_id, on ? "on" : "off"));
	}
	void set_on_automation(project::ClipAddress clip, bool on) override {
		calls.push_back(std::format("set_on_automation {} {}", clip.clip_id, on ? "on" : "off"));
	}
	void shift_colour(project::ClipAddress clip, int32_t offset) override {
		calls.push_back(std::format("shift_colour {} {:+}", clip.clip_id, offset));
	}
	void set_keyboard_state(project::ClipAddress clip, const project::KeyboardState&) override {
		calls.push_back(std::format("set_keyboard_state {}", clip.clip_id));
	}
	std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
	                                              std::optional<std::span<const project::NoteRowAddress>> rows,
	                                              int8_t amount, uint32_t square_ticks) override {
		std::string reached = rows ? "" : " all";
		for (const project::NoteRowAddress& row : rows.value_or(std::span<const project::NoteRowAddress>{})) {
			reached += " " + describe(project::RowAddress{row});
		}
		calls.push_back(std::format("quantize {}{} {:+} {}", clip.clip_id, reached, amount, square_ticks));
		return quantized;
	}
	bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset,
	                      bool in_octave) override {
		calls.push_back(std::format("transpose_screen {} {}-{} {:+}{}", clip.clip_id, start, end, offset,
		                            in_octave ? " octave" : ""));
		return done;
	}
	std::expected<bool, bind::ErrorCode> create_drum(project::NoteRowAddress row, project::DrumType type) override {
		calls.push_back(std::format("create_drum {} {}", describe(project::RowAddress{row}), drum_type_name(type)));
		return done;
	}
	std::expected<std::optional<project::NoteRowAddress>, bind::ErrorCode>
	create_drum_row(project::ClipAddress clip, bind::KitRowEnd end, project::DrumType type) override {
		calls.push_back(std::format("create_drum_row {} {} {}", clip.clip_id,
		                            end == bind::KitRowEnd::Lowest ? "lowest" : "highest", drum_type_name(type)));
		return done ? std::optional{made} : std::nullopt;
	}
	bool delete_kit_row(project::NoteRowAddress row) override {
		calls.push_back("delete_kit_row " + describe(project::RowAddress{row}));
		return done;
	}
	bind::RowSweep delete_unused_kit_rows(project::ClipAddress clip) override {
		calls.push_back(std::format("delete_unused_kit_rows {}", clip.clip_id));
		return sweep;
	}
	bind::RowSweep sweep = bind::RowSweep::Deleted; ///< What `delete_unused_kit_rows` answers.
	bool move_kit_row(project::NoteRowAddress row, int32_t rows) override {
		calls.push_back(std::format("move_kit_row {} {:+}", describe(project::RowAddress{row}), rows));
		return done;
	}
	bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto) override {
		calls.push_back(std::format("reorder_kit_row {} {}", describe(project::RowAddress{row}),
		                            describe(project::RowAddress{onto})));
		return done;
	}
	std::expected<std::optional<project::KitRowId>, bind::ErrorCode> flip_drum(project::NoteRowAddress row,
	                                                                           int8_t offset) override {
		calls.push_back(std::format("flip_drum {} {:+}", describe(project::RowAddress{row}), offset));
		return flipped;
	}
	void remove_drum(project::ClipAddress clip, project::KitRowId drum) override {
		calls.push_back(std::format("remove_drum {} k{}", clip.clip_id, std::to_underlying(drum)));
	}

private:
	[[nodiscard]] static const char* drum_type_name(project::DrumType type) {
		switch (type) {
		case project::DrumType::SOUND:
			return "sound";
		case project::DrumType::MIDI:
			return "midi";
		case project::DrumType::GATE:
			return "gate";
		}
		return "?";
	}
};

/// @brief A fake `bind::ArrangementRows`: every read answers from its public field; `instances` from `instances_by`,
///        those overlapping the range asked.
struct FakeArrangementRows final : bind::ArrangementRows {
	std::vector<bind::ArrangementTrack> track_list;
	std::map<project::TrackId, std::vector<bind::ArrangementInstance>> instances_by;
	std::optional<int32_t> position;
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
	[[nodiscard]] int32_t length() const override { return length_ticks; }
	[[nodiscard]] uint32_t max_zoom() const override { return zoom_limit; }
	[[nodiscard]] bind::ArrangementNavigation navigation() const override { return nav; }
	[[nodiscard]] std::array<std::optional<project::TrackId>, bind::kArrangementRowsOnScreen>
	rows_on_screen() const override {
		return rows;
	}
	[[nodiscard]] bool any_soloing() const override { return soloing; }
	[[nodiscard]] bool vu_meter() const override { return vu; }
	[[nodiscard]] bind::PadColour muted_tick_colour() const override { return {}; }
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
	std::optional<bind::ErrorCode> error; ///< when set, the error an add, clone, new clip or move to the session meets
	project::InstanceId next_instance{1};
	project::ClipId next_clip{1};

	std::expected<project::InstanceId, bind::InstanceRefusal>
	add_instance(bind::InstancePlace at, std::optional<project::ClipId> clip, int32_t length) override {
		calls.push_back(
		    std::format("add_instance {}@{} {} +{}", std::to_underlying(at.track), at.pos, id_text(clip), length));
		return instance_answer(next_instance);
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
	std::expected<project::ClipId, bind::InstanceRefusal> clone_to_white(project::TrackId track,
	                                                                     project::InstanceId id) override {
		calls.push_back(std::format("clone_to_white {}.{}", std::to_underlying(track), std::to_underlying(id)));
		return instance_answer(next_clip);
	}
	std::expected<project::ClipId, bind::InstanceRefusal> give_clip(project::TrackId track,
	                                                                project::InstanceId id) override {
		calls.push_back(std::format("give_clip {}.{}", std::to_underlying(track), std::to_underlying(id)));
		return instance_answer(next_clip);
	}
	std::expected<project::ClipAddress, bind::InstanceRefusal>
	move_to_session(project::TrackId track, project::InstanceId id, uint8_t row) override {
		calls.push_back(
		    std::format("move_to_session {}.{} row {}", std::to_underlying(track), std::to_underlying(id), row));
		return instance_answer(project::ClipAddress{.clip_id = static_cast<uint32_t>(next_clip)});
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
	template <typename T>
	[[nodiscard]] std::expected<T, bind::InstanceRefusal> instance_answer(T value) const {
		if (error.has_value()) {
			return std::unexpected{bind::InstanceRefusal{bind::EditRefusal::NothingThere, error}};
		}
		return answer(std::move(value));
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
	void end_knobs_stutter() override { calls.push_back("end_knobs_stutter"); }
	[[nodiscard]] bool knobs_stuttering() const override { return stuttering; }
	bool stuttering = false; ///< what `knobs_stuttering` answers
};

/// @brief A recording `bind::DrumCreator`: every call is a line in `calls`; `next_unused_drum` steps a drum id by the
///        offset, from none to 1; `create_drum` and `open` answer `done`.
struct RecordingDrumCreator final : bind::DrumCreator {
	mutable std::vector<std::string> calls; ///< `drum`, a read, records too
	bool done = true;

	[[nodiscard]] bool may_open() const override { return true; }

	[[nodiscard]] std::optional<project::KitRowId>
	next_unused_drum(project::ClipAddress, std::optional<project::KitRowId> from, int8_t offset) const override {
		const int32_t at = from ? static_cast<int32_t>(std::to_underlying(*from)) : 0;
		const int32_t next = std::max(0, at + offset);
		return next != 0 ? std::optional{project::KitRowId{static_cast<uint32_t>(next)}} : std::nullopt;
	}
	[[nodiscard]] bind::DrumShown drum(project::ClipAddress, std::optional<project::KitRowId> drum) const override {
		calls.push_back(drum ? std::format("show_drum {}", std::to_underlying(*drum)) : "show_drum none");
		return {.name = "NONE", .type = project::DrumType::SOUND};
	}
	void release(project::ClipAddress, int16_t y, std::optional<project::KitRowId> drum) override {
		calls.push_back(drum ? std::format("release y{} drum {}", y, std::to_underlying(*drum))
		                     : std::format("release y{}", y));
	}
	std::expected<bind::DrumMade, bind::ErrorCode> create_drum(project::ClipAddress, int16_t y,
	                                                           project::DrumType type) override {
		calls.push_back(std::format("create_drum y{} type {}", y, std::to_underlying(type)));
		if (error.has_value()) {
			return std::unexpected(*error);
		}
		return bind::DrumMade{.closes = done, .shown = made};
	}
	std::expected<std::optional<bind::DrumShown>, bind::ErrorCode> replace_drum(project::ClipAddress,
	                                                                            project::DrumType type) override {
		calls.push_back(std::format("replace_drum type {}", std::to_underlying(type)));
		if (error.has_value()) {
			return std::unexpected(*error);
		}
		return made;
	}
	/// The drum `create_drum` and `replace_drum` answer they made; none to answer none.
	std::optional<bind::DrumShown> made;
	/// The error `create_drum`, `replace_drum` and `flip_auditioned` answer; none to answer as told.
	std::optional<bind::ErrorCode> error;
	std::expected<bool, bind::ErrorCode> open(project::ClipAddress, int16_t y, bool record, bool quiet) override {
		calls.push_back(std::format("open y{}{}{}", y, record ? " record" : "", quiet ? " quiet" : ""));
		return done;
	}
	std::expected<bool, bind::ErrorCode> open_on_audition(project::ClipAddress, bool record) override {
		calls.push_back(record ? "open_on_audition record" : "open_on_audition");
		return done;
	}
	std::expected<std::optional<uint8_t>, bind::ErrorCode> flip_auditioned(project::ClipAddress,
	                                                                       int8_t offset) override {
		calls.push_back(std::format("flip_auditioned {:+}", offset));
		if (error.has_value()) {
			return std::unexpected(*error);
		}
		return flipped;
	}
	std::optional<uint8_t> flipped; ///< The pad row `flip_auditioned` answers.
	bool randomize(project::ClipAddress) override {
		calls.emplace_back("randomize");
		return randomizable;
	}
	bool randomizable = true;
	void delete_row(project::NoteRowAddress row, uint8_t y) override {
		calls.push_back(std::format("delete_row {} y={}", describe(project::RowAddress{row}), y));
	}
	void hold_mode(bind::KitRowMode mode, bool held) override {
		calls.push_back(
		    std::format("{} {}", mode == bind::KitRowMode::AddingRow ? "adding" : "dragging", held ? "on" : "off"));
	}
};

} // namespace deluge::ui::scenes::spec
