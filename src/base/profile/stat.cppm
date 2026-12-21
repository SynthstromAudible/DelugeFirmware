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
		// The channel's records, so its level can be set (and the stat reported) though nothing else on it logs.
		static_cast<void>(&log::Channel<C>::admits);
		return StatRecord<C, F>::value;
	}

	/// @brief Add @p sample to stat @p F on channel @p C. Below a trace floor it compiles to nothing.
	template <site::fixed_string C, site::fixed_string F>
	[[gnu::always_inline]] void add(std::uint32_t sample) {
		if constexpr (log::Level::Trace >= log::kCompileFloor) {
			static_assert(site::parsed_v<F>.error.empty() && site::parsed_v<F>.count == 0,
			              "a stat's name has no placeholders");
			::DelugeStat& s = stat<C, F>();
			const std::uintptr_t id = site::site_id<C, F, site::Kind::Stat, log::Level::Trace, std::uint32_t,
			                                        std::uint32_t, std::uint32_t, std::uint64_t>();
#if DELUGE_SITE_DEVICE_RECORDS
			// The platform takes a record with interrupts masked, and one context adds to it.
			s.site = id;
			++s.count;
			s.min = std::min(s.min, sample);
			s.max = std::max(s.max, sample);
			s.sum += sample;
#else
			// A host renders on its own thread: each field is a relaxed atomic, so a take beside an add is no race.
			constexpr auto kRelaxed = std::memory_order_relaxed;
			std::atomic_ref{s.site}.store(id, kRelaxed);
			std::atomic_ref{s.count}.fetch_add(1, kRelaxed);
			std::atomic_ref min{s.min};
			for (std::uint32_t was = min.load(kRelaxed);
			     sample < was && !min.compare_exchange_weak(was, sample, kRelaxed);) {}
			std::atomic_ref max{s.max};
			for (std::uint32_t was = max.load(kRelaxed);
			     sample > was && !max.compare_exchange_weak(was, sample, kRelaxed);) {}
			std::atomic_ref{s.sum}.fetch_add(sample, kRelaxed);
#endif
		}
	}

} // export

} // namespace deluge::profile
