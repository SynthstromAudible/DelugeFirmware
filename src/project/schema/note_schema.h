#pragma once

/// @file
/// @brief A note's schema: a closed record of its stored values, with the two packed members written as their parts
/// (the probability and its follow-previous flag; the iterance's divisor and steps).

#include "project/iterance.h"
#include "project/model_memory.h"
#include "project/note.h"
#include "project/note_probability.h"
#include "project/note_sequence.h"
#include "project/timeline_limits.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

import deluge.music.key_change;

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;

/// A note's fill condition, by FillMode.
inline constexpr std::array<std::string_view, 3> kFillWords{"off", "notFill", "fill"};
static_assert(kFillWords.size() == std::to_underlying(FillMode::FILL) + 1);

namespace note_detail {

/// The whole number @p in is on, clamped to @p rule (and noted when it was outside it).
[[nodiscard]] inline std::expected<int64_t, sch::LoadError::Kind>
read_clamped(const sch::ScalarRule& rule, sch::Reader& in, sch::WalkContext& context) {
	const std::optional<int64_t> value = in.integer();
	if (!value) {
		return std::unexpected(sch::LoadError::Kind::WrongType);
	}
	const int64_t held = std::clamp(*value, rule.min, rule.max);
	if (held != *value) {
		context.note(sch::LoadNote::Kind::Clamped);
	}
	return held;
}

/// The probability: the byte's low 7 bits. Reading it keeps the follow-previous bit.
inline void write_probability(const uint8_t& byte, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(byte & ~kFollowPreviousProbability);
}
inline std::expected<void, sch::LoadError::Kind> read_probability(uint8_t& byte, const sch::ScalarRule& rule,
                                                                  sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t chance) {
		byte = static_cast<uint8_t>((byte & kFollowPreviousProbability) | chance);
	});
}

/// Whether the note follows the previous roll at its probability: the byte's bit 7.
inline void write_follows_previous(const uint8_t& byte, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.boolean((byte & kFollowPreviousProbability) != 0);
}
inline std::expected<void, sch::LoadError::Kind> read_follows_previous(uint8_t& byte, const sch::ScalarRule& /*rule*/,
                                                                       sch::Reader& in, sch::WalkContext& /*context*/) {
	const std::optional<bool> follows = in.boolean();
	if (!follows) {
		return std::unexpected(sch::LoadError::Kind::WrongType);
	}
	byte = static_cast<uint8_t>(*follows ? byte | kFollowPreviousProbability : byte & ~kFollowPreviousProbability);
	return {};
}

/// The iterance's divisor. Reading it keeps the steps.
inline void write_iterance_divisor(const Iterance& iterance, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(iterance.divisor);
}
inline std::expected<void, sch::LoadError::Kind> read_iterance_divisor(Iterance& iterance, const sch::ScalarRule& rule,
                                                                       sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t divisor) {
		iterance.divisor = static_cast<uint8_t>(divisor);
	});
}

/// The iterance's steps, one bit per repeat that plays. Reading it keeps the divisor.
inline void write_iterance_steps(const Iterance& iterance, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(static_cast<int64_t>(iterance.steps.to_ulong() & 0xFFU));
}
inline std::expected<void, sch::LoadError::Kind> read_iterance_steps(Iterance& iterance, const sch::ScalarRule& rule,
                                                                     sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t steps) {
		iterance.steps = std::bitset<8>{static_cast<unsigned long>(steps)};
	});
}

/// The anchor marker's stored byte (AnchorMarker::byte), as a number.
inline void write_anchor(const music::AnchorMarker& anchor, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(anchor.byte());
}
inline std::expected<void, sch::LoadError::Kind> read_anchor(music::AnchorMarker& anchor, const sch::ScalarRule& rule,
                                                             sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t stored) {
		anchor = music::AnchorMarker::from_byte(static_cast<int8_t>(stored));
	});
}

/// The anchor marker as an optional field: present when the note is marked, absent (derived) when not, so only the
/// few marked notes carry it.
[[nodiscard]] inline bool anchor_marked(const music::AnchorMarker& anchor) {
	return !anchor.is_derived();
}
[[nodiscard]] inline music::AnchorMarker& anchor_to_mark(music::AnchorMarker& anchor) {
	return anchor;
}
inline void anchor_unmark(music::AnchorMarker& anchor) {
	anchor = music::AnchorMarker::derived();
}
inline constexpr sch::OptionalOps kAnchorOptional =
    sch::optional_ops_of<&anchor_marked, &sch::itself<music::AnchorMarker>, &anchor_to_mark, &anchor_unmark>();

} // namespace note_detail

