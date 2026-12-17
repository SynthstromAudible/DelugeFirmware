#include "serialization/write_json.h"
#include "serialization/value.h"

#include <array>
#include <cstdio>
#include <string>
#include <utility>

namespace deluge::serialization {
namespace {

/// @brief A document being written as JSON: one entry per line, tab-indented.
class JsonText {
public:
	/// @brief Write @p text as a quoted JSON string.
	void text(const std::string& text) {
		out_ += '"';
		for (const unsigned char c : text) {
			escape(c);
		}
		out_ += '"';
	}

	/// @brief Write @p value at nesting @p depth.
	void value(const Value& value, int depth) {
		switch (value.type()) {
		case Value::Type::Scalar:
			if (value.is_text()) {
				text(value.str());
			}
			else {
				out_ += value.str();
			}
			return;
		case Value::Type::Map:
			container(value.entries(), '{', '}', depth, [&](const auto& entry) {
				text(entry.first);
				out_ += ": ";
				this->value(entry.second, depth + 1);
			});
			return;
		case Value::Type::Array:
			container(value.items(), '[', ']', depth, [&](const Value& item) { this->value(item, depth + 1); });
			return;
		}
	}

	/// @brief The text written, ended by a newline.
	[[nodiscard]] std::string take() && {
		out_ += '\n';
		return std::move(out_);
	}

private:
	void escape(unsigned char c) {
		switch (c) {
		case '"':
			out_ += "\\\"";
			return;
		case '\\':
			out_ += "\\\\";
			return;
		case '\n':
			out_ += "\\n";
			return;
		case '\t':
			out_ += "\\t";
			return;
		case '\r':
			out_ += "\\r";
			return;
		default:
			if (c < 0x20) {
				static constexpr std::array<char, 16> kHex{'0', '1', '2', '3', '4', '5', '6', '7',
				                                           '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
				out_ += "\\u00";
				out_ += kHex[c >> 4];
				out_ += kHex[c & 0xF];
			}
			else {
				out_ += static_cast<char>(c);
			}
		}
	}

	/// @brief Write @p items between @p open and @p close, one per line at @p depth + 1, each by @p write_item.
	template <typename Items, typename WriteItem>
	void container(const Items& items, char open, char close, int depth, WriteItem write_item) {
		if (items.empty()) {
			out_ += open;
			out_ += close;
			return;
		}
		out_ += open;
		out_ += '\n';
		bool first = true;
		for (const auto& item : items) {
			out_ += first ? "" : ",\n";
			first = false;
			indent(depth + 1);
			write_item(item);
		}
		out_ += '\n';
		indent(depth);
		out_ += close;
	}

	void indent(int depth) { out_.append(static_cast<size_t>(depth), '\t'); }

	std::string out_;
};

} // namespace

std::string write_json(const Value& document) {
	JsonText out;
	out.value(document, 0);
	return std::move(out).take();
}

} // namespace deluge::serialization
