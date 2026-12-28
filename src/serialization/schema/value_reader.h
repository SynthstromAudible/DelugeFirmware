#pragma once

/// @file
/// @brief A Reader over a Value tree.

#include "serialization/schema/reader.h"
import deluge.serialization.value;

import std.compat;

// Transitional, removed by C (on the device): the tree backend the firmware's songs load through until C.

namespace deluge::serialization::schema {

/// @brief A Reader over a Value tree, as parse_json() builds one. A number is an integer when its text has no fraction
/// or exponent, else a real; `true`, `false` and `null` are a bool and a null.
class ValueReader final : public Reader {
public:
	/// @brief A reader positioned on @p root, which must outlive it.
	/// @param root The document.
	explicit ValueReader(const Value& root) : current_{&root} {}

	[[nodiscard]] Token peek() const override;
	void enter_record() override;
	[[nodiscard]] std::optional<std::string_view> next_key() override;
	void enter_list() override;
	[[nodiscard]] bool next_item() override;
	[[nodiscard]] std::optional<int64_t> integer() override;
	[[nodiscard]] std::optional<double> real() override;
	[[nodiscard]] std::optional<bool> boolean() override;
	[[nodiscard]] std::optional<std::string> text() override;
	[[nodiscard]] Value value() override;

private:
	/// A record or list entered, and the index of its next value.
	struct Frame {
		const Value* node{nullptr};
		std::size_t next{0};
	};
	/// The value the reader is on, consumed.
	[[nodiscard]] const Value* take();

	/// The depth made room for at once, on entering the first record or list, so that reading allocates nothing more
	/// below it, and a scalar's reader nothing at all.
	static constexpr std::size_t kDepth = 16;

	/// @brief Enter the record or list the reader is on.
	void push_frame();

	std::vector<Frame> frames_;
	const Value* current_;
};

} // namespace deluge::serialization::schema