inline constexpr sch::ScalarCodec kAnchorCodec =
    sch::scalar_codec_of<&note_detail::write_anchor, &note_detail::read_anchor>("integer");
inline constexpr sch::FieldDesc kAnchorValue =
    sch::value_with<music::AnchorMarker>(kAnchorCodec, {.min = -128, .max = 127, .words = {}});

inline constexpr sch::ScalarCodec kProbabilityCodec =
    sch::scalar_codec_of<&note_detail::write_probability, &note_detail::read_probability>("integer");
inline constexpr sch::ScalarCodec kFollowPreviousCodec =
    sch::scalar_codec_of<&note_detail::write_follows_previous, &note_detail::read_follows_previous>("bool");
inline constexpr sch::ScalarCodec kIteranceDivisorCodec =
    sch::scalar_codec_of<&note_detail::write_iterance_divisor, &note_detail::read_iterance_divisor>("integer");
inline constexpr sch::ScalarCodec kIteranceStepsCodec =
    sch::scalar_codec_of<&note_detail::write_iterance_steps, &note_detail::read_iterance_steps>("integer");

namespace note_detail {

/// The most repeats an iterance's cycle has.
inline constexpr int64_t kMaxIteranceDivisor = 8;

inline constexpr std::array kNoteFields{
    sch::scalar<&Note::pos>("pos", {.min = 0, .max = kMaxSequenceLength, .words = {}}),
    sch::scalar<&Note::length>("length", {.min = 1, .max = kMaxSequenceLength, .words = {}}),
    sch::scalar<&Note::velocity>("velocity", {.min = 1, .max = 127, .words = {}}),
    sch::scalar<&Note::lift>("lift", {.min = 1, .max = 127, .words = {}}),
    sch::scalar_with<&Note::probability>("probability", kProbabilityCodec,
	                                     {.min = 0, .max = kProbabilityValueCount, .words = {}}),
    sch::scalar_with<&Note::probability>("followsPrevious", kFollowPreviousCodec, {}),
    sch::scalar_with<&Note::iterance>("iteranceDivisor", kIteranceDivisorCodec,
	                                  {.min = 0, .max = kMaxIteranceDivisor, .words = {}}),
    sch::scalar_with<&Note::iterance>("iteranceSteps", kIteranceStepsCodec, {.min = 0, .max = 0xFF, .words = {}}),
    sch::scalar<&Note::fill>("fill", {.words = kFillWords}),
    sch::FieldDesc{.key = "anchor",
	               .access = sch::kMemberAccess<&Note::anchor>,
	               .shape = sch::OptionalShape{.ops = &kAnchorOptional, .value = &kAnchorValue}},
};
static_assert(sch::keys_unique(kNoteFields));

} // namespace note_detail

namespace note_detail {

/// A row's notes, in order.
inline void for_each_note(const void* notes, sch::FunctionRef<void(const void*)> visit) {
	for (const Note& note : *static_cast<const NoteSequence*>(notes)) {
		visit(&note);
	}
}
inline void clear_notes(void* notes) {
	static_cast<NoteSequence*>(notes)->clear();
}
/// Each note a document holds starts as a new note, so a member it leaves out reads as a new note's; it goes at the
/// end, in document order (normalise_notes then drops a note out of time order).
inline sch::Appended append_note(void* notes, std::size_t /*index*/, std::size_t /*alternative*/,
                                 sch::FunctionRef<void(void*)> fill) {
	auto& sequence = *static_cast<NoteSequence*>(notes);
	const auto end = static_cast<int32_t>(sequence.size());
	if (!sequence.insert_at(end)) {
		model_out_of_memory();
	}
	Note& note = sequence[static_cast<std::size_t>(end)];
	note = kNewNote;
	fill(&note);
	return sch::Appended::Yes;
}

} // namespace note_detail

/// @brief How a row's notes are walked and built: a note a document holds starts as kNewNote.
inline constexpr sch::ListOps kNoteListOps{
    .for_each = &note_detail::for_each_note, .clear = &note_detail::clear_notes, .append = &note_detail::append_note};

/// @brief A note: a value, of which a song holds thousands, so its record is closed.
inline constexpr sch::RecordDesc kNoteDesc = sch::closed_record<note_detail::kNoteFields>("note");

} // namespace deluge::project::schema
