/// @file
/// @brief Stats: count, min, max and sum of uint32 samples, added in place by one context and reported by the
///        platform: at each heartbeat on the device (from `.deluge.stats`), when asked (`deluge_stats_report_now`)
///        anywhere. A stat's channel gates its report: only at trace.

module;
#include "deluge_base_events.h"

export module deluge.base.profile:stat;
import std;
import deluge.base.log;

namespace deluge::profile {

// On the device the records go to `.deluge.stats` by pragma, not by a section attribute: clang emits a variable that
// an importer instantiates from this module with a section attribute as a constant (the section's write flag is known
// only where it was declared), and then drops every store to it as undefined. The pragma's section carries no flags.
#if DELUGE_SITE_DEVICE_RECORDS
#pragma clang section data = ".deluge.stats"
#endif
/// @brief The record of stat @p F on channel @p C: on the device in `.deluge.stats`, which the platform walks.
template <site::fixed_string C, site::fixed_string F>
struct StatRecord {
#if DELUGE_SITE_DEVICE_RECORDS
	[[gnu::used]]
#endif
	static inline constinit ::DelugeStat value{
	    .site = 0,
	    .level = log::Channel<C>::kLevel,
	    .count = 0,
	    .min = std::numeric_limits<std::uint32_t>::max(),
	    .max = 0,
	    .reserved = 0,
	    .sum = 0,
	};
#if !DELUGE_SITE_DEVICE_RECORDS
	/// @brief On a host, the sink's list holds the stat once it is first named.
	static inline const bool kRegistered = (log::register_stat(value), true);
#endif
};
#if DELUGE_SITE_DEVICE_RECORDS
#pragma clang section data = ""
#endif

export {

	/// @brief Stat @p F on channel @p C: the same object wherever it is named.
	template <site::fixed_string C, site::fixed_string F>
	[[nodiscard]] ::DelugeStat& stat() {
#if !DELUGE_SITE_DEVICE_RECORDS
		static_cast<void>(StatRecord<C, F>::kRegistered);
#endif
		return StatRecord<C, F>::value;
	}

	/// @brief Add @p sample to stat @p F on channel @p C. Below a trace floor it compiles to nothing.
	template <site::fixed_string C, site::fixed_string F>
	[[gnu::always_inline]] void add(std::uint32_t sample) {
		if constexpr (log::Level::Trace >= log::kCompileFloor) {
			static_assert(site::parsed_v<F>.error.empty() && site::parsed_v<F>.count == 0,
			              "a stat's name has no placeholders");
			::DelugeStat& s = stat<C, F>();
			if (s.site == 0) [[unlikely]] {
				s.site = site::site_id<C, F, site::Kind::Stat, log::Level::Trace, std::uint32_t, std::uint32_t,
				                       std::uint32_t, std::uint64_t>();
			}
			++s.count;
			s.min = std::min(s.min, sample);
			s.max = std::max(s.max, sample);
			s.sum += sample;
		}
	}

} // export

} // namespace deluge::profile
