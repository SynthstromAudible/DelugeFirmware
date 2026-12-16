#pragma once

/// @file
/// @brief A note's schema: a closed record of its stored values, with the two packed members written as their parts
/// (the probability and its follow-previous flag; the iterance's divisor and steps).

#include "music/anchor_marker.h"
#include "project/doc_note.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/schema/row_fields.h"
#include "project/timeline_limits.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>

namespace deluge::project::schema {

/// A note's fill condition, by FillMode.
inline constexpr std::array<std::string_view, 3> kFillWords{"off", "notFill", "fill"};
static_assert(kFillWords.size() == std::to_underlying(FillMode::FILL) + 1);

namespace note_detail {

/// The whole number @p in is on, clamped to @p rule (and noted when it was outside it).
[[nodiscard]] inline std::expected<int64_t, sch::LoadError::Kind>
read_clamped(const sch::ScalarRule& rule, sch::Reader& in, sch::WalkContext& context) {
	const std::optional<int64_t> value = in.integer();
	if (!value) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	const int64_t held = std::clamp(*value, rule.min, rule.max);
	if (held != *value) {
		context.note(sch::LoadNote::Kind::Clamped);
	}
	return held;
}

/// The probability: the byte's low 7 bits. Reading it keeps the follow-previous bit.
inline void write_probability(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(*static_cast<const uint8_t*>(member) & ~kFollowPreviousProbability);
}
inline std::expected<void, sch::LoadError::Kind> read_probability(void* member, const sch::ScalarRule& rule,
                                                                  sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t chance) {
		auto& byte = *static_cast<uint8_t*>(member);
		byte = static_cast<uint8_t>((byte & kFollowPreviousProbability) | chance);
	});
}

/// Whether the note follows the previous roll at its probability: the byte's bit 7.
inline void write_follows_previous(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.boolean((*static_cast<const uint8_t*>(member) & kFollowPreviousProbability) != 0);
}
inline std::expected<void, sch::LoadError::Kind> read_follows_previous(void* member, const sch::ScalarRule& /*rule*/,
                                                                       sch::Reader& in, sch::WalkContext& /*context*/) {
	const std::optional<bool> follows = in.boolean();
	if (!follows) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	auto& byte = *static_cast<uint8_t*>(member);
	byte = static_cast<uint8_t>(*follows ? byte | kFollowPreviousProbability : byte & ~kFollowPreviousProbability);
	return {};
}

/// The iterance's divisor: the packed value's high byte. Reading it keeps the steps.
inline void write_iterance_divisor(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(*static_cast<const uint16_t*>(member) >> 8);
}
inline std::expected<void, sch::LoadError::Kind> read_iterance_divisor(void* member, const sch::ScalarRule& rule,
                                                                       sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t divisor) {
		auto& packed = *static_cast<uint16_t*>(member);
		packed = static_cast<uint16_t>((packed & 0x00FF) | (divisor << 8));
	});
}

/// The iterance's steps: the packed value's low byte, one bit per repeat that plays. Reading it keeps the divisor.
inline void write_iterance_steps(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(*static_cast<const uint16_t*>(member) & 0x00FF);
}
inline std::expected<void, sch::LoadError::Kind> read_iterance_steps(void* member, const sch::ScalarRule& rule,
                                                                     sch::Reader& in, sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t steps) {
		auto& packed = *static_cast<uint16_t*>(member);
		packed = static_cast<uint16_t>((packed & 0xFF00) | steps);
	});
}

/// The anchor marker's stored byte (AnchorMarker::byte), as a number.
inline void write_anchor(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.integer(static_cast<const music::AnchorMarker*>(member)->byte());
}
inline std::expected<void, sch::LoadError::Kind> read_anchor(void* member, const sch::ScalarRule& rule, sch::Reader& in,
                                                             sch::WalkContext& context) {
	return read_clamped(rule, in, context).transform([&](int64_t stored) {
		*static_cast<music::AnchorMarker*>(member) = music::AnchorMarker::from_byte(static_cast<int8_t>(stored));
	});
}

/// The anchor marker as an optional field: present when the note is marked, absent (derived) when not, so only the
/// few marked notes carry it.
inline constexpr sch::OptionalOps kAnchorOptional{
    .has_value = [](const void* member) { return !static_cast<const music::AnchorMarker*>(member)->is_derived(); },
    .value = [](const void* member) -> const void* { return member; },
    .emplace = [](void* member) -> void* { return member; },
    .reset = [](void* member) { *static_cast<music::AnchorMarker*>(member) = music::AnchorMarker::derived(); },
};

} // namespace note_detail

inline constexpr sch::ScalarCodec kAnchorCodec{
    .form = "integer", .write = &note_detail::write_anchor, .read = &note_detail::read_anchor};
inline constexpr sch::FieldDesc kAnchorValue =
    sch::value_with<music::AnchorMarker>(kAnchorCodec, {.min = -128, .max = 127});

inline constexpr sch::ScalarCodec kProbabilityCodec{
    .form = "integer", .write = &note_detail::write_probability, .read = &note_detail::read_probability};
inline constexpr sch::ScalarCodec kFollowPreviousCodec{
    .form = "bool", .write = &note_detail::write_follows_previous, .read = &note_detail::read_follows_previous};
inline constexpr sch::ScalarCodec kIteranceDivisorCodec{
    .form = "integer", .write = &note_detail::write_iterance_divisor, .read = &note_detail::read_iterance_divisor};
inline constexpr sch::ScalarCodec kIteranceStepsCodec{
    .form = "integer", .write = &note_detail::write_iterance_steps, .read = &note_detail::read_iterance_steps};

namespace note_detail {

/// The most repeats an iterance's cycle has.
inline constexpr int64_t kMaxIteranceDivisor = 8;

inline constexpr std::array kNoteFields{
    sch::scalar<&DocNote::pos>("pos", {.min = 0, .max = kMaxSequenceLength}),
    sch::scalar<&DocNote::length>("length", {.min = 1, .max = kMaxSequenceLength}),
    sch::scalar<&DocNote::velocity>("velocity", {.min = 1, .max = 127}),
    sch::scalar<&DocNote::lift>("lift", {.min = 1, .max = 127}),
    sch::scalar_with<&DocNote::probability>("probability", kProbabilityCodec,
                                            {.min = 0, .max = kProbabilityValueCount}),
    sch::scalar_with<&DocNote::probability>("followsPrevious", kFollowPreviousCodec, {}),
    sch::scalar_with<&DocNote::iterance>("iteranceDivisor", kIteranceDivisorCodec,
                                         {.min = 0, .max = kMaxIteranceDivisor}),
    sch::scalar_with<&DocNote::iterance>("iteranceSteps", kIteranceStepsCodec, {.min = 0, .max = 0xFF}),
    sch::scalar<&DocNote::fill>("fill", {.words = kFillWords}),
    sch::FieldDesc{.key = "anchor",
                   .access = sch::kMemberAccess<&DocNote::anchor>,
                   .shape = sch::OptionalShape{.ops = &kAnchorOptional, .value = &kAnchorValue}},
};
static_assert(sch::keys_unique(kNoteFields));

} // namespace note_detail

/// @brief A note: a value, of which a song holds thousands, so its record is closed.
inline constexpr sch::RecordDesc kNoteDesc = sch::closed_record("note", note_detail::kNoteFields);

} // namespace deluge::project::schema
