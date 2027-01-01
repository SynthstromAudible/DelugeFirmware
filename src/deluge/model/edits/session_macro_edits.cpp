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

#include "model/edits/session_macro_edits.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/song/song.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::edits {
namespace {

using project::SessionMacroKind;
using project::SessionMacros;

/// Rewrites each slot @p change picks, noted into the step open; nothing is written when it picks none.
template <class Pick, class Change>
void rewrite(::Song& song, Pick pick, Change change) {
	const SessionMacros& now = *song.project.session_macros.get();
	if (std::ranges::none_of(now.slots, pick)) {
		return;
	}
	auto written = song.project.session_macros.write(sink<project::SessionMacrosRecord>(song.project));
	for (project::SessionMacro& slot : written->slots) {
		if (pick(slot)) {
			change(slot);
		}
	}
}

} // namespace

std::expected<Inverse, Error> SetSessionMacro::apply(Context& ctx) {
	if (slot_ >= project::kSessionMacroSlots) {
		return std::unexpected(Error::BUG);
	}
	if (ctx.model.session_macros.get()->slots[slot_] != macro_) {
		ctx.model.session_macros.write(sink<project::SessionMacrosRecord>(ctx.model))->slots[slot_] = macro_;
	}
	return Inverse{};
}

uint8_t launch_macros_of(const ::Song& song, project::ClipId clip) {
	uint8_t slots = 0;
	const auto& table = song.project.session_macros.get()->slots;
	for (std::size_t i = 0; i < table.size(); ++i) {
		if (table[i].kind == SessionMacroKind::CLIP_LAUNCH && table[i].clip_id == std::to_underlying(clip)) {
			slots |= static_cast<uint8_t>(1U << i);
		}
	}
	return slots;
}

void point_launch_macros(::Song& song, project::ClipId clip, uint8_t slots) {
	const auto& table = song.project.session_macros.get()->slots;
	const auto picked = [&](const project::SessionMacro& slot) {
		const auto i = static_cast<std::size_t>(&slot - table.data());
		return (slots & (1U << i)) != 0
		       && (slot.kind != SessionMacroKind::CLIP_LAUNCH || slot.clip_id != std::to_underlying(clip));
	};
	if (std::ranges::none_of(table, picked)) {
		return;
	}
	auto written = song.project.session_macros.write(sink<project::SessionMacrosRecord>(song.project));
	for (std::size_t i = 0; i < written->slots.size(); ++i) {
		if ((slots & (1U << i)) != 0) {
			written->slots[i].kind = SessionMacroKind::CLIP_LAUNCH;
			written->slots[i].clip_id = std::to_underlying(clip);
		}
	}
}

void clear_launch_macros(::Song& song, project::ClipId clip) {
	rewrite(
	    song,
	    [&](const project::SessionMacro& slot) {
		    return slot.kind == SessionMacroKind::CLIP_LAUNCH && slot.clip_id == std::to_underlying(clip);
	    },
	    [](project::SessionMacro& slot) { slot.kind = SessionMacroKind::NO_MACRO; });
}

void clear_output_cycles(::Song& song, uint32_t output) {
	rewrite(
	    song,
	    [&](const project::SessionMacro& slot) {
		    return slot.kind == SessionMacroKind::OUTPUT_CYCLE && slot.output_id == output;
	    },
	    [](project::SessionMacro& slot) { slot.kind = SessionMacroKind::NO_MACRO; });
}

} // namespace deluge::edits
