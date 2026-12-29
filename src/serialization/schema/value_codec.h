#pragma once

/// @file
/// @brief A record written to, or read from, a whole document tree (Value) rather than a stream.
/// @note Transitional, removed by C: the device reads and writes in stream; the tree form serves the tree path until
///       then.

#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"

import std;
import deluge.serialization.schema;
import deluge.serialization.value;

namespace deluge::serialization::schema {

/// @brief The tree of @p record, a schema that needs no caller context.
template <typename R>
[[nodiscard]] Value encode(Schema<R> schema, const R& record) {
	ValueWriter out;
	encode(schema, record, static_cast<Writer&>(out));
	return std::move(out).take();
}

/// @brief The tree of @p record, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::derived_from<C, Writer>)
[[nodiscard]] Value encode(Schema<R> schema, const R& record, const C& caller) {
	ValueWriter out;
	encode(schema, record, static_cast<Writer&>(out), caller);
	return std::move(out).take();
}

/// @brief Read a record of @p schema from the tree @p document onto @p onto.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, R onto = R{}) {
	ValueReader in{document};
	return decode(schema, static_cast<Reader&>(in), std::move(onto));
}

/// @brief Read a record of @p schema from the tree @p document onto @p onto, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::same_as<C, R>)
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, const C& caller,
                                                         R onto = R{}) {
	ValueReader in{document};
	return decode(schema, static_cast<Reader&>(in), caller, std::move(onto));
}

} // namespace deluge::serialization::schema
