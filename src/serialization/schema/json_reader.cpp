#include "serialization/schema/json_reader.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/source.h"
#include "serialization/value.h"

import std.compat;

namespace deluge::serialization::schema {
namespace {

/// The depth made room for at once, so that reading allocates nothing more for frames below it.
constexpr std::size_t kDepth = 16;

[[nodiscard]] bool is_digit(int c) {
	return c >= '0' && c <= '9';
}

/// @brief Append the UTF-8 encoding of @p codepoint to @p out.
void append_utf8(std::string& out, uint32_t codepoint) {
	const auto byte = [](uint32_t bits) { return static_cast<char>(bits); };
	if (codepoint <= 0x7F) {
		out += byte(codepoint);
	}
	else if (codepoint <= 0x7FF) {
		out += byte(0xC0 | (codepoint >> 6));
		out += byte(0x80 | (codepoint & 0x3F));
	}
	else if (codepoint <= 0xFFFF) {
		out += byte(0xE0 | (codepoint >> 12));
		out += byte(0x80 | ((codepoint >> 6) & 0x3F));
		out += byte(0x80 | (codepoint & 0x3F));
	}
	else {
		out += byte(0xF0 | (codepoint >> 18));
		out += byte(0x80 | ((codepoint >> 12) & 0x3F));
		out += byte(0x80 | ((codepoint >> 6) & 0x3F));
		out += byte(0x80 | (codepoint & 0x3F));
	}
}

/// @brief The character a one-letter escape stands for, or nothing when @p letter is not one.
[[nodiscard]] std::optional<char> simple_escape(int letter) {
	switch (letter) {
	case '"':
	case '\\':
	case '/':
		return static_cast<char>(letter);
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

/// @brief @p text read whole as a @p T: nothing unless all of it is one in range.
template <typename T>
[[nodiscard]] std::optional<T> read_whole(std::string_view text) {
	T value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (std::make_error_code(error) || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

/// The heap @p text owns beyond its object: its capacity and terminator, or nothing while it is inline.
[[nodiscard]] std::size_t heap_of(const std::string& text) {
	constexpr std::size_t kInline = std::string{}.capacity();
	return text.capacity() > kInline ? text.capacity() + 1 : 0;
}

} // namespace

JsonReader::JsonReader(Source& source) : source_{source} {
	position();
}

int JsonReader::byte() {
	while (at_ == chunk_.size()) {
		if (source_over_ || error_) {
			return kEnd;
		}
		chunk_ = source_.next();
		at_ = 0;
		if (chunk_.empty()) {
			source_over_ = true;
			if (source_.failed()) {
				fail();
			}
			return kEnd;
		}
	}
	return static_cast<unsigned char>(chunk_[at_]);
}

void JsonReader::advance() {
	if (chunk_[at_] == '\n') {
		++line_;
		column_ = 1;
	}
	else {
		++column_;
	}
	++at_;
}

void JsonReader::skip_whitespace() {
	// The run of whitespace left in each chunk at once: a song file is mostly indentation.
	while (byte() != kEnd) {
		std::size_t end = at_;
		while (end < chunk_.size()) {
			const char c = chunk_[end];
			if (c == '\n') {
				++line_;
				column_ = 1;
			}
			else if (c == ' ' || c == '\t' || c == '\r') {
				++column_;
			}
			else {
				break;
			}
			++end;
		}
		at_ = end;
		if (at_ < chunk_.size()) {
			return;
		}
	}
}

bool JsonReader::expect(char wanted) {
	if (byte() != wanted) {
		fail();
		return false;
	}
	advance();
	return true;
}

void JsonReader::fail() {
	if (!error_) {
		error_ = ParseError{.line = line_, .column = column_};
	}
	pending_ = Token::End;
}

void JsonReader::note_held() {
	const std::size_t held = (frames_.capacity() * sizeof(Frame)) + (keys_.capacity() * sizeof(keys_.front()))
	                         + keys_held_ + heap_of(token_);
	peak_ = std::max(peak_, held);
}

std::string& JsonReader::key_at(std::size_t depth) {
	if (keys_.capacity() == 0) {
		keys_.reserve(kDepth);
	}
	if (keys_.size() <= depth) {
		keys_.resize(depth + 1);
	}
	auto& key = keys_[depth];
	if (!key) {
		key = std::make_unique<std::string>();
		keys_held_ += sizeof(std::string);
	}
	return *key;
}

bool JsonReader::read_to_end() {
	skip();
	while (!frames_.empty()) {
		if (frames_.back().list) {
			while (next_item()) {}
		}
		else {
			while (next_key()) {}
		}
	}
	return done();
}

bool JsonReader::done() {
	if (error_ || !frames_.empty() || pending_ != Token::End) {
		return false;
	}
	skip_whitespace();
	if (byte() != kEnd) {
		fail();
	}
	return !error_;
}

Token JsonReader::peek() const {
	return pending_;
}

void JsonReader::position() {
	read_value_start();
	note_held();
}

void JsonReader::read_value_start() {
	pending_ = Token::End;
	if (error_) {
		return;
	}
	skip_whitespace();
	token_.clear();
	switch (byte()) {
	case '{':
		advance();
		pending_ = Token::Record;
		return;
	case '[':
		advance();
		pending_ = Token::List;
		return;
	case '"':
		if (read_string(token_)) {
			pending_ = Token::Text;
		}
		return;
	case 't':
		if (read_keyword("true")) {
			pending_ = Token::Boolean;
		}
		return;
	case 'f':
		if (read_keyword("false")) {
			pending_ = Token::Boolean;
		}
		return;
	case 'n':
		if (read_keyword("null")) {
			pending_ = Token::None;
		}
		return;
	default:
		if (read_number()) {
			pending_ = token_.find_first_of(".eE") == std::string::npos ? Token::Integer : Token::Real;
		}
		return;
	}
}

void JsonReader::open(bool list, Token wanted) {
	if (frames_.capacity() == 0) {
		frames_.reserve(kDepth);
	}
	const bool is_wanted = pending_ == wanted;
	if (is_wanted) {
		pending_ = Token::End;
	}
	else {
		skip();
	}
	frames_.push_back({.list = list, .over = !is_wanted});
	note_held();
}

void JsonReader::enter_record() {
	open(false, Token::Record);
}

void JsonReader::enter_list() {
	open(true, Token::List);
}

bool JsonReader::step(char close) {
	if (pending_ != Token::End) {
		skip();
	}
	Frame& frame = frames_.back();
	if (frame.over || error_) {
		frames_.pop_back();
		return false;
	}
	skip_whitespace();
	if (byte() == close) {
		advance();
		frames_.pop_back();
		return false;
	}
	if (frame.entered) {
		if (!expect(',')) {
			frames_.pop_back();
			return false;
		}
		skip_whitespace();
	}
	frame.entered = true;
	return true;
}

std::optional<std::string_view> JsonReader::next_key() {
	if (!step('}')) {
		return std::nullopt;
	}
	std::string& key = key_at(frames_.size() - 1);
	const std::size_t held_before = heap_of(key);
	key.clear();
	const bool read = byte() == '"' && read_string(key);
	keys_held_ += heap_of(key) - held_before;
	if (!read) {
		if (!error_) {
			fail();
		}
		frames_.pop_back();
		return std::nullopt;
	}
	skip_whitespace();
	if (!expect(':')) {
		frames_.pop_back();
		return std::nullopt;
	}
	position();
	if (error_) {
		frames_.pop_back();
		return std::nullopt;
	}
	return key;
}

bool JsonReader::next_item() {
	if (!step(']')) {
		return false;
	}
	position();
	if (error_) {
		frames_.pop_back();
		return false;
	}
	return true;
}

void JsonReader::skip() {
	switch (pending_) {
	case Token::Record:
		enter_record();
		while (next_key()) {}
		return;
	case Token::List:
		enter_list();
		while (next_item()) {}
		return;
	default:
		pending_ = Token::End;
		return;
	}
}

bool JsonReader::take(Token wanted) {
	const bool matches = pending_ == wanted;
	skip();
	return matches;
}

std::optional<int64_t> JsonReader::integer() {
	return take(Token::Integer) ? read_whole<int64_t>(token_) : std::nullopt;
}

std::optional<double> JsonReader::real() {
	if (pending_ == Token::Integer) {
		pending_ = Token::End;
		return read_whole<double>(token_);
	}
	return take(Token::Real) ? read_whole<double>(token_) : std::nullopt;
}

std::optional<bool> JsonReader::boolean() {
	return take(Token::Boolean) ? std::optional<bool>{token_ == "true"} : std::nullopt;
}

std::optional<std::string> JsonReader::text() {
	return take(Token::Text) ? std::optional<std::string>{token_} : std::nullopt;
}

Value JsonReader::value() {
	switch (pending_) {
	case Token::Record: {
		Value map = Value::make_map();
		enter_record();
		while (const auto key = next_key()) {
			std::string name{*key};
			map.set(std::move(name), value());
		}
		return map;
	}
	case Token::List: {
		Value list = Value::make_array();
		enter_list();
		while (next_item()) {
			list.append(value());
		}
		return list;
	}
	case Token::Integer:
	case Token::Real:
		pending_ = Token::End;
		return Value::make_number_text(token_);
	case Token::Boolean:
		pending_ = Token::End;
		return Value::make_bool(token_ == "true");
	case Token::Text:
		pending_ = Token::End;
		return Value::make_text(token_);
	case Token::None:
	case Token::End:
		pending_ = Token::End;
		return Value::make_null();
	}
	return Value::make_null();
}

bool JsonReader::read_string(std::string& out) {
	advance(); // the opening quote
	while (true) {
		const int c = byte();
		if (c < 0x20) { // kEnd is below 0x20 too
			fail();     // cut short, or a raw control character
			return false;
		}
		if (c == '"') {
			advance();
			return true;
		}
		if (c == '\\') {
			advance();
			if (!read_escape(out)) {
				return false;
			}
			continue;
		}
		// the run of plain bytes left in this chunk, at once
		std::size_t end = at_;
		while (end < chunk_.size()) {
			const auto b = static_cast<unsigned char>(chunk_[end]);
			if (b == '"' || b == '\\' || b < 0x20) {
				break;
			}
			++end;
		}
		out.append(chunk_.substr(at_, end - at_));
		column_ += static_cast<uint32_t>(end - at_);
		at_ = end;
	}
}

bool JsonReader::read_escape(std::string& out) {
	const int letter = byte();
	if (const auto simple = simple_escape(letter)) {
		advance();
		out += *simple;
		return true;
	}
	if (letter != 'u') {
		fail();
		return false;
	}
	advance();
	const auto high = read_hex4();
	if (!high) {
		return false;
	}
	if (*high >= 0xDC00 && *high <= 0xDFFF) {
		fail(); // a lone low surrogate
		return false;
	}
	if (*high < 0xD800 || *high > 0xDBFF) {
		append_utf8(out, *high);
		return true;
	}
	if (!expect('\\') || !expect('u')) {
		return false; // a lone high surrogate
	}
	const auto low = read_hex4();
	if (!low) {
		return false;
	}
	if (*low < 0xDC00 || *low > 0xDFFF) {
		fail();
		return false;
	}
	append_utf8(out, 0x10000 + ((*high - 0xD800) << 10) + (*low - 0xDC00));
	return true;
}

std::optional<uint32_t> JsonReader::read_hex4() {
	uint32_t value = 0;
	for (int digit = 0; digit < 4; ++digit) {
		const int c = byte();
		uint32_t nibble = 0;
		if (c >= '0' && c <= '9') {
			nibble = static_cast<uint32_t>(c - '0');
		}
		else if (c >= 'a' && c <= 'f') {
			nibble = static_cast<uint32_t>(c - 'a' + 10);
		}
		else if (c >= 'A' && c <= 'F') {
			nibble = static_cast<uint32_t>(c - 'A' + 10);
		}
		else {
			fail();
			return std::nullopt;
		}
		advance();
		value = (value << 4) | nibble;
	}
	return value;
}

bool JsonReader::read_keyword(std::string_view keyword) {
	for (const char wanted : keyword) {
		if (!expect(wanted)) {
			return false;
		}
	}
	token_ = keyword;
	return true;
}

bool JsonReader::read_digits() {
	// The run of digits left in each chunk at once.
	bool any = false;
	while (is_digit(byte())) {
		std::size_t end = at_;
		while (end < chunk_.size() && is_digit(static_cast<unsigned char>(chunk_[end]))) {
			++end;
		}
		token_.append(chunk_.substr(at_, end - at_));
		column_ += static_cast<uint32_t>(end - at_);
		at_ = end;
		any = true;
	}
	return any;
}

bool JsonReader::read_number() {
	if (byte() == '-') {
		token_ += '-';
		advance();
	}
	if (!is_digit(byte())) {
		fail();
		return false;
	}
	if (byte() == '0') {
		token_ += '0';
		advance();
	}
	else {
		(void)read_digits();
	}
	if (byte() == '.') {
		token_ += '.';
		advance();
		if (!read_digits()) {
			fail();
			return false;
		}
	}
	if (byte() == 'e' || byte() == 'E') {
		token_ += static_cast<char>(byte());
		advance();
		if (byte() == '+' || byte() == '-') {
			token_ += static_cast<char>(byte());
			advance();
		}
		if (!read_digits()) {
			fail();
			return false;
		}
	}
	return true;
}

} // namespace deluge::serialization::schema
