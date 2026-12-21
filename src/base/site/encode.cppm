/// @file
/// @brief Site kinds and levels, argument types and their wire encoding: each at its exact width, little-endian;
///        `bool` one byte; a string a `u8` length and at most 64 bytes, or a capped text's own cap.

module;
#include "deluge_base_events.h"

export module deluge.base.site:encode;
import std;

export namespace deluge::site {

/// @brief What a site emits.
enum class Kind : std::uint8_t {
	Log = DELUGE_EVENTS_KIND_LOG,
	Contract = DELUGE_EVENTS_KIND_CONTRACT,
	Span = DELUGE_EVENTS_KIND_SPAN,
	Counter = DELUGE_EVENTS_KIND_COUNTER,
	Stat = DELUGE_EVENTS_KIND_STAT,
};

/// @brief Event levels, lowest first; `Off` is only a threshold.
enum class Level : std::uint8_t {
	Trace = DELUGE_EVENTS_TRACE,
	Debug = DELUGE_EVENTS_DEBUG,
	Info = DELUGE_EVENTS_INFO,
	Warn = DELUGE_EVENTS_WARN,
	Error = DELUGE_EVENTS_ERROR,
	Off = DELUGE_EVENTS_OFF,
};

/// @brief An argument's type, by the code a signature carries (`deluge_base_events.h`'s DELUGE_EVENTS_*).
enum class ArgType : std::uint8_t { U8 = 1, U16, U32, U64, I8, I16, I32, I64, Bool, F32, F64, Str };

/// @brief The most bytes of a string argument a frame carries.
inline constexpr std::size_t kMaxStringBytes = 64;

/// @brief Text cut to at most @p N bytes: a name or word of bounded length, so a call carrying several fits one frame.
///        On the wire it is any string (a `u8` length, then the bytes); only the frame budget counts it as N + 1 bytes
///        rather than 65.
template <std::size_t N>
struct Capped {
	static_assert(N >= 1 && N <= kMaxStringBytes, "a capped text holds 1 to 64 bytes");
	static constexpr std::size_t kMax = N;
	constexpr explicit Capped(std::string_view text) : text{text} {}
	std::string_view text;
};

/// @brief @p text as an argument of at most @p N bytes.
template <std::size_t N>
constexpr Capped<N> capped(std::string_view text) {
	return Capped<N>{text};
}

/// @brief @p text as an argument of at most @p N bytes; a null pointer logs as `(null)`.
template <std::size_t N>
constexpr Capped<N> capped(const char* text) {
	return Capped<N>{text == nullptr ? std::string_view{"(null)"} : std::string_view{text}};
}

/// @brief A Capped text, of any cap.
template <class T>
concept capped_text = requires(const T& v) { []<std::size_t N>(const Capped<N>&) {}(v); };

/// @brief A type that logs as another: an ADL-found `log_value(const T&)` returning a supported type.
template <class T>
concept has_log_value = requires(const T& v) { log_value(v); };

/// @brief The wire type of an argument of type @p T. Unsupported types fail to compile.
template <class T>
consteval ArgType arg_type_of() {
	using U = std::remove_cvref_t<T>;
	if constexpr (std::same_as<U, bool>) {
		return ArgType::Bool;
	}
	else if constexpr (std::is_enum_v<U>) {
		return arg_type_of<std::underlying_type_t<U>>();
	}
	else if constexpr (std::is_integral_v<U>) {
		constexpr std::array kUnsigned{ArgType::U8, ArgType::U16, ArgType::U32, ArgType::U64};
		constexpr std::array kSigned{ArgType::I8, ArgType::I16, ArgType::I32, ArgType::I64};
		constexpr std::size_t kIndex = std::bit_width(sizeof(U)) - 1;
		return std::is_signed_v<U> ? kSigned[kIndex] : kUnsigned[kIndex];
	}
	else if constexpr (std::same_as<U, float>) {
		return ArgType::F32;
	}
	else if constexpr (std::same_as<U, double>) {
		return ArgType::F64;
	}
	else if constexpr (capped_text<U> || std::convertible_to<const U&, std::string_view>) {
		return ArgType::Str;
	}
	else if constexpr (std::is_pointer_v<U>) {
		return sizeof(void*) == 4 ? ArgType::U32 : ArgType::U64;
	}
	else if constexpr (has_log_value<U>) {
		return arg_type_of<decltype(log_value(std::declval<const U&>()))>();
	}
	else {
		static_assert(false, "a log argument is an integer, bool, float, double, enum, pointer, string, or has a "
		                     "log_value(const T&) overload");
	}
}

/// @brief The most bytes an argument of type @p T takes in a frame.
template <class T>
consteval std::size_t max_encoded_size() {
	if constexpr (capped_text<std::remove_cvref_t<T>>) {
		return 1 + std::remove_cvref_t<T>::kMax;
	}
	switch (arg_type_of<T>()) {
	case ArgType::U8:
	case ArgType::I8:
	case ArgType::Bool:
		return 1;
	case ArgType::U16:
	case ArgType::I16:
		return 2;
	case ArgType::U32:
	case ArgType::I32:
	case ArgType::F32:
		return 4;
	case ArgType::U64:
	case ArgType::I64:
	case ArgType::F64:
		return 8;
	case ArgType::Str:
		return 1 + kMaxStringBytes;
	}
	return 0;
}

/// @brief A frame body under construction: the site id, then the arguments.
/// @tparam N The most bytes it holds; a caller sizes it from the arguments' max_encoded_size.
template <std::size_t N>
class Body {
public:
	/// @brief Append @p value as unsigned LEB128.
	constexpr void put_leb(std::uint64_t value) {
		do {
			auto byte = static_cast<std::uint8_t>(value & 0x7f);
			value >>= 7;
			if (value != 0) {
				byte |= 0x80;
			}
			bytes_[size_++] = byte;
		} while (value != 0);
	}

