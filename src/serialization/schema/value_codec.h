#pragma once

/// @file
/// @brief A record written to, or read from, a whole document tree (Value) rather than a stream.
/// @note Transitional, removed by C: the device reads and writes in stream; the tree form serves the tree path until
///       then.

#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;
import std;
import deluge.base.contract;
using namespace deluge::site::literals;

namespace deluge::serialization::schema {

namespace detail {

template <typename R>
[[nodiscard]] Value encode_tree(Schema<R> schema, const R& record, const WalkContext& context) {
	ValueWriter out;
	encode_in(schema, record, out, context);
	return std::move(out).take();
}

} // namespace detail

/// @brief The tree of @p record, a schema that needs no caller context.
template <typename R>
[[nodiscard]] Value encode(Schema<R> schema, const R& record) {
	if constexpr (deluge::contract::kAudit) { // needs_caller is out of line: evaluated even when audit is off
		deluge::contract::audit(!needs_caller(*schema.desc),
		                        "a schema that needs a caller context is encoded through one"_f);
	}
	return detail::encode_tree(schema, record, WalkContext{});
}

/// @brief The tree of @p record, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::derived_from<C, Writer>)
[[nodiscard]] Value encode(Schema<R> schema, const R& record, const C& caller) {
	return detail::encode_tree(schema, record, WalkContext{caller});
}

/// @brief Read a record of @p schema from the tree @p document onto @p onto.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, R onto = R{}) {
	ValueReader in{document};
	return detail::decode_in(schema, in, WalkContext{}, std::move(onto));
}

/// @brief Read a record of @p schema from the tree @p document onto @p onto, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::same_as<C, R>)
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, const C& caller,
                                                         R onto = R{}) {
	ValueReader in{document};
	return detail::decode_in(schema, in, WalkContext{caller}, std::move(onto));
}

} // namespace deluge::serialization::schema
