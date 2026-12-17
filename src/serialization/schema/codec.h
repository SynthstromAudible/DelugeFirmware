#pragma once

/// @file
/// @brief The typed entry points: a record written to and read from a Value tree through its schema.

#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/value.h"

#include <cassert>
#include <concepts>
#include <expected>
#include <utility>

namespace deluge::serialization::schema {

namespace detail {

template <typename R>
[[nodiscard]] Value encode_in(Schema<R> schema, const R& record, const WalkContext& context) {
	ValueWriter out;
	encode_record(*schema.desc, &record, out, context);
	return std::move(out).take();
}

template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode_in(Schema<R> schema, const Value& document,
                                                            WalkContext context, R onto) {
	ValueReader in{document};
	if (auto done = decode_record(*schema.desc, &onto, in, context); !done) {
		return std::unexpected(std::move(done.error()));
	}
	return Loaded<R>{std::move(onto), std::move(context).take_report()};
}

} // namespace detail

/// @brief @p record as a Value tree, with no caller context: for a schema that needs none (needs_caller()). A debug
/// build stops on one that does; a release build writes its plugin nodes and caller-taking scalars as null.
/// @tparam R The record type.
/// @param schema Its schema.
/// @param record The record.
/// @return The record's tree.
template <typename R>
[[nodiscard]] Value encode(Schema<R> schema, const R& record) {
	assert(!needs_caller(*schema.desc) && "a schema that needs a caller context is encoded through one");
	return detail::encode_in(schema, record, WalkContext{});
}

/// @brief @p record as a Value tree, its plugin nodes written through @p caller.
/// @tparam R The record type.
/// @tparam C The caller context's type, as the schema's plugins take it.
/// @param schema Its schema.
/// @param record The record.
/// @param caller The caller's context.
/// @return The record's tree.
template <typename R, typename C>
[[nodiscard]] Value encode(Schema<R> schema, const R& record, const C& caller) {
	return detail::encode_in(schema, record, WalkContext{caller});
}

/// @brief The record @p document holds, with no caller context: a plugin node is refused.
/// @tparam R The record type.
/// @param schema   Its schema.
/// @param document The record's tree.
/// @param onto     The values a key the document lacks keeps (a kind's own defaults, for one).
/// @return The record and what its decode did that the document did not say; or why it could not be read.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, R onto = R{}) {
	return detail::decode_in(schema, document, WalkContext{}, std::move(onto));
}

/// @brief The record @p document holds, its plugin nodes read through @p caller.
/// @tparam R The record type.
/// @tparam C The caller context's type, as the schema's plugins take it.
/// @param schema   Its schema.
/// @param document The record's tree.
/// @param caller   The caller's context.
/// @param onto     The values a key the document lacks keeps (a kind's own defaults, for one).
/// @return The record and what its decode did that the document did not say; or why it could not be read.
template <typename R, typename C>
requires(!std::same_as<C, R>)
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, const Value& document, const C& caller,
                                                         R onto = R{}) {
	return detail::decode_in(schema, document, WalkContext{caller}, std::move(onto));
}

} // namespace deluge::serialization::schema
