/// @file
/// @brief The typed entry points: a record written through a Writer and read from a Reader through its schema.
export module deluge.serialization.schema:codec;

import std;
import deluge.base.contract;
import :descriptor;
import :reader;
import :report;
import :traversal;
import :walk_context;
import :writer;

using namespace deluge::site::literals;

namespace deluge::serialization::schema::detail {

/// @brief Write @p record through @p out on the walk @p context: what every entry point that writes does.
template <typename R>
void encode_in(Schema<R> schema, const R& record, Writer& out, const WalkContext& context) {
	encode_record(*schema.desc, &record, out, context);
}

/// @brief Read a record of @p schema from @p in onto @p onto on the walk @p context: what every entry point that reads
/// does.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode_in(Schema<R> schema, Reader& in, WalkContext context, R onto) {
	if (auto done = decode_record(*schema.desc, &onto, in, context); !done) {
		return std::unexpected(std::move(done.error()));
	}
	return Loaded<R>{std::move(onto), std::move(context).take_report()};
}

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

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

} // namespace deluge::serialization::schema
