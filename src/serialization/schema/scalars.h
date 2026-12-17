#pragma once

/// @file
/// @brief The scalar codecs for built-in member types: whole numbers and enums (as numbers, or as words), bools, text
/// and reals.

#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace deluge::serialization::schema {
namespace detail {

template <typename T>
using Stored = std::conditional_t<std::is_enum_v<T>, std::underlying_type<T>, std::type_identity<T>>::type;

template <typename T>
[[nodiscard]] constexpr int64_t to_int64(T value) {
	const auto stored = static_cast<Stored<T>>(value);
	if constexpr (std::is_unsigned_v<Stored<T>> && sizeof(Stored<T>) == sizeof(int64_t)) {
		return static_cast<int64_t>(std::min<Stored<T>>(stored, std::numeric_limits<int64_t>::max()));
	}
	else {
		return static_cast<int64_t>(stored);
	}
}

/// Writes the member's value, or a choice's word. A value the field's form cannot hold (a choice past its words, an
/// unsigned 64-bit value past the signed range) is written in a form that field never reads, so reading it back
/// fails at its path instead of loading another value.
template <typename T>
void write_integer(const T& value, const ScalarRule& rule, Writer& out) {
	if constexpr (std::is_unsigned_v<Stored<T>> && sizeof(Stored<T>) == sizeof(int64_t)) {
		if (static_cast<Stored<T>>(value) > static_cast<Stored<T>>(std::numeric_limits<int64_t>::max())) {
			out.text(std::to_string(static_cast<Stored<T>>(value)));
			return;
		}
	}
	const int64_t stored = to_int64(value);
	const bool named = stored >= 0 && std::cmp_less(stored, rule.words.size());
	if (rule.words.empty() || !named) {
		out.integer(stored);
		return;
	}
	out.text(rule.words[static_cast<std::size_t>(stored)]);
}

/// Reads a number within the rule (clamped, and noted, when outside it), or a choice's word; an unknown word keeps
/// the member's value, as a missing key does, and is noted.
template <typename T>
std::expected<void, LoadError::Kind> read_integer(T& member, const ScalarRule& rule, Reader& in, WalkContext& context) {
	int64_t stored = 0;
	if (!rule.words.empty()) {
		const std::optional<std::string> word = in.text();
		if (!word) {
			return std::unexpected(LoadError::Kind::WrongType);
		}
		const auto named = std::ranges::find(rule.words, *word);
		if (named == rule.words.end()) {
			context.note(LoadNote::Kind::UnknownWord);
			return {};
		}
		stored = named - rule.words.begin();
	}
	else {
		const std::optional<int64_t> number = in.integer();
		if (!number) {
			return std::unexpected(LoadError::Kind::WrongType);
		}
		stored = std::clamp(*number, rule.min, rule.max);
		if (stored != *number) {
			context.note(LoadNote::Kind::Clamped);
		}
	}
	member = static_cast<T>(static_cast<Stored<T>>(stored));
	return {};
}

inline void write_bool(const bool& member, const ScalarRule& /*rule*/, Writer& out) {
	out.boolean(member);
}
inline std::expected<void, LoadError::Kind> read_bool(bool& member, const ScalarRule& /*rule*/, Reader& in,
                                                      WalkContext& /*context*/) {
	const std::optional<bool> value = in.boolean();
	if (!value) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	member = *value;
	return {};
}

inline void write_text(const std::string& member, const ScalarRule& /*rule*/, Writer& out) {
	out.text(member);
}
inline std::expected<void, LoadError::Kind> read_text(std::string& member, const ScalarRule& /*rule*/, Reader& in,
                                                      WalkContext& /*context*/) {
	std::optional<std::string> value = in.text();
	if (!value) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	member = std::move(*value);
	return {};
}

template <typename T>
void write_real(const T& member, const ScalarRule& /*rule*/, Writer& out) {
	out.real(member);
}
template <typename T>
std::expected<void, LoadError::Kind> read_real(T& member, const ScalarRule& /*rule*/, Reader& in,
                                               WalkContext& /*context*/) {
	const std::optional<double> value = in.real();
	if (!value) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	member = static_cast<T>(*value);
	return {};
}

template <typename T>
consteval ScalarCodec scalar_codec() {
	if constexpr (std::is_same_v<T, bool>) {
		return scalar_codec_of<&write_bool, &read_bool>("bool");
	}
	else if constexpr (std::is_same_v<T, std::string>) {
		return scalar_codec_of<&write_text, &read_text>("text");
	}
	else if constexpr (std::is_floating_point_v<T>) {
		return scalar_codec_of<&write_real<T>, &read_real<T>>("real");
	}
	else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
		return scalar_codec_of<&write_integer<T>, &read_integer<T>>("integer");
	}
	else {
		static_assert(false, "no built-in scalar codec for this member type: give its field a ScalarCodec");
	}
}

} // namespace detail

/// @brief The codec for a member of type @p T.
/// @tparam T A bool, std::string, floating-point, integral or enum type.
template <typename T>
inline constexpr ScalarCodec kScalar = detail::scalar_codec<T>();

/// @brief @p rule narrowed to what a member of type @p T holds: a choice to its words' indices, a whole number or an
/// enum to its type's range as well as the rule's.
/// @tparam T The member's type.
/// @param rule The field's rule.
/// @return The rule the field records and applies.
template <typename T>
[[nodiscard]] constexpr ScalarRule narrowed(ScalarRule rule) {
	if (!rule.words.empty()) {
		rule.min = 0;
		rule.max = static_cast<int64_t>(rule.words.size()) - 1;
		return rule;
	}
	if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
		using S = detail::Stored<T>;
		rule.min = std::max(rule.min, detail::to_int64(std::numeric_limits<S>::min()));
		rule.max = std::min(rule.max, detail::to_int64(std::numeric_limits<S>::max()));
	}
	return rule;
}

} // namespace deluge::serialization::schema
