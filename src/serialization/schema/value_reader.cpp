#include "serialization/schema/value_reader.h"
#include "serialization/schema/reader.h"
#include "serialization/value.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace deluge::serialization::schema {
namespace {

[[nodiscard]] bool is_whole(std::string_view number) {
	return number.find_first_of(".eE") == std::string_view::npos;
}

} // namespace

Token ValueReader::peek() const {
	if (current_ == nullptr) {
		return Token::End;
	}
	if (current_->is_map()) {
		return Token::Record;
	}
	if (current_->is_array()) {
		return Token::List;
	}
	if (current_->is_number()) {
		return is_whole(current_->str()) ? Token::Integer : Token::Real;
	}
	if (current_->is_null()) {
		return Token::None;
	}
	return current_->is_bool() ? Token::Boolean : Token::Text;
}

void ValueReader::push_frame() {
	if (frames_.capacity() == 0) {
		frames_.reserve(kDepth);
	}
	frames_.push_back({.node = take()});
}

void ValueReader::enter_record() {
	push_frame();
}

std::optional<std::string_view> ValueReader::next_key() {
	Frame& frame = frames_.back();
	const auto& entries = frame.node->entries();
	if (frame.next == entries.size()) {
		frames_.pop_back();
		return std::nullopt;
	}
	const auto& [key, value] = entries[frame.next++];
	current_ = &value;
	return key;
}

void ValueReader::enter_list() {
	push_frame();
}

bool ValueReader::next_item() {
	Frame& frame = frames_.back();
	const auto& items = frame.node->items();
	if (frame.next == items.size()) {
		frames_.pop_back();
		return false;
	}
	current_ = &items[frame.next++];
	return true;
}

std::optional<int64_t> ValueReader::integer() {
	const Value* node = take();
	if (node == nullptr || !node->is_number() || !is_whole(node->str())) {
		return std::nullopt;
	}
	return node->as_integer();
}

std::optional<double> ValueReader::real() {
	const Value* node = take();
	return node != nullptr ? node->as_real() : std::nullopt;
}

std::optional<bool> ValueReader::boolean() {
	const Value* node = take();
	return node != nullptr ? node->as_bool() : std::nullopt;
}

std::optional<std::string> ValueReader::text() {
	const Value* node = take();
	if (node == nullptr || !node->is_text()) {
		return std::nullopt;
	}
	return node->str();
}

Value ValueReader::value() {
	const Value* node = take();
	return node != nullptr ? *node : Value::make_null();
}

const Value* ValueReader::take() {
	return std::exchange(current_, nullptr);
}

} // namespace deluge::serialization::schema
