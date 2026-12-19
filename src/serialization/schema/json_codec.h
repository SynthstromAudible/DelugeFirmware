#pragma once

/// @file
/// @brief The walk's entry points over JSON text, on the streaming backend: a JsonWriter into a string, a JsonReader
/// over a text in chunks.

#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/json_writer.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/writer.h"
#include "serialization/sink.h"
#include "serialization/source.h"

import std;

namespace deluge::serialization::schema {

/// The chunk a text is read in when the caller names none: the whole text at once.
inline constexpr std::size_t kWholeText = std::numeric_limits<std::size_t>::max();

namespace detail {

/// @brief The walk's outcome, unless @p in finds the text is not JSON when read to its end: then Malformed, at where
/// it stops being JSON, whatever the walk returned.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> unless_malformed(std::expected<Loaded<R>, LoadError> walked,
                                                                   JsonReader& in) {
	if (!in.read_to_end()) {
		return std::unexpected(LoadError{.kind = LoadError::Kind::Malformed, .path = "", .at = in.error()});
	}
	return walked;
}

} // namespace detail

/// @brief The JSON text of @p record, laid out as write_json() lays out its tree.
template <typename R>
[[nodiscard]] std::string encode_json(Schema<R> schema, const R& record) {
	StringSink sink;
	{
		JsonWriter out{sink};
		encode(schema, record, out);
	}
	return std::move(sink).take();
}

/// @brief The JSON text of @p record, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::derived_from<C, Writer>)
[[nodiscard]] std::string encode_json(Schema<R> schema, const R& record, const C& caller) {
	StringSink sink;
	{
		JsonWriter out{sink};
		encode(schema, record, out, caller);
	}
	return std::move(sink).take();
}

/// @brief Read a record of @p schema from the JSON @p text onto @p onto, through a JsonReader.
/// @param chunk The size of the chunks the text is read in; by default all of it at once.
/// @return The record and what its decode did; or the error that stopped it, Malformed where the text is not JSON.
template <typename R>
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode_json(Schema<R> schema, std::string_view text, R onto = R{},
                                                              std::size_t chunk = kWholeText) {
	TextSource source{text, chunk};
	JsonReader in{source};
	return detail::unless_malformed(decode(schema, static_cast<Reader&>(in), std::move(onto)), in);
}

/// @brief Read a record of @p schema from the JSON @p text onto @p onto, its codecs and plugins reading @p caller.
template <typename R, typename C>
requires(!std::same_as<C, R>)
[[nodiscard]] std::expected<Loaded<R>, LoadError> decode_json(Schema<R> schema, std::string_view text, const C& caller,
                                                              R onto = R{}, std::size_t chunk = kWholeText) {
	TextSource source{text, chunk};
	JsonReader in{source};
	return detail::unless_malformed(decode(schema, static_cast<Reader&>(in), caller, std::move(onto)), in);
}

} // namespace deluge::serialization::schema
