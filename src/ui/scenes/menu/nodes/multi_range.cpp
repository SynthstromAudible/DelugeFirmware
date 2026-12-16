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

/// @file
/// @brief `MultiRangeItem`'s members and the picker's chain hook. See `nodes/multi_range.h`.

#include "ui/scenes/menu/nodes/multi_range.h"
#include "gui/l10n/strings.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/source_constants.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "music/western/note_names.h"
#include "music/western/spelling.h"
#include "project/song.h"

#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/profile.h"

#include "base/notify/notice_queue.h"
#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/glyphs.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"

#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/widgets/oled/value_steps.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::menu::nodes {

namespace {

using deluge::l10n::String;

void append(char* out, size_t& len, size_t cap, std::string_view s) {
	for (const char c : s) {
		if (len + 1 < cap) {
			out[len++] = c;
		}
	}
}

/// @brief Whether a note's name takes a sharp rather than a flat: as the song's key is spelled (main #5345), read where
///        the name is drawn so a key change shows at once. Sharps where the context holds no song.
bool sharps_preferred(const MenuContext& ctx) {
	return ctx.model == nullptr
	       || deluge::music::western::spelling_of(ctx.model->scale.key) == deluge::music::western::Spelling::Sharps;
}

/// @brief A note's name with its octave, as `noteCodeToString(noteCode, buffer, nullptr, true)` spells it
///        (`origin/main:src/deluge/util/functions.cpp`), appended into a caller-owned buffer.
///
/// @p sharps is the song key's spelling (`sharps_preferred`), not menu state.
void append_note_name(char* out, size_t& len, size_t cap, int32_t note_code, bool sharps) {
	const deluge::music::western::NoteName name = deluge::music::western::note_name(note_code, sharps);
	append(out, len, cap, std::string_view{&name.letter, 1});
	if (name.accidental != deluge::music::western::Accidental::None) {
		const char sign =
		    name.accidental == deluge::music::western::Accidental::Sharp ? '#' : deluge::ui::gfx::oled::kFlatGlyph;
		append(out, len, cap, std::string_view{&sign, 1});
	}
	// The octave as `intToString(octave, buffer, 1)` writes it: at least one digit, '-' first when negative.
	std::array<char, 12> octave{};
	append(out, len, cap, deluge::ui::widgets::oled::detail::int_to_string(name.octave, 1, octave));
}

size_t depth_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.depth : 0;
}

} // namespace

std::string_view range_row_label(std::span<const int16_t> tops, bool sharps, int32_t index, char* buf, size_t cap,
                                 deluge::ui::shell::TextScratch& scratch) {
	const auto count = static_cast<int32_t>(tops.size());
	const auto top = [&](int32_t i) -> int32_t {
		return i >= 0 && i < count ? tops[static_cast<size_t>(i)] : deluge::instruments::classic::kOpenTopNote;
	};
	size_t len = 0;
	if (index == 0) { // the first range's lower end
		append(buf, len, cap, deluge_profile().text_or_digits(sid(String::STRING_FOR_BOTTOM), scratch));
	}
	else { // the previous range's top, plus one
		append_note_name(buf, len, cap, top(index - 1) + 1, sharps);
	}
	// Pad the lower end out to column 7, so the two halves line up down the list.
	// Reproduced rather than replaced by a single separator, because it is what makes this function
	// byte-for-byte comparable against `MultiRange::getText` in `tables_1_spec`.
	while (len < 7 && len + 1 < cap) {
		buf[len++] = ' ';
	}
	append(buf, len, cap, "- ");
	if (index == count - 1) { // the last range's upper end
		append(buf, len, cap, "top");
	}
	else { // any other range's upper end
		append_note_name(buf, len, cap, top(index), sharps);
	}
	return {buf, len};
}

std::string_view range_row_label(const MenuContext& ctx, int32_t index, char* buf, size_t cap,
                                 deluge::ui::shell::TextScratch& scratch) {
	const std::vector<int16_t> tops = shown_top_notes(ctx, MenuState{});
	return range_row_label(tops, sharps_preferred(ctx), index, buf, cap, scratch);
}

