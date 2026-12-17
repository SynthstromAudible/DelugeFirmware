#pragma once

/// @file
/// @brief The arp record's schema: its settings by their rows, then every host value, `null` where the record holds
/// none.

#include "plugin/types/arp.h"
#include "plugin/types/setting.h"
#include "project/arp_record.h"
#include "project/boxed.h"
#include "project/hex_bytes.h"
#include "project/schema/row_fields.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;
namespace arp_detail {

[[nodiscard]] consteval const plugin::SettingInfo& row(std::string_view path) {
	return *plugin::find_setting(plugin::kArpRows, path);
}

/// Host value @p I as an optional: held when its bit in host_held is set.
template <std::size_t I>
struct HostValue {
	static constexpr auto kBit = static_cast<uint16_t>(1U << I);
	static bool has_value(const void* record) { return (static_cast<const ArpRecord*>(record)->host_held & kBit) != 0; }
	static const void* value(const void* record) { return &static_cast<const ArpRecord*>(record)->host_values[I]; }
	static void* emplace(void* record) {
		auto& arp = *static_cast<ArpRecord*>(record);
		arp.host_held |= kBit;
		arp.host_values[I] = 0;
		return &arp.host_values[I];
	}
	static void reset(void* record) {
		auto& arp = *static_cast<ArpRecord*>(record);
		arp.host_held &= static_cast<uint16_t>(~kBit);
		arp.host_values[I] = 0;
	}
	static constexpr sch::OptionalOps kOps{&has_value, &value, &emplace, &reset};
};

/// The sync type is a choice whose words are the numbers the record stores (0, 10, 19): written as its word.
inline void write_sync_type(const void* member, const sch::ScalarRule& rule, sch::Writer& out) {
	const uint8_t type = *static_cast<const uint8_t*>(member);
	const std::string word = std::to_string(type);
	if (std::ranges::contains(rule.words, std::string_view{word})) {
		out.text(word);
	}
	else {
		out.integer(type); // a type with no word: reading it back fails at its path
	}
}
inline std::expected<void, sch::LoadError::Kind> read_sync_type(void* member, const sch::ScalarRule& rule,
                                                                sch::Reader& in, sch::WalkContext& context) {
	const std::optional<std::string> word = in.text();
	if (!word) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	if (!std::ranges::contains(rule.words, std::string_view{*word})) {
		context.note(sch::LoadNote::Kind::UnknownWord);
		return {};
	}
	uint8_t type = 0;
	std::from_chars(word->data(), word->data() + word->size(), type);
	*static_cast<uint8_t*>(member) = type;
	return {};
}
inline constexpr sch::ScalarCodec kSyncTypeCodec{.form = "integer", .write = &write_sync_type, .read = &read_sync_type};

inline constexpr sch::FieldDesc kHostNumber = sch::value_scalar<int32_t>();

template <std::size_t... I>
[[nodiscard]] consteval std::array<sch::FieldDesc, sizeof...(I)> host_fields(std::index_sequence<I...> /*rows*/) {
	return {sch::FieldDesc{key_of(plugin::kArpHostRows[I]), sch::kSelf,
	                       sch::OptionalShape{&HostValue<I>::kOps, &kHostNumber}}...};
}

inline constexpr std::array kSettingFields{
    setting<&ArpRecord::mode>(row("arpeggiator/arpMode")),
    setting<&ArpRecord::octave_mode>(row("arpeggiator/octaveMode")),
    setting<&ArpRecord::note_mode>(row("arpeggiator/noteMode")),
    setting<&ArpRecord::mpe_velocity>(row("arpeggiator/mpeVelocity")),
    setting<&ArpRecord::num_octaves>(row("arpeggiator/numOctaves")),
    setting<&ArpRecord::step_repeat>(row("arpeggiator/stepRepeat")),
    setting<&ArpRecord::chord_type>(row("arpeggiator/chordType")),
    setting<&ArpRecord::sync_level>(row("arpeggiator/syncLevel")),
    sch::scalar_with<&ArpRecord::sync_type>("syncType", kSyncTypeCodec, {.words = plugin::kArpSyncTypeWords}),
    setting<&ArpRecord::randomizer_lock>(row("arpeggiator/randomizerLock")),
    setting<&ArpRecord::kit_arp>(row("arpeggiator/kitArp")),
};

/// A byte array written as the song file writes it: hex text, two digits a byte. Its form is `hex`, and its rule's max
/// is its byte count.
template <std::size_t N>
inline void write_hex_bytes(const void* member, const sch::ScalarRule& /*rule*/, sch::Writer& out) {
	out.text(hex_of(*static_cast<const std::array<int8_t, N>*>(member)));
}
template <std::size_t N>
inline std::expected<void, sch::LoadError::Kind> read_hex_bytes(void* member, const sch::ScalarRule& /*rule*/,
                                                                sch::Reader& in, sch::WalkContext& /*context*/) {
	const std::optional<std::string> text = in.text();
	if (!text || text->size() != 2 * N || !read_hex(*text, *static_cast<std::array<int8_t, N>*>(member))) {
		return std::unexpected(sch::LoadError::Kind::WRONG_TYPE);
	}
	return {};
}
template <std::size_t N>
inline constexpr sch::ScalarCodec kHexBytesCodec{
    .form = "hex", .write = &write_hex_bytes<N>, .read = &read_hex_bytes<N>};
/// The rule of an @p N byte array: its byte count.
template <std::size_t N>
inline constexpr sch::ScalarRule kHexBytesRule{.min = N, .max = N};

/// Randomizer set @p I's two fields: the param value its values were locked at, and the values.
template <std::size_t I>
[[nodiscard]] consteval std::array<sch::FieldDesc, 2> locked_fields() {
	return {sch::scalar_at<ArpGenerated, ArpGenerated, [](auto& g) -> auto& { return g.last_locked[I]; }>(
	            kArpLockedKeys[I].last),
	        sch::scalar_with_at<ArpGenerated, ArpGenerated, [](auto& g) -> auto& { return g.locked[I]; }>(
	            kArpLockedKeys[I].values, kHexBytesCodec<kArpLockedValueCount>, kHexBytesRule<kArpLockedValueCount>)};
}
template <std::size_t... I>
[[nodiscard]] consteval auto generated_fields(std::index_sequence<I...> /*sets*/) {
	return sch::join(locked_fields<I>()...,
	                 std::array{sch::scalar_with<&ArpGenerated::note_pattern>(
	                     "notePattern", kHexBytesCodec<kArpNotePatternLength>, kHexBytesRule<kArpNotePatternLength>)});
}
inline constexpr auto kGeneratedFields = generated_fields(std::make_index_sequence<kArpLockedSetCount>{});
static_assert(sch::keys_unique(kGeneratedFields));
inline constexpr sch::RecordDesc kGeneratedDesc{.name = "arpGenerated", .fields = kGeneratedFields};
inline constexpr sch::FieldDesc kGeneratedValue = sch::value_record(kGeneratedDesc);

/// The generated values' box as an optional.
struct GeneratedBox {
	using Box = Boxed<ArpGenerated>;
	static bool has_value(const void* member) { return static_cast<const Box*>(member)->has_value(); }
	static const void* value(const void* member) { return &**static_cast<const Box*>(member); }
	static void* emplace(void* member) { return &static_cast<Box*>(member)->emplace(); }
	static void reset(void* member) { static_cast<Box*>(member)->reset(); }
	static constexpr sch::OptionalOps kOps{&has_value, &value, &emplace, &reset};
};

inline constexpr std::array kGeneratedField{
    sch::FieldDesc{.key = "generated",
                   .access = sch::kMemberAccess<&ArpRecord::generated>,
                   .shape = sch::OptionalShape{&GeneratedBox::kOps, &kGeneratedValue}}};

inline constexpr auto kFields =
    sch::join(kSettingFields, host_fields(std::make_index_sequence<plugin::kArpHostRows.size()>{}), kGeneratedField);

inline constexpr std::array<std::string_view, 1> kDerived{"arpeggiator/preset"};
static_assert(sch::keys_unique(kFields));
static_assert(binds_each_row(kFields, plugin::kArpRows, kDerived), "every arp row but the preset is one field");

} // namespace arp_detail

inline constexpr sch::RecordDesc kArpDesc = sch::open_record<&ArpRecord::extras>("arp", arp_detail::kFields);
inline constexpr sch::Schema<ArpRecord> kArpSchema{&kArpDesc};

} // namespace deluge::project::schema
