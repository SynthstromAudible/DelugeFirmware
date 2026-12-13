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

#include <algorithm>
#include <optional>
#include <utility>

namespace deluge::project {

using serialization::Value;
using serialization::schema::Extras;

namespace {

/// The row listing @p key for @p home, kept as itself (not a ValueOf), or nullptr.
const MainKey* kept_row(MainKeyHome home, std::string_view key) {
	const auto* row = std::ranges::find_if(
	    kMainKeys, [&](const MainKey& r) { return r.home == home && r.key == key && r.form != MainKeyForm::ValueOf; });
	return row != kMainKeys.end() ? row : nullptr;
}

/// The kept entry at @p key, or nullptr.
const Value* kept_at(const Extras& kept, std::string_view key) {
	const auto entries = kept.entries();
	const auto held = std::ranges::find(entries, key, &Extras::Entry::first);
	return held != entries.end() ? &held->second : nullptr;
}

/// Whether @p piece, a map, holds @p key.
bool holds(const Value& piece, std::string_view key) {
	return piece.isMap() && piece.find(key) != nullptr;
}

/// The kept ValueOf at @p key: main's text and the fallback it was read as, or nothing.
std::optional<std::pair<std::string_view, std::string_view>> kept_value(const Extras& kept, std::string_view key) {
	const Value* held = kept_at(kept, key);
	if (held == nullptr || !held->isMap()) {
		return std::nullopt;
	}
	const Value* main = held->find("main");
	const Value* as = held->find("as");
	if (main == nullptr || as == nullptr || !main->isScalar() || !as->isScalar()) {
		return std::nullopt;
	}
	return std::pair<std::string_view, std::string_view>{main->str(), as->str()};
}

} // namespace

void keep_main_keys(const Value& element, MainKeyHome home, Extras& into) {
	if (!element.isMap()) {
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
		(value.isScalar() ? attributes : body).set(key, value);
	}
}

void keep_main_keys_at(const Value& element, MainKeyHome home, std::string_view at, Extras& into) {
	Extras own;
	keep_main_keys(element, home, own);
	if (own.empty()) {
		return;
	}
	auto map = Value::makeMap();
	for (const auto& [key, value] : own.entries()) {
		map.set(key, value);
	}
	into.keep(std::string{at}, std::move(map));
}

void write_main_keys_at(const Extras& kept, MainKeyHome home, std::string_view at, Value& attributes, Value& body) {
	const Value* held = kept_at(kept, at);
	if (held == nullptr || !held->isMap()) {
		return;
	}
	Extras own;
	for (const auto& [key, value] : held->entries()) {
		own.keep(key, value);
	}
	write_main_keys(own, home, attributes, body);
}

void keep_main_value(std::string_view key, const Value& element, std::string_view fallback_text, Extras& into) {
	const Value* held = element.isMap() ? element.find(key) : nullptr;
	if (held == nullptr || !held->isScalar() || held->str() == fallback_text) {
		return;
	}
	auto map = Value::makeMap();
	map.set("main", *held);
	map.set("as", Value::makeScalar(std::string{fallback_text}));
	into.keep(std::string{key}, std::move(map));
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

} // namespace deluge::project
