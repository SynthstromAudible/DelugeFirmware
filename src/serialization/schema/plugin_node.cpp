#include "serialization/schema/plugin_node.h"

#include "serialization/schema/descriptor.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/tree.h"
#include "serialization/value.h"
import std.compat;

namespace deluge::serialization::schema {

void write_plugin_node(Writer& out, uint32_t version, int32_t tick_magnitude, const Value& entries) {
	out.begin_record();
	out.key(kVersionKey);
	out.integer(version);
	out.key(kTickMagnitudeKey);
	out.integer(tick_magnitude);
	out.key(kEntriesKey);
	out.value(entries);
	out.end_record();
}

void write_plugin_node(Writer& out, uint32_t version, int32_t tick_magnitude, FunctionRef<void(Writer&)> entries) {
	out.begin_record();
	out.key(kVersionKey);
	out.integer(version);
	out.key(kTickMagnitudeKey);
	out.integer(tick_magnitude);
	out.key(kEntriesKey);
	entries(out);
	out.end_record();
}

namespace {

/// A whole number of type @p T that @p in is on, consumed; nullopt (and the value consumed) for any other value.
template <typename T>
std::optional<T> whole(Reader& in) {
	if (in.peek() != Token::Integer) {
		(void)in.value();
		return std::nullopt;
	}
	const std::optional<int64_t> number = in.integer();
	if (!number || *number < std::numeric_limits<T>::min() || *number > std::numeric_limits<T>::max()) {
		return std::nullopt;
	}
	return static_cast<T>(*number);
}

/// Read the entries @p in is on through @p entries, at the node's entries key.
std::expected<void, LoadError> read_entries(Reader& in, int32_t tick_magnitude, EntriesReader entries,
                                            WalkContext& walk) {
	walk.enter(kEntriesKey);
	if (std::expected<void, LoadError> read = entries(in, tick_magnitude); !read) {
		return read;
	}
	walk.leave();
	return {};
}

/// What a node's keys said, as they are read.
struct NodeKeys {
	std::optional<uint32_t> version;
	std::optional<int32_t> tick_magnitude;
	bool entries_read{false};      ///< read in stream: the node below holds no entries
	bool bad{false};               ///< a version or tick magnitude that is not a whole number of its type
	Value node{Value::make_map()}; ///< the keys read, but for entries read in stream: the node whole, should it be kept
	std::vector<std::string> unknown; ///< keys the node does not know, to note once it is read
};

/// Read the whole number at @p key into @p into, and into @p keys' node.
template <typename T>
void read_whole(Reader& in, std::string_view key, std::optional<T>& into, NodeKeys& keys) {
	into = whole<T>(in);
	if (!into) {
		keys.bad = true;
		return;
	}
	keys.node.set(std::string{key}, Value::make_integer(*into));
}

/// Read the value at @p key into @p keys: its entries in stream once its version is @p version and its tick magnitude
/// is read.
std::expected<void, LoadError> read_key(std::string_view key, Reader& in, uint32_t version, EntriesReader entries,
                                        WalkContext& walk, NodeKeys& keys) {
	if (key == kVersionKey) {
		read_whole(in, key, keys.version, keys);
		return {};
	}
	if (key == kTickMagnitudeKey) {
		read_whole(in, key, keys.tick_magnitude, keys);
		return {};
	}
	if (key == kEntriesKey && keys.version == version && keys.tick_magnitude && in.peek() == Token::Record) {
		keys.entries_read = true;
		return read_entries(in, *keys.tick_magnitude, entries, walk);
	}
	if (key != kEntriesKey) {
		keys.unknown.emplace_back(key);
	}
	keys.node.set(std::string{key}, in.value());
	return {};
}

} // namespace

std::expected<PluginOutcome, LoadError> read_plugin_node(Reader& in, uint32_t version, EntriesReader entries,
                                                         WalkContext& walk) {
	const auto refused = [&] { return std::unexpected(walk.error(LoadError::Kind::BadPluginState)); };
	if (in.peek() != Token::Record) {
		(void)in.value();
		return refused();
	}
	in.enter_record();
	NodeKeys keys;
	while (const std::optional<std::string_view> key = in.next_key()) {
		if (std::expected<void, LoadError> read = read_key(*key, in, version, entries, walk, keys); !read) {
			return std::unexpected(std::move(read.error()));
		}
	}
	const Value* held = keys.node.find(kEntriesKey);
	if (keys.bad || !keys.version || !keys.tick_magnitude
	    || (!keys.entries_read && (held == nullptr || !held->is_map()))) {
		return refused();
	}
	if (*keys.version != version) {
		return PluginKept{.node = std::move(keys.node), .why = LoadNote::Kind::PluginVersionDiffers};
	}
	if (!keys.entries_read) {
		ValueReader held_reader{*held};
		if (std::expected<void, LoadError> read = read_entries(held_reader, *keys.tick_magnitude, entries, walk);
		    !read) {
			return std::unexpected(std::move(read.error()));
		}
	}
	for (const std::string& key : keys.unknown) {
		walk.enter(key);
		walk.note(LoadNote::Kind::UnknownKeyDropped);
		walk.leave();
	}
	return PluginDecoded{};
}

std::optional<PluginNode> read_plugin_node(const Value& node) {
	if (!node.is_map()) {
		return std::nullopt;
	}
	const std::optional<int32_t> version = int_of(node.find(kVersionKey));
	const std::optional<int32_t> magnitude = int_of(node.find(kTickMagnitudeKey));
	const Value* entries = node.find(kEntriesKey);
	if (!version || *version < 0 || !magnitude || entries == nullptr || !entries->is_map()) {
		return std::nullopt;
	}
	return PluginNode{.version = static_cast<uint32_t>(*version), .tick_magnitude = *magnitude, .entries = entries};
}

bool is_null(const Value& node) {
	return node.is_null();
}

} // namespace deluge::serialization::schema
