/// @file
/// @brief The assembly that writes a site's device-form record into `.deluge.sites` and loads its id: the
///        always-inlined `site_id()` of a device build emits it at the call site.

module;
#include "libdeluge/events.h"

export module deluge.base.site:assembly;
import std;
import :text;
import :encode;

export namespace deluge::site {

/// @brief Assembly text built at compile time, sized by the caller.
template <std::size_t N>
class AsmText {
public:
	constexpr void put(std::string_view s) {
		for (char c : s) {
			text_[count_++] = c;
		}
	}
	constexpr void put_uint(std::uint32_t v) {
		std::array<char, 10> digits{};
		std::size_t n = 0;
		do {
			digits[n++] = static_cast<char>('0' + v % 10);
			v /= 10;
		} while (v != 0);
		while (n != 0) {
			text_[count_++] = digits[--n];
		}
	}
	/// @brief @p s inside an `.ascii "…"` of an asm statement with operands: `"` and `\` escaped, `%` doubled, and
	///        control and non-ASCII bytes as three-digit octal escapes.
	constexpr void put_ascii(std::string_view s) {
		for (char c : s) {
			const auto byte = static_cast<std::uint8_t>(c);
			if (c == '"' || c == '\\') {
				text_[count_++] = '\\';
				text_[count_++] = c;
			}
			else if (c == '%') {
				text_[count_++] = '%';
				text_[count_++] = '%';
			}
			else if (byte < 0x20 || byte >= 0x7f) {
				text_[count_++] = '\\';
				text_[count_++] = static_cast<char>('0' + (byte >> 6));
				text_[count_++] = static_cast<char>('0' + ((byte >> 3) & 7));
				text_[count_++] = static_cast<char>('0' + (byte & 7));
			}
			else {
				text_[count_++] = c;
			}
		}
	}
	[[nodiscard]] constexpr std::string_view view() const { return {text_.data(), count_}; }
	// The asm statement's string operand takes anything with data() and size().
	[[nodiscard]] constexpr const char* data() const { return text_.data(); }
	[[nodiscard]] constexpr std::size_t size() const { return count_; }

private:
	std::array<char, N> text_{};
	std::size_t count_ = 0;
};

/// @brief Room for a record's assembly: the fixed lines, each string at its worst (4 bytes a byte) and 4 bytes a type.
template <std::size_t ChannelLength, std::size_t FormatLength, std::size_t Args>
inline constexpr std::size_t kAsmCapacity = 320 + 4 * (ChannelLength + FormatLength) + 4 * Args;

/// @brief The assembly of a site's device record, on channel @p Channel with format @p F, kind @p K, level @p L and
///        arguments @p A...: the label, the record (`DelugeEventsDeviceSite`, the type codes, the channel, the format)
///        link-ordered to the calling code so it is collected with it, and a `movw` of the record's offset, which
///        the image's site fragment (deluge-events-emit's `deluge_events_sites.x`) makes the site id.
template <fixed_string Channel, fixed_string F, Kind K, Level L, class... A>
consteval auto device_record_asm() {
	static_assert(Channel.kLength <= 255, "a channel name is at most 255 bytes");
	static_assert(F.kLength <= 65535, "a format is at most 65535 bytes");
	static_assert(sizeof...(A) <= 255, "a site has at most 255 arguments");
	AsmText<kAsmCapacity<Channel.kLength, F.kLength, sizeof...(A)>> a;
	a.put(".Lsite_at%=:\n.pushsection .deluge.sites,\"o\",%%progbits,.Lsite_at%=\n.balign 4\n.Lsite_rec%=:\n");
	a.put(".long .Lsite_at%=\n.byte ");
	a.put_uint(std::to_underlying(K));
	a.put(", ");
	a.put_uint(std::to_underlying(L));
	a.put(", ");
	a.put_uint(sizeof...(A));
	a.put(", ");
	a.put_uint(Channel.kLength);
	a.put("\n.short ");
	a.put_uint(F.kLength);
	a.put(", 0\n");
	if constexpr (sizeof...(A) != 0) {
		a.put(".byte ");
		bool first = true;
		for (std::uint8_t code : {static_cast<std::uint8_t>(arg_type_of<A>())...}) {
			if (!first) {
				a.put(", ");
			}
			first = false;
			a.put_uint(code);
		}
		a.put("\n");
	}
	a.put(".ascii \"");
	a.put_ascii(Channel.view());
	a.put("\"\n.ascii \"");
	a.put_ascii(F.view());
	a.put("\"\n.popsection\nmovw %0, :lower16:.Lsite_rec%=\n");
	return a;
}

/// @brief device_record_asm's text, kept as a constant so the asm statement can name it.
template <fixed_string Channel, fixed_string F, Kind K, Level L, class... A>
inline constexpr auto device_record_asm_v = device_record_asm<Channel, F, K, L, A...>();

static_assert(sizeof(DelugeEventsDeviceSite) == 12 && offsetof(DelugeEventsDeviceSite, at) == 0
                  && offsetof(DelugeEventsDeviceSite, kind) == 4 && offsetof(DelugeEventsDeviceSite, level) == 5
                  && offsetof(DelugeEventsDeviceSite, arg_count) == 6
                  && offsetof(DelugeEventsDeviceSite, channel_len) == 7
                  && offsetof(DelugeEventsDeviceSite, format_len) == 8 && offsetof(DelugeEventsDeviceSite, flags) == 10,
              "device_record_asm writes DelugeEventsDeviceSite's fields in this order: .long, 4 × .byte, 2 × .short");

} // namespace deluge::site
