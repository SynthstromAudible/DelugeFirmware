#include "serialization/schema/json_writer.h"
#include "serialization/sink.h"
#include "serialization/value.h"

import std.compat;

namespace deluge::serialization::schema {
namespace {

/// The deepest nesting written without growing the frame stack.
constexpr std::size_t kDepth = 16;

constexpr std::string_view kTabs = "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t";

/// @brief The escape @p c needs inside a JSON string, or nothing when it goes in as is.
std::optional<std::string_view> escape_of(unsigned char c, std::array<char, 6>& scratch) {
	switch (c) {
	case '"':
		return "\\\"";
	case '\\':
		return "\\\\";
	case '\n':
		return "\\n";
	case '\t':
		return "\\t";
	case '\r':
		return "\\r";
	default:
		if (c >= 0x20) {
			return std::nullopt;
		}
		static constexpr std::string_view kHex = "0123456789abcdef";
		scratch = {'\\', 'u', '0', '0', kHex[c >> 4], kHex[c & 0xF]};
		return std::string_view{scratch.data(), scratch.size()};
	}
}

} // namespace

JsonWriter::JsonWriter(Sink& sink) : sink_{sink} {
	frames_.reserve(kDepth);
}

void JsonWriter::begin_record() {
	open('{', false);
}

void JsonWriter::key(std::string_view name) {
	next_entry();
	quoted(name);
	sink_.write(": ");
}

void JsonWriter::end_record() {
	close('}');
}

void JsonWriter::begin_list() {
	open('[', true);
}

void JsonWriter::end_list() {
	close(']');
}

void JsonWriter::integer(int64_t value) {
	std::array<char, 24> digits{};
	const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
	bare({digits.data(), end});
}

void JsonWriter::boolean(bool value) {
	bare(value ? "true" : "false");
}

void JsonWriter::text(std::string_view value) {
	begin_value();
	quoted(value);
	end_value();
}

void JsonWriter::real(double value) {
	real_of(value);
}

void JsonWriter::real(float value) {
	real_of(value);
}

void JsonWriter::null() {
	bare("null");
}

void JsonWriter::value(const Value& subtree) {
	switch (subtree.type()) {
	case Value::Type::Scalar:
		if (subtree.is_text()) {
			text(subtree.str());
		}
		else {
			bare(subtree.str());
		}
		return;
	case Value::Type::Map:
		begin_record();
		for (const auto& [name, entry] : subtree.entries()) {
			key(name);
			value(entry);
		}
		end_record();
		return;
	case Value::Type::Array:
		begin_list();
		for (const Value& item : subtree.items()) {
			value(item);
		}
		end_list();
		return;
	}
}

void JsonWriter::open(char bracket, bool list) {
	begin_value();
	sink_.write({&bracket, 1});
	frames_.push_back({.list = list});
}

void JsonWriter::close(char bracket) {
	const Frame frame = frames_.back();
	frames_.pop_back();
	if (!frame.empty) {
		sink_.write("\n");
		indent();
	}
	sink_.write({&bracket, 1});
	end_value();
}

void JsonWriter::begin_value() {
	if (!frames_.empty() && frames_.back().list) {
		next_entry();
	}
}

void JsonWriter::end_value() {
	if (frames_.empty()) {
		sink_.write("\n");
	}
}

void JsonWriter::next_entry() {
	Frame& frame = frames_.back();
	sink_.write(frame.empty ? "\n" : ",\n");
	frame.empty = false;
	indent();
}

void JsonWriter::indent() {
	for (std::size_t depth = frames_.size(); depth > 0;) {
		const std::size_t tabs = std::min(depth, kTabs.size());
		sink_.write(kTabs.substr(0, tabs));
		depth -= tabs;
	}
}

void JsonWriter::bare(std::string_view text) {
	begin_value();
	sink_.write(text);
	end_value();
}

void JsonWriter::quoted(std::string_view text) {
	sink_.write("\"");
	std::array<char, 6> scratch{};
	std::size_t run = 0; // the start of the bytes not yet written, which need no escape
	for (std::size_t at = 0; at < text.size(); ++at) {
		if (const auto escaped = escape_of(static_cast<unsigned char>(text[at]), scratch)) {
			sink_.write(text.substr(run, at - run));
			sink_.write(*escaped);
			run = at + 1;
		}
	}
	sink_.write(text.substr(run));
	sink_.write("\"");
}

template <typename Real>
void JsonWriter::real_of(Real value) {
	if (!std::isfinite(value)) {
		null();
		return;
	}
	std::array<char, 32> digits{};
	const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
	bare({digits.data(), end});
}

} // namespace deluge::serialization::schema
