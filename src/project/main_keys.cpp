/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "project/main_keys.h"

#include "serialization/schema/extras.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <utility>

namespace deluge::project {

using serialization::Value;
using serialization::schema::Extras;

namespace {

/// The row listing @p key for @p home, kept as itself (not a ValueOf), or nullptr.
const MainKey* kept_row(MainKeyHome home, std::string_view key) {
	const auto row = std::ranges::find_if(
	    kMainKeys, [&](const MainKey& r) { return r.home == home && r.key == key && r.form != MainKeyForm::ValueOf; });
	return row != kMainKeys.end() ? &*row : nullptr;
}

/// The kept entry at @p key, or nullptr.
const Value* kept_at(const Extras& kept, std::string_view key) {
	const auto entries = kept.entries();
	const auto held = std::ranges::find(entries, key, &Extras::Entry::first);
	return held != entries.end() ? &held->second : nullptr;
}

/// Whether @p piece, a map, holds @p key.
bool holds(const Value& piece, std::string_view key) {
	return piece.is_map() && piece.find(key) != nullptr;
}

/// The kept ValueOf at @p key: main's text and the fallback it was read as, or nothing.
std::optional<std::pair<std::string_view, std::string_view>> kept_value(const Extras& kept, std::string_view key) {
	const Value* held = kept_at(kept, key);
	if (held == nullptr || !held->is_map()) {
		return std::nullopt;
	}
	const Value* main = held->find("main");
	const Value* as = held->find("as");
	if (main == nullptr || as == nullptr || !main->is_scalar() || !as->is_scalar()) {
		return std::nullopt;
	}
	return std::pair<std::string_view, std::string_view>{main->str(), as->str()};
}

/// Set @p key to @p value in @p map before its first child element: an XML writer emits a map's scalars as attributes,
/// which must come before its children.
void set_before_children(Value& map, std::string_view key, const Value& value) {
	const auto& entries = map.entries();
	const auto first_child = std::ranges::find_if(entries, [](const auto& entry) { return !entry.second.is_scalar(); });
	if (first_child == entries.end()) {
		map.set(std::string{key}, value);
		return;
	}
	auto rebuilt = Value::make_map();
	for (auto it = entries.begin(); it != entries.end(); ++it) {
		if (it == first_child) {
			rebuilt.set(std::string{key}, value);
		}
		rebuilt.set(it->first, it->second);
	}
	map = std::move(rebuilt);
}

constexpr std::array<std::string_view, 2> kOscillators{"osc1", "osc2"};
constexpr std::array<std::string_view, 2> kModulators{"modulator1", "modulator2"};
constexpr std::string_view kRangesSuffix = ".sampleRanges";
constexpr std::string_view kOpenRange = "open";
constexpr std::string_view kLowestRange = "low";
/// The span of a sample oscillator's one range, written on the oscillator itself
constexpr std::string_view kWholeRange = "low-open";

/// A range's top note as written, or kOpenRange for the last range.
std::string top_of(const Value& range) {
	const Value* top = range.is_map() ? range.find("rangeTopNote") : nullptr;
	return top != nullptr && top->is_scalar() ? top->str() : std::string{kOpenRange};
}

/// Names each range of a list by its span as written, from the range below's top note (kLowestRange for the first) to
/// its own (kOpenRange for the last): a range whose span changes, by its own top note or by a range inserted or deleted
/// beside it, no longer matches the name its keys were kept under.
class RangeSpans {
public:
	/// @return The next range's name.
	std::string next(const Value& range) {
		std::string top = top_of(range);
		std::string name = below_ + "-" + top;
		below_ = std::move(top);
		return name;
	}

private:
	std::string below_{kLowestRange};
};

/// A copy of the inner element of a list item boxed as {name: element}, or of the item itself.
Value unboxed(const Value& item, std::string_view name) {
	const Value* inner = item.is_map() ? item.find(name) : nullptr;
	return inner != nullptr ? *inner : item;
}

} // namespace

void keep_main_keys(const Value& element, MainKeyHome home, Extras& into) {
	if (!element.is_map()) {
		return;
	}
	for (const auto& [key, value] : element.entries()) {
		if (kept_row(home, key) != nullptr) {
			into.keep(key, value);
		}
	}
}

void write_main_keys(const Extras& kept, MainKeyHome home, Value& attributes, Value& body) {
	for (const auto& [key, value] : kept.entries()) {
		if (kept_row(home, key) == nullptr || holds(attributes, key) || holds(body, key)) {
			continue;
		}
		if (value.is_scalar()) {
			set_before_children(attributes, key, value);
		}
		else {
			body.set(key, value);
		}
	}
}

void keep_main_keys_at(const Value& element, MainKeyHome home, std::string_view at, Extras& into) {
	Extras own;
	keep_main_keys(element, home, own);
	if (own.empty()) {
		return;
	}
	auto map = Value::make_map();
	for (const auto& [key, value] : own.entries()) {
		map.set(key, value);
	}
	into.keep(std::string{at}, std::move(map));
}

void write_main_keys_at(const Extras& kept, MainKeyHome home, std::string_view at, Value& attributes, Value& body) {
	const Value* held = kept_at(kept, at);
	if (held == nullptr || !held->is_map()) {
		return;
	}
	Extras own;
	for (const auto& [key, value] : held->entries()) {
		own.keep(key, value);
	}
	write_main_keys(own, home, attributes, body);
}

void keep_main_value(std::string_view key, const Value& element, std::string_view fallback_text, Extras& into) {
	const Value* held = element.is_map() ? element.find(key) : nullptr;
	if (held == nullptr || !held->is_scalar() || held->str() == fallback_text) {
		return;
	}
	auto map = Value::make_map();
	map.set("main", *held);
	map.set("as", Value::make_text(std::string{fallback_text}));
	into.keep(std::string{key}, std::move(map));
}

bool is_main_value(MainKeyHome home, std::string_view key, std::string_view text) {
	return std::ranges::any_of(kMainKeys, [&](const MainKey& row) {
		return row.home == home && row.key == key && row.form == MainKeyForm::ValueOf && row.main_value == text;
	});
}

std::string_view main_value_or(const Extras& kept, std::string_view key, std::string_view written_text) {
	const auto value = kept_value(kept, key);
	return value && value->second == written_text ? value->first : written_text;
}

std::string write_main_value(Extras& kept, std::string_view key, std::string_view written_text) {
	const auto value = kept_value(kept, key);
	if (!value) {
		return std::string{written_text};
	}
	if (value->second == written_text) {
		return std::string{value->first};
	}
	kept.erase(key);
	return std::string{written_text};
}

void drop_positional(Extras& kept, MainKeyHome home) {
	for (const MainKey& row : kMainKeys) {
		if (row.home == home && row.positional) {
			kept.erase(row.key);
		}
	}
}

void drop_positional_at(Extras& kept, MainKeyHome home, std::string_view at) {
	const Value* held = kept_at(kept, at);
	if (held == nullptr || !held->is_map()) {
		return;
	}
	auto left = Value::make_map();
	for (const auto& [key, value] : held->entries()) {
		const MainKey* row = kept_row(home, key);
		if (row == nullptr || !row->positional) {
			left.set(key, value);
		}
	}
	if (left.entries().empty()) {
		kept.erase(at);
	}
	else {
		kept.keep(std::string{at}, std::move(left));
	}
}

void keep_sound_keys(const Value& sound, Extras& into) {
	if (!sound.is_map()) {
		return;
	}
	keep_main_keys(sound, MainKeyHome::Effects, into);
	if (const Value* params = sound.find("defaultParams")) {
		keep_main_keys_at(*params, MainKeyHome::Params, "defaultParams", into);
	}
	for (std::string_view name : kOscillators) {
		const Value* osc = sound.find(name);
		if (osc == nullptr) {
			continue;
		}
		keep_main_keys_at(*osc, MainKeyHome::Oscillator, name, into);
		Extras by_range;
		if (const Value* ranges = osc->is_map() ? osc->find("sampleRanges") : nullptr) {
			RangeSpans spans;
			for (const serialization::NamedChild& child : serialization::children(*ranges)) {
				if (child.name == "sampleRange") {
					keep_main_keys_at(*child.node, MainKeyHome::SampleRange, spans.next(*child.node), by_range);
				}
			}
		}
		else { // its one range, written on the oscillator
			keep_main_keys_at(*osc, MainKeyHome::SampleRange, kWholeRange, by_range);
		}
		if (!by_range.empty()) {
			auto map = Value::make_map();
			for (const auto& [range, keys] : by_range.entries()) {
				map.set(range, keys);
			}
			into.keep(std::string{name} + std::string{kRangesSuffix}, std::move(map));
		}
	}
	for (std::string_view name : kModulators) {
		if (const Value* modulator = sound.find(name)) {
			keep_main_keys_at(*modulator, MainKeyHome::Modulator, name, into);
		}
	}
}

void write_sound_keys(const Extras& kept, Value& body) {
	if (kept.empty() || !body.is_map()) {
		return;
	}
	for (std::string_view name : kOscillators) {
		Value* osc = body.find_mut(name);
		if (osc == nullptr || !osc->is_map()) {
			continue;
		}
		write_main_keys_at(kept, MainKeyHome::Oscillator, name, *osc, *osc);
		const Value* by_range = kept_at(kept, std::string{name} + std::string{kRangesSuffix});
		if (by_range == nullptr || !by_range->is_map()) {
			continue;
		}
		Extras range_keys;
		for (const auto& [range, keys] : by_range->entries()) {
			range_keys.keep(range, keys);
		}
		const Value* ranges = osc->find("sampleRanges");
		if (ranges == nullptr) {
			if (osc->find("fileName") != nullptr) { // one range, written on the oscillator
				write_main_keys_at(range_keys, MainKeyHome::SampleRange, kWholeRange, *osc, *osc);
			}
			continue;
		}
		if (!ranges->is_array()) {
			continue;
		}
		auto rebuilt = Value::make_array();
		RangeSpans spans;
		for (const Value& item : ranges->items()) {
			Value range = unboxed(item, "sampleRange");
			write_main_keys_at(range_keys, MainKeyHome::SampleRange, spans.next(range), range, range);
			auto box = Value::make_map();
			box.set("sampleRange", std::move(range));
			rebuilt.append(std::move(box));
		}
		osc->replace_or_append("sampleRanges", std::move(rebuilt));
	}
	for (std::string_view name : kModulators) {
		if (Value* modulator = body.find_mut(name); modulator != nullptr && modulator->is_map()) {
			write_main_keys_at(kept, MainKeyHome::Modulator, name, *modulator, *modulator);
		}
	}
}

} // namespace deluge::project
