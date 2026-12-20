/// @file
/// @brief The channel hash: FNV-1a (32-bit) of a channel's name, as its `.deluge.channels` record carries it.

export module deluge.base.site:channel_hash;
import std;

export namespace deluge::site {

/// @brief FNV-1a (32-bit) of @p name: the hash a host's level command names a channel by. The Rust device crate, the
///        decoder and `tools/deluge_events.py` compute the same.
constexpr std::uint32_t channel_hash(std::string_view name) {
	std::uint32_t hash = 0x811c9dc5U;
	for (const char c : name) {
		hash ^= static_cast<std::uint8_t>(c);
		hash *= 0x01000193U;
	}
	return hash;
}

} // namespace deluge::site
