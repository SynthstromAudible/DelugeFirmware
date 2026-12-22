/// @file
/// @brief The call-site record a frame's site id names. Host form: a static `DelugeEventsSite` whose address is the
///        id. Device form (`DELUGE_SITE_DEVICE_RECORDS`): a record the call site's asm writes into `.deluge.sites`.

module;
#include "deluge_base_events.h"

export module deluge.base.site:record;
import std;
import :text;
import :encode;
import :assembly;

export namespace deluge::site {

/// @brief A call site's record (`deluge_base_events.h`).
using Record = ::DelugeEventsSite;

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

/// @brief The site id a frame carries. Device builds (`DELUGE_SITE_DEVICE_RECORDS`): the offset of the record the
///        call site's asm writes into `.deluge.sites`. Host builds: the static record's address.
template <fixed_string Channel, fixed_string F, Kind K, Level L, class... A>
[[gnu::always_inline]] inline std::uintptr_t site_id() {
#if DELUGE_SITE_DEVICE_RECORDS
	std::uint32_t id = 0;
	asm volatile((device_record_asm_v<Channel, F, K, L, A...>) : "=r"(id));
	return id;
#else
	return reinterpret_cast<std::uintptr_t>(&record_v<Channel, F, K, L, A...>);
#endif
}

static_assert(
    sizeof(void*) != 8
        || (sizeof(Record) == 72 && offsetof(Record, arg_types) == 8 && offsetof(Record, channel_len) == 24
            && offsetof(Record, format_len) == 40 && offsetof(Record, file) == 48 && offsetof(Record, line) == 64),
    "DelugeEventsSite's layout on a 64-bit host, as the device crate's abi_layout! holds the Rust side to it");

} // namespace deluge::site