std::vector<int16_t> shown_top_notes(const MenuContext& ctx, const MenuState& state) {
	std::vector<synth::SourceRange> ranges = ranges_of(ctx);
	if (const std::optional<PendingRangeEdit>& edit = state.walk.pending_range_edit; edit && !edit->insert) {
		step_range_edge(ranges, edit->index, edit->edge, edit->turn);
	}
	std::vector<int16_t> tops;
	tops.reserve(ranges.size() + 1);
	for (const synth::SourceRange& range : ranges) {
		tops.push_back(range.top_note);
	}
	if (const std::optional<PendingRangeEdit>& edit = state.walk.pending_range_edit; edit && edit->insert) {
		// `insert_range`'s result, ahead of it: the new range at its index, and the range below given its new top.
		const auto at = static_cast<size_t>(std::clamp<int32_t>(edit->index, 0, static_cast<int32_t>(tops.size())));
		tops.insert(tops.begin() + static_cast<std::ptrdiff_t>(at), edit->top_note);
		if (edit->previous_top && at >= 1) {
			tops[at - 1] = *edit->previous_top;
		}
	}
	return tops;
}

namespace {

size_t transpose_range_suffix(const MenuContext& ctx, int32_t source, std::span<char> out) {
	// `sample::Transpose::getNotificationValue` (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`): only for
	// the chosen range of a sample source with several.
	const int32_t count = range_count(ctx);
	const int32_t index = ctx.range_index;
	if (ctx.source_index != source || index < 0 || count <= 1 || index >= count) {
		return 0;
	}
	const instruments::classic::SoundState* sound =
	    ctx.ports.sound != nullptr && ctx.addresses.slot ? ctx.ports.sound->sound_state(*ctx.addresses.slot) : nullptr;
	if (sound == nullptr
	    || instruments::classic::source_type(*sound, static_cast<instruments::classic::SourceId>(source))
	           != instruments::classic::OscType::Sample) {
		return 0;
	}
	char* buf = out.data();
	const size_t cap = out.size() + 1;
	size_t len = 0;
	deluge::ui::shell::TextScratch scratch;
	append(buf, len, cap, " (");
	if (index == 0) {
		append(buf, len, cap, deluge_profile().text_or_digits(sid(String::STRING_FOR_BOTTOM), scratch));
	}
	else {
		append_note_name(buf, len, cap, range_top_note(ctx, index - 1) + 1, sharps_preferred(ctx));
	}
	append(buf, len, cap, "-");
	if (index == count - 1) {
		append(buf, len, cap, "top");
	}
	else {
		append_note_name(buf, len, cap, range_top_note(ctx, index), sharps_preferred(ctx));
	}
	append(buf, len, cap, ")");
	return len;
}

} // namespace

size_t transpose0_range_suffix(const MenuContext& ctx, std::span<char> out) {
	return transpose_range_suffix(ctx, 0, out);
}

size_t transpose1_range_suffix(const MenuContext& ctx, std::span<char> out) {
	return transpose_range_suffix(ctx, 1, out);
}

void MultiRangeItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	// `MultiRange::beginSession` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`), on the source's remembered
	// range (`SourceResources::defaultRangeI`, which every played note moves too).
	const int32_t count = range_count(ctx);
	int32_t cursor = 0;
	if (ctx.addresses.slot) {
		const auto source = static_cast<uint8_t>(ctx.source_index);
		std::optional<int32_t> remembered;
		if (ctx.range_index >= 0) { // a range is already selected, so it is the default
			remembered = ctx.range_index;
			if (ctx.ports.sound_writes != nullptr) {
				ctx.ports.sound_writes->set_default_range(*ctx.addresses.slot, source,
				                                          static_cast<uint16_t>(ctx.range_index));
			}
		}
		else if (ctx.ports.sound != nullptr) {
			if (const std::optional<uint16_t> held = ctx.ports.sound->default_range(*ctx.addresses.slot, source)) {
				remembered = *held;
			}
		}
		const bool valid = remembered && *remembered >= 0 && *remembered < count;
		cursor = valid ? *remembered : count >> 1;
		if (!valid && count > 0 && ctx.ports.sound_writes != nullptr) { // an invalid default is worked out afresh
			ctx.ports.sound_writes->set_default_range(*ctx.addresses.slot, source, static_cast<uint16_t>(cursor));
		}
	}

	state.list[depth_of(state)] = deluge::ui::widgets::core::ListState{};
	state.list[depth_of(state)].cursor = static_cast<int16_t>(cursor);
	// The window opens with the range on its last row; it keeps its own scroll from then on.
	state.list[depth_of(state)].keep_scroll = true;
	state.list[depth_of(state)].scroll = -1;
	state.edit_edge = deluge::ui::widgets::oled::RangeEdge::Off; // as `Range::beginSession` does
	                                                             // (`origin/main:src/deluge/gui/menu_item/range.cpp`)
	state.scroll[depth_of(state)] = deluge::ui::widgets::core::ScrollText{};

	// `MultiRange::beginSession` calls `soundEditor.setCurrentMultiRange(this->getValue())`. A `CustomItem` gets a
	// `const MenuContext&`, so the choice is recorded and `MenuScene::after_render` applies it
	// through `menu::select_range` (see `MenuWalkState::range_choice`).
	//
	// `MultiRange::beginSession`'s `getOrCreateFirstRange()` is *not* repeated here: `MenuScene::enter_child` already
	// runs it for every range-dependent descent, which is where legacy runs it too
	// (`SoundEditor::checkPermissionToBeginSessionForRangeSpecificParam`
	// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), ahead of every arm).
	state.walk.range_choice = static_cast<int16_t>(cursor);
}

