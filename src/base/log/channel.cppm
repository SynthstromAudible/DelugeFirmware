/// @file
/// @brief Channels: a named source of log lines with a compile-time floor and a runtime level.

module;
#include "libdeluge/events.h"
#include "libdeluge/trace.h"

export module deluge.base.log:channel;
import std;
import deluge.base.site;

export namespace deluge::log {

using site::Level;

namespace literals {
using site::literals::operator""_f;
} // namespace literals

/// @brief The lowest level any channel compiles in (`DELUGE_LOG_FLOOR`; `Off` in Release).
inline constexpr Level kCompileFloor = static_cast<Level>(DELUGE_LOG_FLOOR);

/// @brief The most argument bytes one call may carry, so a call's frame stays within 128 bytes (a C++ call's budget,
///        under the stream's 256-byte frame cap): 128 less the length byte, a 5-byte time delta and a 3-byte site id.
inline constexpr std::size_t kArgsCapacity = 119;

/// @brief Register a channel's runtime level with the host sink, so `DELUGE_LOG` and `set_level_from` reach it. Where
///        the platform owns the event stream, it does nothing.
void register_channel(std::string_view name, std::atomic<std::uint8_t>& level);

/// @brief Register a stat with the host sink, so `deluge_stats_report_now` reports it. Where the platform owns the
///        event stream, it does nothing: the device finds its stats in `.deluge.stats`.
void register_stat(::DelugeStat& stat);

/// @brief @p name's text without its NUL: a channel name record's bytes.
template <std::size_t N>
consteval std::array<char, N - 1> name_bytes(const site::fixed_string<N>& name) {
	std::array<char, N - 1> out{};
	std::copy_n(name.text.begin(), N - 1, out.begin());
	return out;
}

/// @brief A named source of log lines. Name one per area, beside its code, then log through it:
///        `using storage = log::Channel<"storage">;` and `storage::info("loaded {count} samples"_f, n)`.
/// @tparam Name    The channel's name, as `DELUGE_LOG` and the decoder show it.
/// @tparam Default The channel's floor: calls below it compile out, and its runtime level starts there.
template <site::fixed_string Name, Level Default = Level::Debug>
class Channel {
public:
	/// @brief Calls below this level compile to nothing.
	static constexpr Level kFloor = std::max(Default, kCompileFloor);

	/// @brief The channel's name.
	static constexpr std::string_view kName = Name.view();

	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static void trace(site::fmt<F> format, const A&... args) {
		emit<Level::Trace>(format, args...);
	}
	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static void debug(site::fmt<F> format, const A&... args) {
		emit<Level::Debug>(format, args...);
	}
	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static void info(site::fmt<F> format, const A&... args) {
		emit<Level::Info>(format, args...);
	}
	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static void warn(site::fmt<F> format, const A&... args) {
		emit<Level::Warn>(format, args...);
	}
	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static void error(site::fmt<F> format, const A&... args) {
		emit<Level::Error>(format, args...);
	}

	/// @brief The runtime level: calls below it return after one relaxed load.
	static std::atomic<std::uint8_t>& level() { return runtime_level; }

	/// @brief Whether a call at @p l gets past the runtime level. The channel is registered (and, on the device, its
	///        record kept) by any code that asks: `deluge.base.profile` gates its spans and counters here.
	[[gnu::always_inline]] static bool admits(Level l) {
		static_cast<void>(kRegistered);
#if DELUGE_SITE_DEVICE_RECORDS
		static_cast<void>(&kChannelRecord);
		static_cast<void>(&kNameRecord);
#endif
		return std::to_underlying(l) >= runtime_level.load(std::memory_order_relaxed);
	}

private:
	static inline std::atomic<std::uint8_t> runtime_level{std::to_underlying(Default)};

public:
	/// @brief The runtime level's address, for a record that names it at compile time (a stat's).
	static constexpr std::atomic<std::uint8_t>* kLevel = &runtime_level;

private:
	static inline const bool kRegistered = (register_channel(Name.view(), runtime_level), true);
#if DELUGE_SITE_DEVICE_RECORDS
	/// @brief The channel's record in `.deluge.channels`: its name's hash and its level, which a host's level command
	///        reaches by hash.
	static constexpr std::uint32_t kHash = site::channel_hash(Name.view());
	[[gnu::used, gnu::section(".deluge.channels")]] static inline constinit const ::DelugeEventsChannel kChannelRecord{
	    .hash = kHash, .level = &runtime_level};

	/// @brief The channel's name record in `.deluge.channel_names`, never loaded: its length, then its name, which a
	///        host lists the channel by.
	struct NameRecord {
		std::uint8_t length;
		std::array<char, Name.kLength> text;
	};
	static_assert(Name.kLength > 0 && Name.kLength <= 255, "a channel's name is 1 to 255 bytes");
	static_assert(alignof(NameRecord) == 1 && sizeof(NameRecord) == 1 + Name.kLength);
	[[gnu::used, gnu::section(".deluge.channel_names")]] static inline constinit const NameRecord kNameRecord{
	    .length = static_cast<std::uint8_t>(Name.kLength), .text = name_bytes(Name)};
#endif

	template <Level L, site::fixed_string F, class... A>
	[[gnu::always_inline]] static void emit(site::fmt<F> /*format*/, const A&... args) {
		if constexpr (L >= kFloor) {
			constexpr const auto& kParsed = site::parsed_v<F>;
			static_assert(kParsed.error.empty(), kParsed.error);
			static_assert(kParsed.count == sizeof...(A),
			              "the format's placeholders and the arguments differ in number");
			constexpr std::size_t kArgBytes = (site::max_encoded_size<A>() + ... + 0);
			static_assert(kArgBytes <= kArgsCapacity, "the arguments can take more than a frame's 119 bytes");
			if (!admits(L)) {
				return;
			}
			site::Body<10 + kArgBytes> body;
			body.put_leb(site::site_id<Name, F, site::Kind::Log, L, std::remove_cvref_t<A>...>());
			(body.put(args), ...);
			const auto bytes = body.view();
			deluge_trace_emit(bytes.data(), bytes.size());
		}
	}
};

} // namespace deluge::log
