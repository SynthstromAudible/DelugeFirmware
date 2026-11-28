#include "project/note_codec.h"

#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/timeline_limits.h"
#include "serialization/tree.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::project {
namespace {

using serialization::Value;

/// Chars a note takes in the current form: pos 8, length 8, velocity 2, lift 2, probability 2, iterance 4, fill 2.
constexpr std::size_t kSplitProbabilityWidth = 28;
/// Chars a note takes in the lift form: pos 8, length 8, velocity 2, lift 2, probability 2.
constexpr std::size_t kLiftWidth = 22;
/// The first firmware that wrote the current form.
constexpr FirmwareVersion kSplitProbabilitySince = FirmwareVersion::community({.major = 1, .minor = 3, .patch = 0});
/// The velocity a note takes when its file gives none or one out of range.
constexpr uint8_t kDefaultVelocity = 64;
constexpr uint8_t kMaxVelocity = 127;

/// The value @p digits spell, as the firmware's fixed-length hex reader makes it: each char shifts the value 4 left and
/// ORs in `c - 55` from `A` up, `c - 48` below, with no check on the char.
uint32_t hex_value(std::string_view digits) {
	uint32_t value = 0;
	for (const char c : digits) {
		const auto code = static_cast<unsigned char>(c);
		const auto nibble = static_cast<char>(code >= 'A' ? code - 55 : code - 48);
		value = (value << 4) | static_cast<uint32_t>(static_cast<int32_t>(nibble));
	}
	return value;
}

/// The note one record holds, before the clamps. A lift-form record's probability byte also names its fill and iterance
/// preset, as files before community 1.3 stored them.
DocNote read_record(std::string_view record, bool lift_form) {
	DocNote note{.pos = static_cast<int32_t>(hex_value(record.substr(0, 8))),
	             .length = static_cast<int32_t>(hex_value(record.substr(8, 8))),
	             .velocity = static_cast<uint8_t>(hex_value(record.substr(16, 2))),
	             .probability = static_cast<uint8_t>(hex_value(record.substr(20, 2))),
	             .iterance = kIteranceOff.packed(),
	             .fill = std::to_underlying(FillMode::OFF),
	             .lift = static_cast<uint8_t>(hex_value(record.substr(18, 2)))};
	if (!lift_form) {
		note.iterance = Iterance::from_packed(static_cast<int32_t>(hex_value(record.substr(22, 4)))).packed();
		note.fill = static_cast<uint8_t>(hex_value(record.substr(26, 2)));
		return note;
	}
	if (note.probability == kLegacyFillProbability || note.probability == kLegacyNotFillProbability) {
		note.fill =
		    std::to_underlying(note.probability == kLegacyFillProbability ? FillMode::FILL : FillMode::NOT_FILL);
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	else if (note.probability > kProbabilityValueCount
	         && note.probability <= kProbabilityValueCount + kIterancePresetCount) {
		note.iterance = iterance_of_legacy_probability(note.probability).packed();
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	return note;
}

/// Apply the clamps that do not depend on the note before: lift, length, velocity, probability and fill.
void clamp(DocNote& note) {
	if (note.lift == 0 || note.lift > kMaxVelocity) {
		note.lift = kDefaultLift;
	}
	note.length = std::max(note.length, int32_t{1});
	if (note.velocity == 0 || note.velocity > kMaxVelocity) {
		note.velocity = kDefaultVelocity;
	}
	const int32_t chance = note.probability & ~kFollowPreviousProbability;
	if (chance > kProbabilityValueCount || note.probability >= (kProbabilityValueCount | kFollowPreviousProbability)) {
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	if (note.fill > std::to_underlying(FillMode::FILL)) {
		note.fill = std::to_underlying(FillMode::OFF);
	}
}

/// Whether a note at @p pos of @p length may follow a note that ended at @p min_pos.
bool fits(int32_t pos, int32_t length, int32_t min_pos) {
	return pos >= min_pos && pos <= kMaxSequenceLength - length;
}

/// The notes of the hex string @p text: whole records of @p width chars after `0x`; a short tail is ignored.
void read_hex(const std::string& text, std::size_t width, std::vector<DocNote>& notes) {
	if (!text.starts_with("0x")) {
		return;
	}
	int32_t min_pos = 0;
	for (std::size_t at = 2; at + width <= text.size(); at += width) {
		DocNote note = read_record(std::string_view{text}.substr(at, width), width == kLiftWidth);
		clamp(note);
		if (!fits(note.pos, note.length, min_pos)) {
			continue;
		}
		min_pos = note.pos + note.length;
		notes.push_back(note);
	}
}

/// The notes of the oldest form, a list of `<note velocity pos length>`: each takes the defaults it lacks, its pos
/// rises to the end of the note before, and it plays always, with no iterance or fill. The firmware reads this form
/// unsigned and its velocity as a byte, so a negative pos drops the note and a velocity wraps before it is clamped.
void read_list(const Value& list, std::vector<DocNote>& notes) {
	uint32_t min_pos = 0;
	for (const Value* element : serialization::elements_named(list, "note")) {
		if (!element->isMap()) {
			continue;
		}
		const auto velocity =
		    static_cast<uint8_t>(serialization::int_of(element->find("velocity")).value_or(kDefaultVelocity));
		const uint32_t pos =
		    std::max(static_cast<uint32_t>(serialization::int_of(element->find("pos")).value_or(0)), min_pos);
		const uint32_t length =
		    std::max(static_cast<uint32_t>(serialization::int_of(element->find("length")).value_or(1)), uint32_t{1});
		if (pos > static_cast<uint32_t>(kMaxSequenceLength) - length) {
			continue;
		}
		min_pos = pos + length;
		notes.push_back({.pos = static_cast<int32_t>(pos),
		                 .length = static_cast<int32_t>(length),
		                 .velocity = std::clamp(velocity, uint8_t{1}, kMaxVelocity),
		                 .probability = static_cast<uint8_t>(kProbabilityValueCount),
		                 .iterance = kIteranceOff.packed(),
		                 .fill = std::to_underlying(FillMode::OFF),
		                 .lift = kDefaultLift});
	}
}

} // namespace

std::vector<DocNote> decode_notes(const Value& row_element, const FirmwareVersion& firmware) {
	std::vector<DocNote> notes;
	if (!row_element.isMap()) {
		return notes;
	}
	const Value* lift_form = firmware < kSplitProbabilitySince ? row_element.find("noteDataWithLift") : nullptr;
	const Value* hex = lift_form != nullptr ? lift_form : row_element.find("noteDataWithSplitProb");
	if (const std::string* text = serialization::text_of(hex)) {
		read_hex(*text, lift_form != nullptr ? kLiftWidth : kSplitProbabilityWidth, notes);
	}
	if (const Value* list = row_element.find("notes")) {
		read_list(*list, notes);
	}
	return notes;
}

} // namespace deluge::project