deluge::ui::views::oled::MenuList MultiRangeItem::present(const MenuContext& ctx, const MenuState& state,
                                                          RangeRows& rows, int16_t panel_width) const {
	// `drawPixelsForOled` builds `kOLEDMenuNumOptionsVisible` labels around its own `currentScroll` and calls
	// `drawItemsForOled`. This builds every row and lets `ui::widgets::oled::list` pick the slice;
	// `ListState::keep_scroll` gives the widget legacy's window, which keeps its scroll rather than re-centring on the
	// cursor.
	const std::vector<int16_t> shown = shown_top_notes(ctx, state);
	const size_t count = std::min(shown.size(), kMaxRangeRows);
	const bool sharps = sharps_preferred(ctx);
	for (size_t i = 0; i < count; i++) {
		rows.rows[i] = {};
		rows.rows[i].label =
		    range_row_label(shown, sharps, static_cast<int32_t>(i), rows.labels[i], kRangeRowChars, rows.digits[i]);
		rows.rows[i].selectable = true;
	}
	// As `MultiRange::drawPixelsForOled` does: while an edge is edited the edited half of the range's row is inverted
	// -- the left end's six characters from x = kTextSpacingX, or the right end from x = 10 * kTextSpacingX to the
	// edge.
	const int32_t cursor = state.list[depth_of(state)].cursor;
	const deluge::ui::widgets::oled::RangeEdge edge = state.edit_edge;
	if (edge != deluge::ui::widgets::oled::RangeEdge::Off && cursor >= 0 && static_cast<size_t>(cursor) < count) {
		deluge::ui::widgets::oled::ListRow& span = rows.rows[static_cast<size_t>(cursor)];
		if (edge == deluge::ui::widgets::oled::RangeEdge::Left) {
			span.invert_from = ui::gfx::oled::kTextSpacingX;
			span.invert_to = ui::gfx::oled::kTextSpacingX * 7;
		}
		else {
			span.invert_from = ui::gfx::oled::kTextSpacingX * 10;
			span.invert_to = panel_width;
		}
	}
	return {.title = node_title(state, rows.title),
	        .rows = std::span<const deluge::ui::widgets::oled::ListRow>{rows.rows, count}};
}

