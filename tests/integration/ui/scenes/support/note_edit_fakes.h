#pragma once

/// @file
/// @brief Recording fakes of the note-editing ports, for the scenes' specs: each records every call as a line and
///        answers reads from public maps.

#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "ui/scenes/bind/ports/note_edits.h"

#include <cstdint>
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
[[nodiscard]] inline std::string describe(const project::RowTarget& row) {
	if (const auto* pitch = std::get_if<project::PitchRow>(&row)) {
		return std::format("{}:p{}", std::to_underlying(pitch->clip), pitch->pitch);
	}
	const auto& address = std::get<project::NoteRowAddress>(row);
	return std::format("{}.{}", std::to_underlying(address.clip), std::to_underlying(address.row));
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
	std::map<project::RowTarget, uint8_t> row_probabilities;
	std::map<project::RowTarget, project::Iterance> row_iterances;
	std::map<project::RowTarget, project::FillMode> row_fills;
	std::map<project::RowTarget, project::SequenceDirection> row_directions;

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
	[[nodiscard]] std::optional<uint8_t> row_probability(project::RowTarget row) const override {
		calls.push_back("row_probability " + describe(row));
		return find(row_probabilities, row);
	}
	[[nodiscard]] std::optional<project::Iterance> row_iterance(project::RowTarget row) const override {
		calls.push_back("row_iterance " + describe(row));
		return find(row_iterances, row);
	}
	[[nodiscard]] std::optional<project::FillMode> row_fill(project::RowTarget row) const override {
		calls.push_back("row_fill " + describe(row));
		return find(row_fills, row);
	}
	[[nodiscard]] std::optional<project::SequenceDirection> row_direction(project::RowTarget row) const override {
		calls.push_back("row_direction " + describe(row));
		return find(row_directions, row);
	}
	void change_row(project::RowTarget row, project::RowParamChange change) override {
		calls.push_back(
		    std::format("change_row {} {} {}", row_param_name(change.param), describe(row), describe_change(change)));
	}
	void set_row_direction(project::RowTarget row, project::SequenceDirection direction) override {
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

} // namespace deluge::ui::scenes::spec
