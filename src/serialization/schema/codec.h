#pragma once

/// @file
/// @brief The typed entry points: a record written to and read from a Value tree through its schema.

#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/value.h"
import std;
import deluge.base.contract;
using namespace deluge::site::literals;

namespace deluge::serialization::schema {

namespace detail {

template <typename R>
void encode_in(Schema<R> schema, const R& record, Writer& out, const WalkContext& context) {
	encode_record(*schema.desc, &record, out, context);
}

template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode_in(Schema<R> schema, Reader& in, WalkContext context, R onto) {
	if (auto done = decode_record(*schema.desc, &onto, in, context); !done) {
		return std::unexpected(std::move(done.error()));
	}
	return Loaded<R>{std::move(onto), std::move(context).take_report()};
}

template <typename R>
[[nodiscard]] Value encode_tree(Schema<R> schema, const R& record, const WalkContext& context) {
	ValueWriter out;
	encode_in(schema, record, out, context);
	return std::move(out).take();
}

} // namespace detail

/// @brief Write @p record through @p out, a schema that needs no caller context.
/// @param schema The record's schema.
/// @param record The record.
/// @param out Where it is written: a tree, or a stream.
template <typename R>
void encode(Schema<R> schema, const R& record, Writer& out) {
	if constexpr (deluge::contract::kAudit) { // needs_caller is out of line: evaluated even when audit is off
		deluge::contract::audit(!needs_caller(*schema.desc),
		                        "a schema that needs a caller context is encoded through one"_f);
	}
	detail::encode_in(schema, record, out, WalkContext{});
}

/// @brief Write @p record through @p out, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::derived_from<C, Writer>)
void encode(Schema<R> schema, const R& record, Writer& out, const C& caller) {
	detail::encode_in(schema, record, out, WalkContext{caller});
}

/// @brief Read a record of @p schema from @p in onto @p onto.
/// @param schema The record's schema.
/// @param in Where it is read: a tree, or a stream.
/// @param onto The record the document's keys are read onto (its other members are kept).
/// @return The record and what its decode did, or the error that stopped it.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, Reader& in, R onto = R{}) {
	return detail::decode_in(schema, in, WalkContext{}, std::move(onto));
}

/// @brief Read a record of @p schema from @p in onto @p onto, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::same_as<C, R>)
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode(Schema<R> schema, Reader& in, const C& caller, R onto = R{}) {
	return detail::decode_in(schema, in, WalkContext{caller}, std::move(onto));
}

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