deluge::ui::widgets::core::Response MultiRangeItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                         const MenuContext& ctx, MenuState& state) const {
	deluge::ui::widgets::core::ListState& list_state = state.list[depth_of(state)];
	const int32_t index = list_state.cursor;
	// `SoundEditor::buttonAction`'s BACK arm asks a range item to cancel its edge first (`Range::cancelEditingIfItsOn`,
	// `origin/main:src/deluge/gui/menu_item/range.cpp`), and goes up only when there was none.
	// At the root the menu leaves BACK to its own handling (closing the editor) unless an item claims it, so the press
	// is read here as well as from the menu's own read below the root. A BACK the host's UI mode refuses is not read.
	if (state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off && state.tick.back_acts
	    && (state.tick.back_claimed || f.back_pressed())) {
		state.edit_edge = deluge::ui::widgets::oled::RangeEdge::Off;
		state.tick.back_claimed = false;
	}
	// `Range::horizontalEncoderAction` (`origin/main:src/deluge/gui/menu_item/range.cpp`): every turn is the item's,
	// and with Shift it does nothing.
	if (const int8_t h = f.horizontal(); h != 0 && !f.shift()) {
		state.edit_edge = next_range_edge(ctx, index, state.edit_edge, h);
	}
	// The turn, applied before the page is presented. A render may not write the sound (`menu_scene.h`), so an edge
	// step or an insert is staged (`pending_range_edit`) and `commit_pending` writes it after the render; the page
	// reads the ranges with it applied (`shown_top_notes`), so this frame shows it already.
	list_state.freeze_cursor = false;
	const bool can_write = ctx.ports.sound_writes != nullptr && ctx.addresses.slot.has_value();
	if (const int32_t t = f.turn(); t != 0) {
		if (ctx.ports.ui != nullptr && ctx.ports.ui->popup_showing()) {
			// `selectEncoderAction` does nothing at all while a popup is up
			// (`origin/main:src/deluge/gui/menu_item/multi_range.cpp` `MultiRange::selectEncoderAction`).
			list_state.freeze_cursor = true;
		}
		else if (state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off) {
			// The edge arm of `MultiRange::selectEncoderAction`: one note per turn, issued as one ranges write.
			if (index >= 0 && index < range_count(ctx) && can_write) {
				state.walk.pending_range_edit =
				    PendingRangeEdit{.index = static_cast<int16_t>(index), .edge = state.edit_edge, .turn = t};
			}
			f.gate().request_repaint();
		}
		else if (f.shift()) {
			// The Shift arm of `MultiRange::selectEncoderAction`: a range inserted beside the current one, which the
			// cursor moves to.
			list_state.freeze_cursor = true;
			const std::vector<synth::SourceRange> ranges = ranges_of(ctx);
			if (const std::optional<RangeInsert> plan = plan_range_insert(ranges, index, t); !plan) {
				deluge::base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_RANGE_CONTAINS_ONE_NOTE));
			}
			else if (can_write) {
				state.walk.pending_range_edit = PendingRangeEdit{.index = static_cast<int16_t>(plan->at),
				                                                 .insert = true,
				                                                 .top_note = plan->top_note,
				                                                 .previous_top = plan->previous_top,
				                                                 .cursor_before = list_state.cursor,
				                                                 .scroll_before = list_state.scroll};
				list_state.cursor = static_cast<int16_t>(plan->at);
				if (!plan->previous_top) {
					list_state.scroll++; // inserted before, the window moves with the old range
				}
			}
			f.gate().request_repaint();
		}
	}

	// While an edge is edited no row is selected.
	list_state.hide_cursor = state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off;
	RangeRows rows;
	const deluge::ui::views::oled::MenuList page = present(ctx, state, rows, static_cast<int16_t>(f.bounds().w));
	state.tick.render_resp =
	    deluge::ui::views::oled::menu_list(f, page, state.list[depth_of(state)], state.scroll[depth_of(state)]);

	// `selectEncoderAction`'s "normal thing of just flicking through existing ranges" arm: the
	// cursor IS the selection, and `setCurrentMultiRange` follows it. Republished
	// every frame rather than only on a move, for the same reason `SourceSelectionItem` does.
	const auto count = static_cast<int32_t>(page.rows.size());
	const int32_t cursor = state.list[depth_of(state)].cursor;
	if (count > 0 && cursor >= 0 && cursor < count) {
		state.walk.range_choice = static_cast<int16_t>(cursor);
		// A flick is remembered (staged for `commit_pending`, as the sound's own runtime state). A voice that starts
		// without a pad or key (MIDI) moves the memory through `SourceResources::getRange` and not the cursor; a pad
		// or key goes through `range_note_press`.
		if (state.tick.render_resp.changed && can_write) {
			state.walk.pending_default_range = static_cast<int16_t>(cursor);
		}
	}
	if (count == 0 && f.select_pressed()) {
		state.tick.render_resp.entered = true; // nothing to pick: the press ascends
	}
	return state.tick.render_resp;
}

