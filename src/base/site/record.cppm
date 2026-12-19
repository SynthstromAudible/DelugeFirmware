/// @file
/// @brief The call-site record a frame's site id names. Host form in every build until the device's label-based
///        records arrive: a static `DelugeEventsSite` whose address is the id.

module;
#include "deluge_base_events.h"

export module deluge.base.site:record;
import std;
import :text;
import :encode;

export namespace deluge::site {

/// @brief A call site's record (`deluge_base_events.h`).
using Record = ::DelugeEventsSite;

/// @brief What a site emits.
enum class Kind : std::uint8_t { Log = DELUGE_EVENTS_KIND_LOG };

/// @brief Event levels, lowest first; `Off` is only a threshold.
enum class Level : std::uint8_t {
	Trace = DELUGE_EVENTS_TRACE,
	Debug = DELUGE_EVENTS_DEBUG,
	Info = DELUGE_EVENTS_INFO,
	Warn = DELUGE_EVENTS_WARN,
	Error = DELUGE_EVENTS_ERROR,
	Off = DELUGE_EVENTS_OFF,
};

/// @brief The signature of arguments @p A...: one type code each.
template <class... A>
inline constexpr std::array<std::uint8_t, sizeof...(A)> arg_codes_v{static_cast<std::uint8_t>(arg_type_of<A>())...};

/// @brief The record of a site on channel @p Channel with format @p F, kind @p K, level @p L and arguments @p A...
template <fixed_string Channel, fixed_string F, Kind K, Level L, class... A>
inline constexpr Record record_v{
    .kind = std::to_underlying(K),
    .level = std::to_underlying(L),
    .arg_count = static_cast<std::uint8_t>(sizeof...(A)),
    .reserved = 0,
    .arg_types = arg_codes_v<A...>.data(),
    .channel = Channel.text.data(),
    .channel_len = Channel.kLength,
    .format = F.text.data(),
    .format_len = F.kLength,
};

/// @brief The site id a frame carries: the record's address.
template <fixed_string Channel, fixed_string F, Kind K, Level L, class... A>
[[gnu::always_inline]] inline std::uintptr_t site_id() {
	return reinterpret_cast<std::uintptr_t>(&record_v<Channel, F, K, L, A...>);
}

static_assert(
    sizeof(void*) != 8
        || (sizeof(Record) == 48 && offsetof(Record, arg_types) == 8 && offsetof(Record, channel_len) == 24
            && offsetof(Record, format_len) == 40),
    "DelugeEventsSite's layout on a 64-bit host, as the device crate's abi_layout! holds the Rust side to it");

} // namespace deluge::site
