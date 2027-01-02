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

module;

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/recorder.h"
#include "project/shared.h"

module deluge.project.transaction;

import std.compat;

namespace deluge::project {

Transaction::Transaction(Song& model) : model_{model}, sinks_{make_sinks()} {
}

Sinks Transaction::make_sinks() noexcept {
	Sinks sinks;
	for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
		typename S::Noted& sink = std::get<capture_detail::IndexOf<S, CapturedStores>::value>(sinks);
		sink.note = &note<S>;
		sink.context = this;
		if constexpr (requires { sink.wants; }) {
			sink.wants = &wants<S>;
		}
	});
	return sinks;
}

namespace {

/// @return Whether a record noted at @p before and holding @p after now changed: not the same version, nor a copy of
///         it (same_record()).
template <class S>
bool changed(const Shared<typename S::Record>& before, const Shared<typename S::Record>& after) {
	return before != after && !(before && after && same_record<S>(*before, *after));
}

} // namespace

bool Transaction::empty() const {
	bool none = true;
	for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
		none = none && std::ranges::none_of(noted_.template of<S>(), [&](const auto& pair) {
			       return changed<S>(pair.before, S::live(model_, pair.key));
		       });
	});
	return none;
}

CapturedVersions Transaction::pairs() const {
	CapturedVersions pairs;
	for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
		for (const auto& noted : noted_.template of<S>()) {
			Shared<typename S::Record> after = S::live(model_, noted.key);
			if (changed<S>(noted.before, after)) {
				pairs.template of<S>().push_back({.key = noted.key, .before = noted.before, .after = std::move(after)});
			}
		}
	});
	return pairs;
}

CapturedVersions Transaction::take() {
	// pairs(), settled in place: what was noted moves out, so no pair is copied. A moved-from vector is empty, so the
	// transaction notes afresh after; a store with nothing noted costs one test (an edit writes one or two stores)
	CapturedVersions taken = std::move(noted_);
	for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
		PairsOf<S>& of = taken.template of<S>();
		if (of.empty()) {
			return;
		}
		for (auto& pair : of) {
			pair.after = S::live(model_, pair.key);
		}
		std::erase_if(of, [](const auto& pair) { return !changed<S>(pair.before, pair.after); });
	});
	return taken;
}

} // namespace deluge::project
