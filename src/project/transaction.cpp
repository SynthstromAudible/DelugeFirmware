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

bool Transaction::empty() const {
	return pairs().empty();
}

CapturedVersions Transaction::pairs() const {
	CapturedVersions pairs = noted_;
	for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
		PairsOf<S>& of = pairs.template of<S>();
		for (auto& pair : of) {
			pair.after = S::live(model_, pair.key);
		}
		std::erase_if(of, [](const auto& pair) {
			return pair.before == pair.after
			       || (pair.before && pair.after && same_record<S>(*pair.before, *pair.after));
		});
	});
	return pairs;
}

CapturedVersions Transaction::take() {
	CapturedVersions taken = pairs();
	noted_ = CapturedVersions{};
	return taken;
}

} // namespace deluge::project
