/// @file
/// @brief Format text as a type, and the format grammar the event decoder shares.

export module deluge.base.site:text;
import std;

export namespace deluge::site {

/// @brief A string literal as a structural value, so it can be a template argument.
template <std::size_t N>
struct fixed_string {
	std::array<char, N> text{};

	/// @brief Copy a string literal, its NUL included. Implicit: a literal converts to it as a template argument.
	consteval fixed_string(const char (&in)[N]) { // NOLINT(*-explicit-constructor,*-avoid-c-arrays)
		std::copy_n(in, N, text.begin());
	}

	/// @brief The text, without the NUL.
	[[nodiscard]] constexpr std::string_view view() const { return {text.data(), N - 1}; }

	/// @brief Bytes in the text, without the NUL.
	static constexpr std::size_t kLength = N - 1;
};

/// @brief A format text, carried in the type: `"…"_f` makes one, and a log call deduces the text from it.
template <fixed_string F>
struct fmt {};

namespace literals {

/// @brief `"loaded {} samples"_f`: the format text as a `fmt<…>` value.
/// @note Not `consteval`: Clang 23.1 can leave a call to it for the linker, which then finds no such function.
template <fixed_string F>
constexpr fmt<F> operator""_f() {
	return {};
}

} // namespace literals

/// @brief How the decoder shows a placeholder's value.
enum class Hint : std::uint8_t { None, LowerHex, UpperHex, Binary, Micros, Millis };

/// @brief One `{…}` in a format text.
struct Placeholder {
	std::string_view name; ///< Empty when unnamed.
	Hint hint = Hint::None;
};

/// @brief A format text's placeholders, or why it is rejected.
template <std::size_t Max>
struct ParsedFormat {
	std::array<Placeholder, Max> placeholders{};
	std::size_t count = 0;
	std::string_view error; ///< Empty when the text is valid.
};

namespace detail {

constexpr bool ident_start(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

constexpr bool is_identifier(std::string_view name) {
	const auto rest = [](char c) { return ident_start(c) || (c >= '0' && c <= '9'); };
	return !name.empty() && ident_start(name.front()) && std::ranges::all_of(name, rest);
}

/// @brief The hint a placeholder's text after `:` names, if any.
constexpr std::optional<Hint> hint_named(std::string_view name) {
	constexpr std::array<std::pair<std::string_view, Hint>, 6> kHints{{
	    {"", Hint::None},
	    {"x", Hint::LowerHex},
	    {"X", Hint::UpperHex},
	    {"b", Hint::Binary},
	    {"us", Hint::Micros},
	    {"ms", Hint::Millis},
	}};
	for (const auto& [text, hint] : kHints) {
		if (text == name) {
			return hint;
		}
	}
	return std::nullopt;
}

/// @brief Add the placeholder whose text between the braces is @p inside to @p out.
/// @return Why it is rejected; empty when it is valid.
template <std::size_t Max>
constexpr std::string_view add_placeholder(std::string_view inside, ParsedFormat<Max>& out) {
	const std::size_t colon = inside.find(':');
	const std::string_view name = inside.substr(0, colon);
	const std::string_view hint_text = colon == std::string_view::npos ? "" : inside.substr(colon + 1);
	if (!name.empty() && !is_identifier(name)) {
		return "a placeholder's name is an identifier";
	}
	const auto taken = std::span{out.placeholders}.first(out.count);
	if (!name.empty() && std::ranges::contains(taken, name, &Placeholder::name)) {
		return "two placeholders share a name";
	}
	const std::optional<Hint> hint = hint_named(hint_text);
	if (!hint) {
		return "an unknown hint: use x, X, b, us or ms";
	}
	out.placeholders[out.count++] = {.name = name, .hint = *hint};
	return {};
}

} // namespace detail

/// @brief Parse a format text: `{{` and `}}` are literal braces; a placeholder is `{`, an optional identifier name,
///        an optional `:` and hint (`x`, `X`, `b`, `us`, `ms`), and `}`; names are unique.
/// @tparam Max At least one more than the text's `{` count.
template <std::size_t Max>
consteval ParsedFormat<Max> parse_format(std::string_view s) {
	ParsedFormat<Max> out;
	for (std::size_t i = 0; i < s.size() && out.error.empty(); ++i) {
		const char c = s[i];
		if ((c == '{' || c == '}') && i + 1 < s.size() && s[i + 1] == c) {
			++i;
		}
		else if (c == '}') {
			out.error = "a lone '}' in the format text: write '}}' for a brace";
		}
		else if (c == '{') {
			const std::size_t close = s.find('}', i + 1);
			if (close == std::string_view::npos) {
				out.error = "a '{' with no '}' in the format text";
			}
			else {
				out.error = detail::add_placeholder(s.substr(i + 1, close - i - 1), out);
				i = close;
			}
		}
	}
	return out;
}

/// @brief The parse of @p F.
template <fixed_string F>
inline constexpr auto parsed_v = parse_format<std::ranges::count(F.view(), '{') + 1>(F.view());

} // namespace deluge::site