	/// @brief Append one argument in its wire encoding.
	template <class T>
	void put(const T& value) {
		using U = std::remove_cvref_t<T>;
		if constexpr (capped_text<U>) {
			put_string(value.text, U::kMax);
		}
		else if constexpr (arg_type_of<U>() == ArgType::Str) {
			put_string(value, kMaxStringBytes);
		}
		else if constexpr (std::is_enum_v<U>) {
			put(std::to_underlying(value));
		}
		else if constexpr (std::is_pointer_v<U>) {
			put(reinterpret_cast<std::uintptr_t>(value));
		}
		else if constexpr (has_log_value<U> && !std::is_arithmetic_v<U>) {
			put(log_value(value));
		}
		else {
			static_assert(std::endian::native == std::endian::little);
			const auto raw = std::bit_cast<std::array<std::uint8_t, sizeof(U)>>(value);
			std::ranges::copy(raw, std::span{bytes_}.subspan(size_).begin());
			size_ += raw.size();
		}
	}

	/// @brief The bytes written so far.
	[[nodiscard]] std::span<const std::uint8_t> view() const { return std::span{bytes_}.first(size_); }

private:
	template <class S>
	void put_string(const S& value, std::size_t cap) {
		std::string_view text;
		if constexpr (std::is_pointer_v<S>) {
			text = value == nullptr ? std::string_view{"(null)"} : std::string_view{value};
		}
		else {
			text = std::string_view{value};
		}
		std::size_t n = std::min(text.size(), cap);
		// Cut back to a UTF-8 boundary: never end inside a multi-byte character.
		while (n > 0 && n < text.size() && (static_cast<std::uint8_t>(text[n]) & 0xc0) == 0x80) {
			--n;
		}
		bytes_[size_++] = static_cast<std::uint8_t>(n);
		std::ranges::transform(text.substr(0, n), std::span{bytes_}.subspan(size_).begin(),
		                       [](char c) { return static_cast<std::uint8_t>(c); });
		size_ += n;
	}

	std::array<std::uint8_t, N> bytes_{};
	std::size_t size_ = 0;
};

} // namespace deluge::site
