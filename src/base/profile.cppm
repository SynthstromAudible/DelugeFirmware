/// @file
/// @brief Profiling on the event stream: synchronous spans and counter samples on a channel, at trace, and stats
///        (`:stat`) the platform reports. `deluge-events --perfetto` turns a capture into a Perfetto trace.

module;
#include "libdeluge/trace.h"

export module deluge.base.profile;
import std;
export import deluge.base.log;
export import :stat;

export namespace deluge::profile {

using log::Level;

/// @brief Whether profiling is compiled in: spans, counters and stats are trace level, so a `DELUGE_LOG_FLOOR` above
///        trace removes them all.
inline constexpr bool kCompiled = Level::Trace >= log::kCompileFloor;

/// @brief The end of a span: its destructor writes the end frame of the span its owner began, in the same context.
class [[nodiscard]] SpanEnd {
public:
	/// @brief The end of the span site @p id began, or of none when @p id is 0.
	[[gnu::always_inline]] constexpr explicit SpanEnd(std::uintptr_t id) : id_{id} {}
	SpanEnd(const SpanEnd&) = delete;
	SpanEnd& operator=(const SpanEnd&) = delete;
	SpanEnd(SpanEnd&&) = delete;
	SpanEnd& operator=(SpanEnd&&) = delete;
	// constexpr: a module's in-class bodies are not inline, and below the floor the span must compile to nothing.
	[[gnu::always_inline]] constexpr ~SpanEnd() {
		if (id_ != 0) {
			site::Body<10> body;
			body.put_leb(id_);
			const auto bytes = body.view();
			deluge_trace_emit_span(bytes.data(), bytes.size(), true);
		}
	}

private:
	std::uintptr_t id_;
};

/// @brief Spans and counter samples on channel @p Name, at trace: the compile-time floor removes them, and the
///        channel's runtime level (shared with its log lines, debug until a host asks for trace) gates them.
///        `using audio = profile::Channel<"audio">;` then `const auto span = audio::span("block"_f);`.
template <site::fixed_string Name>
struct Channel {
	/// @brief A span from here to the end of the scope that holds the result, named by @p name and its arguments.
	///        Synchronous: it ends in the context it began, with nothing suspended between.
	template <site::fixed_string F, class... A>
	[[gnu::always_inline]] static SpanEnd span(site::fmt<F> /*name*/, const A&... args) {
		if constexpr (kCompiled) {
			constexpr const auto& kParsed = site::parsed_v<F>;
			static_assert(kParsed.error.empty(), kParsed.error);
			static_assert(kParsed.count == sizeof...(A), "the name's placeholders and the arguments differ in number");
			constexpr std::size_t kArgBytes = (site::max_encoded_size<A>() + ... + 0);
			// The platform appends one context byte.
			static_assert(kArgBytes + 1 <= log::kArgsCapacity, "the arguments can take more than a frame's bytes");
			if (log::Channel<Name>::admits(Level::Trace)) {
				const std::uintptr_t id =
				    site::site_id<Name, F, site::Kind::Span, Level::Trace, std::remove_cvref_t<A>...>();
				site::Body<10 + kArgBytes> body;
				body.put_leb(id);
				(body.put(args), ...);
				const auto bytes = body.view();
				deluge_trace_emit_span(bytes.data(), bytes.size(), false);
				return SpanEnd{id};
			}
		}
		return SpanEnd{0};
	}

	/// @brief One sample, @p value, of the counter track @p name names.
	template <site::fixed_string F, class T>
	[[gnu::always_inline]] static void count(site::fmt<F> /*name*/, const T& value) {
		if constexpr (kCompiled) {
			static_assert(site::parsed_v<F>.error.empty() && site::parsed_v<F>.count == 0,
			              "a counter's name has no placeholders: its one value is the sample");
			if (log::Channel<Name>::admits(Level::Trace)) {
				site::Body<10 + site::max_encoded_size<T>()> body;
				body.put_leb(site::site_id<Name, F, site::Kind::Counter, Level::Trace, std::remove_cvref_t<T>>());
				body.put(value);
				const auto bytes = body.view();
				deluge_trace_emit(bytes.data(), bytes.size());
			}
		}
	}
};

/// @brief The render: each block, and the players and master in it. A handful of spans a block, within 1% of it.
using audio = Channel<"audio">;
/// @brief The render's detail: each output, track chain and sound's effects. Tens of spans a block, about 8.6 µs
///        each on the device: on only to drill into a block.
using audio_detail = Channel<"audio_detail">;
/// @brief The UI's frames.
using ui = Channel<"ui">;

} // namespace deluge::profile
