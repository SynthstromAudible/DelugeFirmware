#pragma once

/// @file
/// @brief A field codec for a fixed-point member: written and read as its raw storage word, an integer.

#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/scalars.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

#include <concepts>
#include <expected>
#include <type_traits>

namespace deluge::serialization::schema {

/// @brief A type that is one raw integer word in and out: a fixed-point number (dsp::Fixed), whose only way in is
/// `from_raw` and only way out is `raw()`.
template <typename T>
concept raw_word = std::is_integral_v<typename T::storage_type> && requires(T value, T::storage_type word) {
	{ T::from_raw(word) } -> std::same_as<T>;
	{ value.raw() } -> std::same_as<typename T::storage_type>;
};

namespace detail {

template <raw_word T>
void write_raw_word(const T& value, const ScalarRule& rule, Writer& out) {
	write_integer<typename T::storage_type>(value.raw(), rule, out);
}

template <raw_word T>
std::expected<void, LoadError::Kind> read_raw_word(T& value, const ScalarRule& rule, Reader& in, WalkContext& context) {
	using Word = T::storage_type;
	Word word = value.raw();
	if (auto done = read_integer<Word>(word, narrowed<Word>(rule), in, context); !done) {
		return done;
	}
	value = T::from_raw(word);
	return {};
}

} // namespace detail

/// @brief The codec of a fixed-point member: its raw word, an integer clamped to the word's range (and noted, as an
/// integer field is) on reading. Its form is `integer`, so a field moving onto it leaves the schema lock as it was.
/// @tparam T The fixed-point type.
template <raw_word T>
inline constexpr ScalarCodec kRawWord =
    scalar_codec_of<&detail::write_raw_word<T>, &detail::read_raw_word<T>>("integer");

} // namespace deluge::serialization::schema