bool MultiRangeItem::commit_pending(const MenuContext& ctx, MenuState& state) const {
	const std::optional<PendingRangeEdit> edit = std::exchange(state.walk.pending_range_edit, std::nullopt);
	const std::optional<int16_t> default_range = std::exchange(state.walk.pending_default_range, std::nullopt);
	if (ctx.ports.sound_writes == nullptr || !ctx.addresses.slot) {
		return false;
	}
	const auto source = static_cast<uint8_t>(ctx.source_index);
	bool wrote = false;
	if (edit && !edit->insert) {
		std::vector<synth::SourceRange> ranges = ranges_of(ctx);
		step_range_edge(ranges, edit->index, edit->edge, edit->turn);
		(void)ctx.ports.sound_writes->write_ranges(*ctx.addresses.slot, source, ranges, {});
		wrote = true;
	}
	else if (edit) {
		if (ctx.ports.sound_writes->insert_range(*ctx.addresses.slot, source, static_cast<uint16_t>(edit->index),
		                                         edit->top_note, edit->previous_top)) {
			deluge::base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_RANGE_INSERTED),
			                                    deluge::base::notify::Notice::Kind::Console);
		}
		else {
			// The frame showed the new range; the next one shows the source as it is, the cursor back where it was.
			deluge::ui::widgets::core::ListState& list_state = state.list[depth_of(state)];
			list_state.cursor = edit->cursor_before;
			list_state.scroll = edit->scroll_before;
			state.walk.range_choice = edit->cursor_before;
		}
		wrote = true;
	}
	if (default_range) {
		ctx.ports.sound_writes->set_default_range(*ctx.addresses.slot, source, static_cast<uint16_t>(*default_range));
		wrote = true;
	}
	return wrote;
}

deluge::ui::widgets::core::InputClaims MultiRangeItem::owned_input(const MenuContext& /*ctx*/,
                                                                   const MenuState& state) const {
	deluge::ui::widgets::core::InputClaims claims = kListInput;
	claims.horizontal = true;
	claims.back = state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off;
	return claims;
}

deluge::ui::shell::Result MultiRangeItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                 const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                 const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {}; // every input the picker owns is read in `render`
}

std::optional<RangeInsert> plan_range_insert(std::span<const synth::SourceRange> ranges, int32_t index,
                                             int32_t offset) {
	const auto count = static_cast<int32_t>(ranges.size());
	if (index < 0 || index >= count) {
		return std::nullopt;
	}
	const auto top_of = [&](int32_t i) { return static_cast<int32_t>(ranges[static_cast<size_t>(i)].top_note); };
	// The lower bound, as `MultiRange::selectEncoderAction`'s Shift arm works it out.
	const int32_t bottom = index == 0 ? std::min<int32_t>(top_of(index) - 1, 0) : top_of(index - 1) + 1;
	// The upper bound.
	const int32_t top = index == count - 1 ? std::max<int32_t>(bottom + 1, 127) : top_of(index);
	if (top == bottom) { // no room for a second range
		return std::nullopt;
	}
	const auto mid = static_cast<int16_t>((top + bottom) >> 1);
	if (offset >= 0) { // inserted after, which takes the old range's top
		return RangeInsert{.at = index + 1, .top_note = static_cast<int16_t>(top), .previous_top = mid};
	}
	return RangeInsert{.at = index, .top_note = mid, .previous_top = std::nullopt}; // before
}

std::optional<RangeDelete> plan_range_delete(std::span<const synth::SourceRange> ranges, int32_t index) {
	const auto count = static_cast<int32_t>(ranges.size());
	if (count <= 1 || index < 0 || index >= count) { // nothing to delete
		return std::nullopt;
	}
	if (index == 0) { // the first range goes: the next one becomes the first
		return RangeDelete{.cursor = 0, .lower_top = std::nullopt};
	}
	const auto lower = static_cast<int32_t>(ranges[static_cast<size_t>(index - 1)].top_note);
	const auto deleted = static_cast<int32_t>(ranges[static_cast<size_t>(index)].top_note);
	// Under a deleted top range the one below becomes the top; else it takes the mean of the two tops.
	const int32_t top = index == count - 1 ? 32767 : (lower + deleted) >> 1;
	return RangeDelete{.cursor = index - 1, .lower_top = static_cast<int16_t>(top)};
}

void range_delete_press(const MenuContext& ctx, MenuState& state) {
	// `MultiRange::deletePress` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
	if (state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off
	    || (ctx.ports.ui != nullptr && ctx.ports.ui->popup_showing())) {
		return;
	}
	deluge::ui::widgets::core::ListState& list = state.list[depth_of(state)];
	const int32_t index = list.cursor;
	const std::optional<RangeDelete> plan = plan_range_delete(ranges_of(ctx), index);
	if (!plan) {
		deluge::base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_LAST_RANGE_CANT_DELETE));
		return;
	}
	if (ctx.ports.sound_writes == nullptr || !ctx.addresses.slot
	    || !ctx.ports.sound_writes->delete_range(*ctx.addresses.slot, static_cast<uint8_t>(ctx.source_index),
	                                             static_cast<uint16_t>(index), plan->lower_top)) {
		return;
	}
	list.cursor = static_cast<int16_t>(plan->cursor);
	state.walk.range_choice = static_cast<int16_t>(plan->cursor);
	deluge::base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_RANGE_DELETED));
}

