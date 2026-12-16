#include "serialization/parse_json.h"

#include <cctype>
#include <charconv>
#include <cstdint>

namespace deluge::serialization {

namespace {

/// Minimal recursive-descent JSON parser. All failure paths return
/// std::nullopt (or false, for the string helper) rather than throwing --
/// malformed input is an expected, common outcome for this parser, not an
/// exceptional one.
class Parser {
public:
	explicit Parser(std::string_view json) : text_(json) {}

	[[nodiscard]] std::optional<Value> parse_document() {
		skip_whitespace();
		auto value = parse_value();
		if (!value) {
			return std::nullopt;
		}
		skip_whitespace();
		if (pos_ != text_.size()) {
			return std::nullopt; // trailing garbage
		}
		return value;
	}

private:
	std::string_view text_;
	size_t pos_ = 0;

	[[nodiscard]] bool at_end() const { return pos_ >= text_.size(); }
	[[nodiscard]] char peek() const { return text_[pos_]; }

	void skip_whitespace() {
		while (!at_end()) {
			switch (peek()) {
			case ' ':
			case '\t':
			case '\n':
			case '\r':
				++pos_;
				break;
			default:
				return;
			}
		}
	}

	// Consumes `c` if it's next in the stream; returns false (without
	// consuming) otherwise.
	[[nodiscard]] bool consume(char c) {
		if (at_end() || peek() != c) {
			return false;
		}
		++pos_;
		return true;
	}

	[[nodiscard]] std::optional<Value> parse_value() {
		if (at_end()) {
			return std::nullopt;
		}
		switch (peek()) {
		case '{':
			return parse_object();
		case '[':
			return parse_array();
		case '"':
			return parse_string_value();
		default:
			return parse_literal_or_number();
		}
	}

	[[nodiscard]] std::optional<Value> parse_object() {
		if (!consume('{')) {
			return std::nullopt;
		}
		Value obj = Value::make_map();
		skip_whitespace();
		if (consume('}')) {
			return obj;
		}
		while (true) {
			skip_whitespace();
			if (at_end() || peek() != '"') {
				return std::nullopt; // keys must be quoted strings
			}
			auto key = parse_quoted_string();
			if (!key) {
				return std::nullopt;
			}
			skip_whitespace();
			if (!consume(':')) {
				return std::nullopt;
			}
			skip_whitespace();
			auto value = parse_value();
			if (!value) {
				return std::nullopt;
			}
			obj.set(std::move(*key), std::move(*value));
			skip_whitespace();
			if (consume(',')) {
				continue;
			}
			if (consume('}')) {
				break;
			}
			return std::nullopt; // missing ',' or '}'
		}
		return obj;
	}

	[[nodiscard]] std::optional<Value> parse_array() {
		if (!consume('[')) {
			return std::nullopt;
		}
		Value arr = Value::make_array();
		skip_whitespace();
		if (consume(']')) {
			return arr;
		}
		while (true) {
			skip_whitespace();
			auto value = parse_value();
			if (!value) {
				return std::nullopt;
			}
			arr.append(std::move(*value));
			skip_whitespace();
			if (consume(',')) {
				continue;
			}
			if (consume(']')) {
				break;
			}
			return std::nullopt; // missing ',' or ']'
		}
		return arr;
	}

	[[nodiscard]] std::optional<Value> parse_string_value() {
		auto s = parse_quoted_string();
		if (!s) {
			return std::nullopt;
		}
		return Value::make_scalar(std::move(*s));
	}

	// Appends the UTF-8 encoding of `codepoint` to `out`.
	static void append_utf8(std::string& out, uint32_t codepoint) {
		if (codepoint <= 0x7F) {
			out.push_back(static_cast<char>(codepoint));
		}
		else if (codepoint <= 0x7FF) {
			out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
			out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
		}
		else if (codepoint <= 0xFFFF) {
			out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
			out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
		}
		else {
			out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
			out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
		}
	}

	// Parses exactly 4 hex digits starting at pos_, advancing past them.
	[[nodiscard]] std::optional<uint32_t> parse_hex4() {
		if (pos_ + 4 > text_.size()) {
			return std::nullopt;
		}
		uint32_t value = 0;
		auto [ptr, ec] = std::from_chars(text_.data() + pos_, text_.data() + pos_ + 4, value, 16);
		if (ec != std::errc{} || ptr != text_.data() + pos_ + 4) {
			return std::nullopt;
		}
		pos_ += 4;
		return value;
	}

