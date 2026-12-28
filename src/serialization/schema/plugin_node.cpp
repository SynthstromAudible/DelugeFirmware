#include "serialization/schema/plugin_node.h"

#include "serialization/schema/descriptor.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;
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

/// @brief A scalar as a decimal int32, text that does not parse reading as 0; nullopt when @p node is missing or not a
///        scalar.
[[nodiscard]] std::optional<int32_t> decimal_of(const Value* node) {
	if (node == nullptr || !node->is_scalar()) {
		return std::nullopt;
	}
	const std::string& text = node->str();
	int32_t value = 0;
	std::from_chars(text.data(), text.data() + text.size(), value, 10);
	return value;
}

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

/// What a node's keys said, as they are read. Its version and tick magnitude are held as numbers, with where they
/// stood among the other keys; a Value is made only for a key read whole: one the node does not know, or entries
/// not read in stream.
struct NodeKeys {
	std::optional<uint32_t> version;
	std::optional<int32_t> tick_magnitude;
	std::size_t version_at{0};        ///< how many keys read whole came before the version
	std::size_t tick_magnitude_at{0}; ///< how many keys read whole came before the tick magnitude
	bool tick_magnitude_first{false}; ///< the tick magnitude was read before the version
	bool entries_read{false};         ///< read in stream: no entries are held
	bool bad{false};                  ///< a version or tick magnitude that is not a whole number of its type
	std::vector<std::pair<std::string, Value>> held; ///< the keys read whole, in order
	std::vector<std::string> unknown;                ///< keys the node does not know, to note once it is read

	/// The entries read whole, if they were.
	[[nodiscard]] const Value* held_entries() const {
		const auto found = std::ranges::find(held, kEntriesKey, &std::pair<std::string, Value>::first);
		return found != held.end() ? &found->second : nullptr;
	}

	/// The node whole, its keys in the document's order.
	[[nodiscard]] Value whole() && {
		Value node = Value::make_map();
		const auto version_here = [&](std::size_t at) {
			if (version && version_at == at) {
				node.set(std::string{kVersionKey}, Value::make_integer(*version));
			}
		};
		const auto tick_magnitude_here = [&](std::size_t at) {
			if (tick_magnitude && tick_magnitude_at == at) {
				node.set(std::string{kTickMagnitudeKey}, Value::make_integer(*tick_magnitude));
			}
		};
		for (std::size_t at = 0; at <= held.size(); ++at) {
			if (tick_magnitude_first) {
				tick_magnitude_here(at);
				version_here(at);
			}
			else {
				version_here(at);
				tick_magnitude_here(at);
			}
			if (at < held.size()) {
				node.set(std::move(held[at].first), std::move(held[at].second));
			}
		}
		return node;
	}
};

/// Read the value at @p key into @p keys: its version and tick magnitude as numbers, its entries in stream once its
/// version is @p version and its tick magnitude is read, any other key whole.
std::expected<void, LoadError> read_key(std::string_view key, Reader& in, uint32_t version, EntriesReader entries,
                                        WalkContext& walk, NodeKeys& keys) {
	if (key == kVersionKey) {
		keys.version = whole<uint32_t>(in);
		keys.version_at = keys.held.size();
		keys.bad = keys.bad || !keys.version;
		return {};
	}
	if (key == kTickMagnitudeKey) {
		keys.tick_magnitude = whole<int32_t>(in);
		keys.tick_magnitude_at = keys.held.size();
		keys.tick_magnitude_first = !keys.version;
		keys.bad = keys.bad || !keys.tick_magnitude;
		return {};
	}
	if (key == kEntriesKey && keys.version == version && keys.tick_magnitude && in.peek() == Token::Record) {
		keys.entries_read = true;
		return read_entries(in, *keys.tick_magnitude, entries, walk);
	}
	if (key != kEntriesKey) {
		keys.unknown.emplace_back(key);
	}
	keys.held.emplace_back(std::string{key}, in.value());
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
	const Value* held = keys.held_entries();
	if (keys.bad || !keys.version || !keys.tick_magnitude
	    || (!keys.entries_read && (held == nullptr || !held->is_map()))) {
		return refused();
	}
	if (*keys.version != version) {
		return PluginKept{.node = std::move(keys).whole(), .why = LoadNote::Kind::PluginVersionDiffers};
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
	const std::optional<int32_t> version = decimal_of(node.find(kVersionKey));
	const std::optional<int32_t> magnitude = decimal_of(node.find(kTickMagnitudeKey));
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
