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

#include "model/edits/change_scale.h"

#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/scale_snapshot.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> ChangeScale::apply(Context& ctx) {
	std::optional<ScaleSnapshot> replaced;
	if (auto* request = std::get_if<ScaleChangeRequest>(&what_)) {
		std::expected<std::optional<ScaleSnapshot>, Error> recorded = ScaleSnapshot::record(ctx, *request);
		if (!recorded) {
			return std::unexpected(recorded.error());
		}
		replaced = std::move(*recorded);
	}
	else {
		replaced = std::move(std::get<ScaleSnapshot>(what_)).restore(ctx);
	}
	// The rows' pitches, and so their colours, follow the scale and its root
	base::notify::raise(base::notify::Dirty::RowColours);
	if (!replaced) {
		// Done, with no undo: the step's pairs alone would put the rows back under the new key
		if (ctx.step != nullptr) {
			actionLogger.note_record_failed();
		}
		return Inverse{};
	}
	return make_inverse<ChangeScale>(std::move(*replaced), joins_run_);
}

bool ChangeScale::absorb(ReversibleEdit& newer) {
	// Only a ChangeScale shares its merge key; there is no RTTI to ask
	auto* later = std::get_if<ScaleSnapshot>(&static_cast<ChangeScale&>(newer).what_);
	auto* mine = std::get_if<ScaleSnapshot>(&what_);
	return later != nullptr && mine != nullptr && mine->absorb(std::move(*later));
}

bool ChangeScale::follows_versions() const noexcept {
	const auto* snapshot = std::get_if<ScaleSnapshot>(&what_);
	return snapshot != nullptr && snapshot->follows_pairs();
}

bool ChangeScale::leads_step() const noexcept {
	const auto* snapshot = std::get_if<ScaleSnapshot>(&what_);
	return snapshot != nullptr && snapshot->leads_pairs();
}

void ChangeScale::revert_early(::Song& song) const {
	if (const auto* snapshot = std::get_if<ScaleSnapshot>(&what_)) {
		snapshot->put_back_mode(song);
	}
}

std::size_t ChangeScale::memory_bytes() const noexcept {
	const auto* snapshot = std::get_if<ScaleSnapshot>(&what_);
	return sizeof(*this) + (snapshot != nullptr ? snapshot->memory_bytes() : 0);
}

Error change_scale(::Song& song, ScaleChangeRequest request) {
	return change_scale(song, std::move(request),
	                    StepOpening{.type = ActionType::SCALE_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
}

Error change_scale(::Song& song, ScaleChangeRequest request, StepOpening opening) {
	opening.break_history_without_step = true;
	Context ctx{song, song.project};
	ChangeScale edit{std::move(request)};
	return apply(ctx, edit, opening);
}

} // namespace deluge::edits