	// Parses a JSON string literal (including surrounding quotes) and returns
	// its unescaped contents, without the quotes.
	[[nodiscard]] std::optional<std::string> parse_quoted_string() {
		if (!consume('"')) {
			return std::nullopt;
		}
		std::string out;
		while (true) {
			if (at_end()) {
				return std::nullopt; // unterminated string
			}
			char c = peek();
			if (c == '"') {
				++pos_;
				return out;
			}
			if (static_cast<unsigned char>(c) < 0x20) {
				return std::nullopt; // raw control character, must be escaped
			}
			if (c != '\\') {
				out.push_back(c);
				++pos_;
				continue;
			}
			// Escape sequence.
			++pos_;
			if (!append_escape(out)) {
				return std::nullopt;
			}
		}
	}

	/// @brief The character a one-letter escape stands for.
	/// @param letter The letter after the backslash.
	/// @return The character, or nullopt when @p letter is not a one-letter escape.
	[[nodiscard]] static std::optional<char> simple_escape(char letter) {
		switch (letter) {
		case '"':
		case '\\':
		case '/':
			return letter;
		case 'b':
			return '\b';
		case 'f':
			return '\f';
		case 'n':
			return '\n';
		case 'r':
			return '\r';
		case 't':
			return '\t';
		default:
			return std::nullopt;
		}
	}

	/// @brief Read a `\u` escape's code point, joining a UTF-16 surrogate pair; the reader is after the `u`.
	/// @return The code point, or nullopt for bad hex digits or a lone or invalid surrogate.
	[[nodiscard]] std::optional<uint32_t> parse_unicode_escape() {
		const auto hi = parse_hex4();
		if (!hi) {
			return std::nullopt;
		}
		if (*hi >= 0xDC00 && *hi <= 0xDFFF) {
			return std::nullopt; // lone low surrogate
		}
		if (*hi < 0xD800 || *hi > 0xDBFF) {
			return hi;
		}
		if (pos_ + 1 >= text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
			return std::nullopt; // lone high surrogate
		}
		pos_ += 2;
		const auto lo = parse_hex4();
		if (!lo || *lo < 0xDC00 || *lo > 0xDFFF) {
			return std::nullopt; // missing/invalid low surrogate
		}
		return 0x10000 + ((*hi - 0xD800) << 10) + (*lo - 0xDC00);
	}

	/// @brief Read the escape after a backslash and append what it stands for to @p out.
	/// @param out The string being read.
	/// @return Whether the escape was valid.
	bool append_escape(std::string& out) {
		if (at_end()) {
			return false;
		}
		const char letter = peek();
		++pos_;
		if (const auto simple = simple_escape(letter)) {
			out.push_back(*simple);
			return true;
		}
		if (letter != 'u') {
			return false; // invalid escape
		}
		const auto code_point = parse_unicode_escape();
		if (!code_point) {
			return false;
		}
		append_utf8(out, *code_point);
		return true;
	}

	// Parses `true`/`false`/`null`, or a JSON number, storing the raw token
	// text verbatim (no escaping applies to these forms).
	[[nodiscard]] std::optional<Value> parse_literal_or_number() {
		static constexpr std::string_view kTrue = "true";
		static constexpr std::string_view kFalse = "false";
		static constexpr std::string_view kNull = "null";
		for (std::string_view keyword : {kTrue, kFalse, kNull}) {
			if (text_.substr(pos_, keyword.size()) == keyword) {
				pos_ += keyword.size();
				return Value::make_scalar(std::string(keyword), ScalarKind::LITERAL);
			}
		}
		return parse_number();
	}

	/// @brief Whether the character at the reading position is a decimal digit.
	[[nodiscard]] bool at_digit() const { return !at_end() && std::isdigit(static_cast<unsigned char>(peek())) != 0; }

	/// @brief Step over a run of digits.
	/// @return Whether there was at least one.
	bool skip_digits() {
		const size_t start = pos_;
		while (at_digit()) {
			++pos_;
		}
		return pos_ != start;
	}

	[[nodiscard]] std::optional<Value> parse_number() {
		const size_t start = pos_;
		if (!at_end() && peek() == '-') {
			++pos_;
		}
		if (!at_digit()) {
			return std::nullopt;
		}
		if (peek() == '0') {
			++pos_;
		}
		else {
			skip_digits();
		}
		if (!at_end() && peek() == '.') {
			++pos_;
			if (!skip_digits()) {
				return std::nullopt; // digits required after decimal point
			}
		}
		if (!at_end() && (peek() == 'e' || peek() == 'E')) {
			++pos_;
			if (!at_end() && (peek() == '+' || peek() == '-')) {
				++pos_;
			}
			if (!skip_digits()) {
				return std::nullopt; // digits required in exponent
			}
		}
		return Value::make_scalar(std::string(text_.substr(start, pos_ - start)), ScalarKind::NUMBER);
	}
};

} // namespace

std::optional<Value> parse_json(std::string_view json) {
	Parser parser(json);
	return parser.parse_document();
}

} // namespace deluge::serialization
