#include "project/note_codec.h"

#include "project/iterance.h"
#include "project/model_memory.h"
#include "project/note.h"
#include "project/note_probability.h"
#include "project/note_sequence.h"
#include "project/timeline_limits.h"
#include "serialization/tree.h"

import std.compat;
import deluge.serialization.version;
import deluge.serialization.value;

namespace deluge::project {
namespace {

using serialization::Value;

/// Chars a note takes in the current form: pos 8, length 8, velocity 2, lift 2, probability 2, iterance 4, fill 2.
constexpr std::size_t kSplitProbabilityWidth = 28;
/// Chars a note takes in the lift form: pos 8, length 8, velocity 2, lift 2, probability 2.
constexpr std::size_t kLiftWidth = 22;
/// The first firmware that wrote the current form.
constexpr serialization::version::FirmwareVersion kSplitProbabilitySince =
    serialization::version::FirmwareVersion::community({.major = 1, .minor = 3, .patch = 0});

/// The note one record holds, before normalise_notes. A lift-form record's probability byte also names its fill and
/// iterance preset, as files before community 1.3 stored them.
Note read_record(std::string_view record, bool lift_form) {
	Note note{.pos = static_cast<int32_t>(serialization::hex_value(record.substr(0, 8))),
	          .length = static_cast<int32_t>(serialization::hex_value(record.substr(8, 8))),
	          .velocity = static_cast<uint8_t>(serialization::hex_value(record.substr(16, 2))),
	          .probability = static_cast<uint8_t>(serialization::hex_value(record.substr(20, 2))),
	          .iterance = kIteranceOff,
	          .fill = std::to_underlying(FillMode::OFF),
	          .lift = static_cast<uint8_t>(serialization::hex_value(record.substr(18, 2)))};
	if (!lift_form) {
		note.iterance = Iterance::from_packed(static_cast<int32_t>(serialization::hex_value(record.substr(22, 4))));
		note.fill = static_cast<uint8_t>(serialization::hex_value(record.substr(26, 2)));
		return note;
	}
	if (note.probability == kLegacyFillProbability || note.probability == kLegacyNotFillProbability) {
		note.fill =
		    std::to_underlying(note.probability == kLegacyFillProbability ? FillMode::FILL : FillMode::NOT_FILL);
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	else if (note.probability > kProbabilityValueCount
	         && note.probability <= kProbabilityValueCount + kIterancePresetCount) {
		note.iterance = iterance_of_legacy_probability(note.probability);
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	return note;
}

/// Apply the rules that do not depend on the note before: lift, length, velocity, probability, iterance and fill.
void clamp(Note& note) {
	if (note.lift == 0 || note.lift > kMaxVelocity) {
		note.lift = kDefaultLift;
	}
	note.length = std::max(note.length, int32_t{1});
	if (note.velocity == 0 || note.velocity > kMaxVelocity) {
		note.velocity = kDefaultVelocity;
	}
	const int32_t chance = note.probability & ~kFollowPreviousProbability;
	// No chance at all (0, alone or following the previous roll) reads as always, as main does since #5385
	if (chance == 0 || chance > kProbabilityValueCount
	    || note.probability >= (kProbabilityValueCount | kFollowPreviousProbability)) {
		note.probability = static_cast<uint8_t>(kProbabilityValueCount);
	}
	note.iterance = Iterance::from_packed(note.iterance.packed());
	if (note.fill > std::to_underlying(FillMode::FILL)) {
		note.fill = std::to_underlying(FillMode::OFF);
	}
}

/// Whether a note at @p pos of @p length may follow a note that ended at @p min_pos, and ends within the longest
/// sequence. Its length is at least 1.
bool fits(int32_t pos, int32_t length, int32_t min_pos) {
	return pos >= min_pos && length <= kMaxSequenceLength && pos <= kMaxSequenceLength - length;
}

/// The notes of the hex string @p text: whole records of @p width chars after `0x`; a short tail is ignored.
void read_hex(const std::string& text, std::size_t width, std::vector<Note>& notes) {
	if (!text.starts_with("0x")) {
		return;
	}
	notes.reserve(notes.size() + (text.size() - 2) / width);
	for (std::size_t at = 2; at + width <= text.size(); at += width) {
		notes.push_back(read_record(std::string_view{text}.substr(at, width), width == kLiftWidth));
	}
}

/// The markers of a row's `noteAnchors`, `0x` then two hex digits per note, onto @p notes in order. Unless it holds one
/// per note, every note keeps the derived marker: a list that does not match the notes cannot say which is whose.
void read_anchors(const Value& row_element, std::vector<Note>& notes) {
	const std::string* text = serialization::text_of(row_element.find("noteAnchors"));
	if (text == nullptr || !text->starts_with("0x") || text->size() != 2 + 2 * notes.size()) {
		return;
	}
	for (std::size_t n = 0; n < notes.size(); n++) {
		const auto stored =
		    static_cast<uint8_t>(serialization::hex_value(std::string_view{*text}.substr(2 + 2 * n, 2)));
		notes[n].anchor = music::AnchorMarker::from_byte(static_cast<int8_t>(stored));
	}
}

/// The notes of the oldest form, a list of `<note velocity pos length>`: each takes the defaults it lacks, its velocity
/// clamped to 1..127, and plays always, with no iterance or fill. Its pos rises to the end of the note before (the
/// last of @p notes, whichever form held it).
void read_list(const Value& list, std::vector<Note>& notes) {
	for (const Value* element : serialization::elements_named(list, "note")) {
		if (!element->is_map()) {
			continue;
		}
		const int32_t min_pos = notes.empty() ? 0 : notes.back().pos + notes.back().length;
		const int64_t velocity = serialization::int_of(element->find("velocity")).value_or(kDefaultVelocity);
		const int64_t pos = serialization::int_of(element->find("pos")).value_or(0);
		const int64_t length = serialization::int_of(element->find("length")).value_or(1);
		const Note note{
		    .pos = static_cast<int32_t>(std::clamp<int64_t>(pos, min_pos, kMaxSequenceLength)),
		    .length = static_cast<int32_t>(std::clamp<int64_t>(length, 1, int64_t{kMaxSequenceLength} + 1)),
		    .velocity = static_cast<uint8_t>(std::clamp<int64_t>(velocity, 1, kMaxVelocity)),
		    .probability = static_cast<uint8_t>(kProbabilityValueCount),
		    .lift = kDefaultLift,
		};
		if (fits(note.pos, note.length, min_pos)) {
			notes.push_back(note);
		}
	}
}

} // namespace

void normalise_notes(std::vector<Note>& notes) {
	int32_t min_pos = 0;
	std::erase_if(notes, [&](Note& note) {
		clamp(note);
		if (!fits(note.pos, note.length, min_pos)) {
			return true;
		}
		min_pos = note.pos + note.length;
		return false;
	});
}

std::vector<Note> decode_notes(const Value& row_element, const serialization::version::FirmwareVersion& firmware) {
	std::vector<Note> notes;
	if (!row_element.is_map()) {
		return notes;
	}
	const Value* lift_form = firmware < kSplitProbabilitySince ? row_element.find("noteDataWithLift") : nullptr;
	const Value* hex = lift_form != nullptr ? lift_form : row_element.find("noteDataWithSplitProb");
	if (const std::string* text = serialization::text_of(hex)) {
		read_hex(*text, lift_form != nullptr ? kLiftWidth : kSplitProbabilityWidth, notes);
	}
	// Before normalising, which may drop a note: its marker goes with it.
	read_anchors(row_element, notes);
	normalise_notes(notes);
	if (const Value* list = row_element.find("notes")) {
		read_list(*list, notes);
	}
	return notes;
}

void normalise_notes(NoteSequence& notes) {
	std::vector<Note> flat(notes.begin(), notes.end());
	normalise_notes(flat);
	if (!notes.assign(flat)) {
		model_out_of_memory();
	}
}

uint32_t notes_fingerprint(const NoteSequence& notes) noexcept {
	NotesFingerprint fingerprint{notes.size()};
	for (const Note& note : notes) {
		fingerprint.add(note);
	}
	return fingerprint.value();
}

uint32_t notes_fingerprint(std::span<const Note> notes) noexcept {
	NotesFingerprint fingerprint{notes.size()};
	for (const Note& note : notes) {
		fingerprint.add(note);
	}
	return fingerprint.value();
}

} // namespace deluge::project
