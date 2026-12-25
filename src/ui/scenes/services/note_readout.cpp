#include "ui/scenes/services/note_readout.h"

#include "base/notify/notice_queue.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::ui::scenes::services {

void NoteReadout::show(std::string_view text, ReadoutKind kind) {
	token_ = base::notify::notice_popup(text, popup_type_of(kind), /*persistent=*/true);
	kind_ = kind;
}

void NoteReadout::show(uint16_t string_id, ReadoutKind kind) {
	token_ = base::notify::notice_popup(string_id, popup_type_of(kind), /*persistent=*/true);
	kind_ = kind;
}

void NoteReadout::own(base::notify::PopupToken token) {
	if (token != 0) {
		token_ = token;
		kind_ = ReadoutKind::General;
	}
}

bool NoteReadout::up() const {
	return base::notify::popup_up(token_);
}

std::optional<ReadoutKind> NoteReadout::kind() const {
	return up() ? std::optional{kind_} : std::nullopt;
}

bool NoteReadout::param_showing() const {
	return showing(ReadoutKind::Probability) || showing(ReadoutKind::Iterance) || showing(ReadoutKind::Fill);
}

std::optional<project::NoteParam> NoteReadout::probability_or_iterance(int32_t offset) const {
	const bool probability_up = showing(ReadoutKind::Probability);
	const bool iterance_up = showing(ReadoutKind::Iterance);
	if (probability_up || (!iterance_up && offset < 0)) {
		return project::NoteParam::PROBABILITY;
	}
	if (iterance_up || offset > 0) {
		return project::NoteParam::ITERANCE;
	}
	return std::nullopt;
}

std::optional<project::RowParam> NoteReadout::row_probability_or_iterance(int32_t offset) const {
	const std::optional<project::NoteParam> param = probability_or_iterance(offset);
	if (!param.has_value()) {
		return std::nullopt;
	}
	return *param == project::NoteParam::PROBABILITY ? project::RowParam::PROBABILITY : project::RowParam::ITERANCE;
}

void NoteReadout::show_probability(int32_t probability, bool latched) {
	// a latched probability's value is its low seven bits; each step is 5 %
	const int32_t percent = (probability > project::kProbabilityValueCount ? probability & 127 : probability) * 5;
	show("Probability " + deluge::base::text::int_text(percent) + (latched ? "% latching" : "%"),
	     ReadoutKind::Probability);
}

void NoteReadout::show_iterance(project::Iterance iterance) {
	std::array<char, 29> buffer{};
	(void)project::format_preset(iterance.preset_index(), buffer, "Iterance: ", " of ", project::Iterance::Label::LONG);
	show(std::string_view{buffer.data()}, ReadoutKind::Iterance);
}

void NoteReadout::show_fill(int32_t fill) {
	std::string_view word = "OFF";
	if (fill == std::to_underlying(project::FillMode::FILL)) {
		word = "FILL";
	}
	else if (fill == std::to_underlying(project::FillMode::NOT_FILL)) {
		word = "NOT FILL";
	}
	show(word, ReadoutKind::Fill);
}

} // namespace deluge::ui::scenes::services