int32_t range_for_note(std::span<const synth::SourceRange> ranges, int32_t note) {
	const auto count = static_cast<int32_t>(ranges.size());
	for (int32_t i = 0; i < count; i++) {
		if (ranges[static_cast<size_t>(i)].top_note >= note) {
			return i;
		}
	}
	return count > 0 ? count - 1 : 0;
}

bool range_note_press(MenuContext& ctx, MenuState& state, int32_t note) {
	// `MultiRange::noteOnToChangeRange` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
	if (state.edit_edge != deluge::ui::widgets::oled::RangeEdge::Off) {
		return false;
	}
	const std::vector<synth::SourceRange> ranges = ranges_of(ctx);
	if (ranges.size() <= 1) {
		return false;
	}
	const int32_t index = range_for_note(ranges, note);
	deluge::ui::widgets::core::ListState& list = state.list[depth_of(state)];
	if (index != list.cursor) {
		list.cursor = static_cast<int16_t>(index);
		state.walk.range_choice = static_cast<int16_t>(index);
		select_range(ctx, index);
	}
	return true;
}

bool may_edit_range_edge(const MenuContext& ctx, int32_t index, deluge::ui::widgets::oled::RangeEdge edge) {
	// `MultiRange::mayEditRangeEdge` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
	switch (edge) {
	case deluge::ui::widgets::oled::RangeEdge::Left:
		return index != 0;
	case deluge::ui::widgets::oled::RangeEdge::Right:
		return index != range_count(ctx) - 1;
	case deluge::ui::widgets::oled::RangeEdge::Off:
		break;
	}
	return false;
}

deluge::ui::widgets::oled::RangeEdge next_range_edge(const MenuContext& ctx, int32_t index,
                                                     deluge::ui::widgets::oled::RangeEdge current, int32_t offset) {
	using deluge::ui::widgets::oled::RangeEdge;
	// `Range::horizontalEncoderAction`'s two arms, mirrored.
	const RangeEdge towards = offset < 0 ? RangeEdge::Left : RangeEdge::Right;
	const RangeEdge away = offset < 0 ? RangeEdge::Right : RangeEdge::Left;
	if (current == towards) {
		return RangeEdge::Off;
	}
	if (may_edit_range_edge(ctx, index, towards)) {
		return towards;
	}
	return current == away ? RangeEdge::Off : current;
}

void step_range_edge(std::vector<synth::SourceRange>& ranges, int32_t index, deluge::ui::widgets::oled::RangeEdge edge,
                     int32_t offset) {
	using deluge::ui::widgets::oled::RangeEdge;
	const auto count = static_cast<int32_t>(ranges.size());
	if (index < 0 || index >= count) {
		return;
	}
	const auto at = [&](int32_t i) -> synth::SourceRange& { return ranges[static_cast<size_t>(i)]; };
	if (edge == RangeEdge::Left && index >= 1) {
		synth::SourceRange& lower = at(index - 1);
		if (offset >= 0) {
			const int32_t maximum = index < count - 1 ? at(index).top_note - 1 : 127;
			if (lower.top_note < maximum) {
				lower.top_note++;
			}
		}
		else {
			const int32_t minimum = index >= 2 ? at(index - 2).top_note + 1 : 0;
			if (lower.top_note > minimum) {
				lower.top_note--;
			}
		}
	}
	else if (edge == RangeEdge::Right) {
		synth::SourceRange& current = at(index);
		if (offset >= 0) {
			const int32_t maximum = index < count - 2 ? at(index + 1).top_note - 1 : 126;
			if (current.top_note < maximum) {
				current.top_note++;
			}
		}
		else {
			const int32_t minimum = index >= 1 ? at(index - 1).top_note + 1 : 1;
			if (current.top_note > minimum) {
				current.top_note--;
			}
		}
	}
}

const Node* multi_range_chain(const MenuContext& /*ctx*/, const MenuState& state) {
	// `origin/main:src/deluge/gui/menu_item/multi_range.cpp` `MultiRange::selectButtonPress`
	return state.walk.pending_after_range;
}

} // namespace deluge::ui::scenes::menu::nodes
