#include "ui/widgets/oled/columns.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/gfx/oled/icons.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/meters.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::ui::widgets::oled {

using gfx::oled::Point;
using gfx::oled::Rect;
using gfx::oled::Size;
using gfx::oled::string_width_px;

namespace {

/// The page is four slots wide: the panel divides into four column widths, and a page break
/// happens once the running total of slots would exceed four.
constexpr int32_t kPageSlots = 4;
/// A label row is one line of text tall.
constexpr int32_t kLabelHeight = core::kTextSpacingY;
/// Legacy's label and title buffers were bounded at 64 characters; stack arrays here, because
/// this layer allocates nothing.
constexpr size_t kTextBufferSize = 64;
/// One row of headroom above the value region -- see the note on `columns` in the header.
constexpr int32_t kSlotBleedY = 1;

/// Ports legacy `HorizontalMenu::renderColumnLabel`: draws the label with spaces removed, trimmed
/// until it clears the column edges, centred at the bottom of the box, with side ticks filling
/// the leftover width of a multi-slot column.
void column_label(OledFrame& f, const Column& col, int32_t label_y, int32_t slot_x, int32_t slot_w, bool is_selected) {
	// Strip spaces into the fixed-size buffer, matching legacy's removeSpaces.
	char buf[kTextBufferSize];
	size_t len = 0;
	for (const char c : col.label) {
		if (len == kTextBufferSize) {
			break;
		}
		if (std::isspace(static_cast<unsigned char>(c)) == 0) {
			buf[len++] = c;
		}
	}

	// If it fits, squeeze it in; otherwise chop letters until there is padding between the
	// columns. The `len == 0` guard is this layer's own: legacy's approach would underflow on a
	// slot narrower than the padding.
	int32_t label_width = 0;
	while ((label_width = string_width_px(std::string_view{buf, len}, core::kTextSpacingY)) + 4 >= slot_w) {
		if (len == 0) {
			break;
		}
		len--;
	}

	// NB `(slot_w - label_width) / 2` is not the same rounding as `Align::Centre`'s
	// `w / 2 - (width >> 1)` for an odd width -- hence the arithmetic here rather than a call to
	// `text`.
	const int32_t label_start_x = slot_x + (slot_w - label_width) / 2;
	f.glyphs(std::string_view{buf, len}, label_start_x, label_y, core::kTextSpacingX, core::kTextSpacingY);

	if (col.slots > 1 && !col.is_submenu && !is_selected) {
		// Small rules either side of the label when the slot is wider than it needs. The two
		// bounds checks guard against a reversed span: legacy's line draw returned early when
		// `end_x < start_x`, but `OledFrame::hline` sorts its endpoints instead, so without this
		// check a reversed span would draw a rule legacy never drew.
		const int32_t y = label_y + 4;
		if (slot_x + 4 <= label_start_x - 4) {
			f.hline(y, slot_x + 4, label_start_x - 4);
		}
		if (label_start_x + label_width + 2 <= slot_x + slot_w - 6) {
			f.hline(y, label_start_x + label_width + 2, slot_x + slot_w - 6);
		}
	}
}

/// The digits of `v`, capped at two characters, matching legacy's fixed 2-character buffer: it
/// truncates what does not fit rather than growing.
std::string_view two_digits(char (&buf)[2], int32_t v) {
	char reversed[12];
	int32_t digits = 0;
	uint32_t u = v < 0 ? 0u : static_cast<uint32_t>(v); // a page count is never negative
	do {
		reversed[digits++] = static_cast<char>('0' + (u % 10));
		u /= 10;
	} while (u != 0 && digits < 12);

	size_t len = 0;
	for (int32_t i = digits - 1; i >= 0 && len < 2; i--) {
		buf[len++] = reversed[i];
	}
	return std::string_view{buf, len};
}

/// Ports legacy `HorizontalMenu::renderPageCounters`: draws "n/N" in the top right, right to left
/// as total, separator, current -- the separator is a two-pixel-wide slanted line rather than a
/// glyph.
void page_counters(OledFrame& f, Rect rect, const Paging& paging) {
	if (paging.total_pages <= 1) {
		return;
	}
	const int32_t y = rect.y + core::kTitleY;
	int32_t x = rect.right() - core::kTextSpacingX - 1;
	char buf[2];
	f.glyphs(two_digits(buf, paging.total_pages), x, y, core::kTextSpacingX, core::kTextSpacingY);
	x -= core::kTextSpacingX - 1;
	f.line(x, y + core::kTextSpacingY - 2, x + 2, y + 1);
	x -= 6;
	f.glyphs(two_digits(buf, paging.page + 1), x, y, core::kTextSpacingX, core::kTextSpacingY);
}

/// The dotted frames drawn in the slots no column reached, matching legacy.
void placeholders(OledFrame& f, Rect rect, int32_t current_x, int32_t base_y, int32_t column_width) {
	if (column_width <= 0) {
		return;
	}
	for (int32_t k = (current_x - rect.x) / column_width; k < kPageSlots; k++) {
		const int32_t start_x = rect.x + k * column_width + 7;
		const int32_t end_x = start_x + 17;
		const int32_t start_y = base_y + 1;
		// Legacy's row is canvas-absolute (`OLED_MAIN_HEIGHT_PIXELS - 7`); the frame's height is
		// the canvas height less the bezel, so `rect.bottom() - 7` is that same row for the
		// full-frame rect, and stays on the panel for a geometry with no bezel.
		const int32_t end_y = rect.bottom() - 7;
		constexpr int32_t dot_interval = 5;

		for (int32_t x = start_x + 1; x < end_x; x += dot_interval) {
			f.pixel(x, start_y);
			f.pixel(x, end_y);
		}
		for (int32_t y = start_y + 3; y < end_y; y += dot_interval) {
			f.pixel(start_x - 2, y);
			f.pixel(end_x + 2, y);
		}
	}
}

/// Hand the value region to `Column::render` as a frame of its own.
///
/// This is like `OledFrame::region`, with one difference, built by hand for that difference
/// alone: the clip is one row taller at the top. Two of the ready-made slot renderers draw a
/// 16-row icon one row above the value box (the number knob's centred arc, and the toggle switch
/// icon), and `OledFrame` clips a blit exactly, so a region clipped tight to the value box would
/// shave the top row off. The origin is the value box's own corner either way, so nothing a
/// renderer computes moves.
void render_slot(OledFrame& f, Rect value_rect, const Column& col, bool focused) {
	if (value_rect.w <= 0 || value_rect.h <= 0) {
		return;
	}
	const Point origin{f.origin.x + value_rect.x, f.origin.y + value_rect.y};
	const Rect clip =
	    f.clip.intersect(Rect{origin.x, origin.y - kSlotBleedY, value_rect.w, value_rect.h + kSlotBleedY});
	// Input is narrowed per column *and* per input (ui/widgets/core/frame_context.h rule 3):
	//
	//   - a column that is not the focused one is granted nothing. `Column::render` is a
	//     caller-supplied function pointer and the widgets a scene reaches for there (`list`,
	//     `show_enum`, `toggle`) have no `focused` parameter at all, so the mask is their only
	//     "be inert" switch; without it, an unfocused column's enum would move on the very detent
	//     the scene spent editing the focused one.
	//   - the focused column is granted everything *but the turn*. The select encoder edits the
	//     focused column's value, but that edit happens one level up, in the scene that calls
	//     `columns` (`MenuScene::apply_column_turn`, `HorizontalMenu::selectEncoderAction`'s
	//     port): it reads and claims the turn *before* building the column list, so passing the
	//     same detent on to the column's own render here would make one detent edit the value
	//     twice. The gold knobs, the press and the back button do go through: nothing else here
	//     reads them.
	//
	// `col.render`'s own `focused` argument stays: a renderer still has to know it is the current
	// column in order to *draw* itself that way. The clock and `shift` are never masked, so every
	// column keeps animating either way.
	const core::InputMask granted = focused ? core::InputMask{.turn = false} : core::InputMask::none();
	OledFrame slot{f.child_input(granted), f.canvas, clip, origin, Size{value_rect.w, value_rect.h}, f.style};
	col.render(slot, focused, col.ctx);
}

/// The visible page: which columns it holds, and where the focused one sits in it.
struct PageWindow {
	int32_t first = 0; ///< index of the page's first column
	int32_t last = 0;  ///< one past its last
	Paging paging{};
};

/// @brief Does column @p i open a new page, given @p acquired slots already on the current one?
///
/// A column that does not fit starts a page only when it is relevant -- legacy's guard: an irrelevant column that does
/// not fit is appended to the current page instead. A `page_break` column (a menu group's next member) always does.
bool starts_page(std::span<const Column> cols, int32_t i, int32_t acquired, int32_t slots) {
	if (i > 0 && cols[i].page_break) {
		return true;
	}
	return acquired + slots > kPageSlots && cols[i].relevant;
}

/// Ports legacy `HorizontalMenu::preparePaging` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`). See
/// `paging_of` in the header for the two legacy quirks kept.
PageWindow window_of(std::span<const Column> cols, int32_t focused) {
	PageWindow w;
	const int32_t n = static_cast<int32_t>(cols.size());
	if (n == 0) {
		return w; // total_pages stays 0 for an empty span, matching legacy
	}
	// `paging_of` is public and total: an index outside the span reports the page its nearest
	// column is on, rather than a window spanning every column. `columns` clamps identically
	// before it calls in, so this changes nothing for the widget itself.
	focused = std::clamp<int32_t>(focused, 0, n - 1);

	int32_t page = 0;
	int32_t acquired = 0;
	int32_t total = 1;
	int32_t first = 0;
	int32_t pos = 0;
	int32_t focused_page = 0;
	int32_t focused_pos = 0;
	int32_t focused_first = 0;
	int32_t focused_last = n;
	bool found = false;
	bool closed = false;

	for (int32_t i = 0; i < n; i++) {
		const int32_t slots = std::max<int32_t>(1, cols[i].slots);
		if (starts_page(cols, i, acquired, slots)) {
			if (found && !closed) {
				focused_last = i; // the focused column's page ends here
				closed = true;
			}
			total++;
			page++;
			acquired = 0;
			first = i;
			pos = 0;
		}
		if (i == focused) {
			focused_page = page;
			focused_pos = pos;
			focused_first = first;
			found = true;
		}
		acquired += slots;
		pos++;
	}

	// Unreachable from here -- every column takes at least one slot, and the empty span returned
	// above -- but kept so the rule lives where the rest of the page maths does.
	if (total == 1 && acquired == 0) {
		total = 0;
	}

	w.first = focused_first;
	w.last = focused_last;
	w.paging = Paging{.page = static_cast<uint8_t>(focused_page),
	                  .total_pages = static_cast<uint8_t>(total),
	                  .focused_on_page = static_cast<uint8_t>(focused_pos)};
	return w;
}

/// Ports legacy `HorizontalMenu::renderMenuItems`, over one page's columns.
void render_page(OledFrame& f, Rect rect, std::span<const Column> cols, const PageWindow& w, int32_t focused) {
	// Legacy's base_y is a literal `14 + OLED_MAIN_TOPMOST_PIXEL` with no panel-height branch, so
	// it is the same row on every geometry -- NOT list's height-selected kMenuBaseY48/64; see the
	// note on kHorizontalMenuBaseY in ui/widgets/core/metrics.h.
	const int32_t base_y = rect.y + core::kHorizontalMenuBaseY;
	const int32_t column_width = rect.w / kPageSlots;
	const int32_t page_columns = w.last - w.first;
	int32_t current_x = rect.x;

	for (int32_t i = w.first; i < w.last; i++) {
		const Column& col = cols[i];
		const bool is_selected = i == focused;
		const int32_t slots = std::max<int32_t>(1, col.slots);
		const int32_t box_width = column_width * slots;
		const int32_t label_y = base_y + core::kHorizontalBoxHeight - kLabelHeight;
		int32_t content_height = core::kHorizontalBoxHeight;

		if (col.span_next > 0 && col.relevant) {
			// A container (`HorizontalMenu::renderMenuItems` in
			// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): its render over its columns' combined width,
			// at the full box height, with no label and no highlight for any of them.
			const int32_t covered = std::min<int32_t>(col.span_next, w.last - 1 - i);
			if (col.render != nullptr) {
				render_slot(f, Rect{current_x, base_y, box_width * (covered + 1), core::kHorizontalBoxHeight}, col,
				            is_selected);
			}
			current_x += box_width * (covered + 1);
			i += covered;
			continue;
		}

		if (col.show_label) {
			column_label(f, col, label_y, current_x, box_width, is_selected);
			content_height -= kLabelHeight;
		}

		if (!col.relevant) {
			// A dash in the title face, centred across the whole box (not the box less one
			// pixel that a value region gets).
			text(f, Rect{current_x, base_y + core::kHorizontalSlotYOffset, box_width, core::kTextTitleSizeY}, "-",
			     TextStyle{.font = gfx::oled::FontId::MetricBold9, .truncate = true});
		}
		else if (col.render != nullptr) {
			// Matches legacy's renderInHorizontalMenu value-region geometry: one pixel narrower
			// than the box.
			render_slot(f, Rect{current_x, base_y, box_width - 1, content_height}, col, is_selected);
		}

		// Highlight the focused column, unless it is the page's only column and fills the page.
		if (is_selected && (page_columns > 1 || std::max<int32_t>(1, cols[w.first].slots) < kPageSlots)) {
			if (f.style.highlighting == core::Highlighting::FullInversion) { // `HorizontalMenu::renderMenuItems`
				// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`)
				const bool whole_slot = !col.show_label || col.is_submenu;
				const int32_t start_y = whole_slot ? base_y - 1 : label_y;
				const int32_t end_y = whole_slot ? base_y + core::kHorizontalBoxHeight - 1 : label_y + kLabelHeight - 1;
				f.invert_rounded(Rect{current_x + 1, start_y, box_width - 3, end_y - start_y + 1});
			}
			else {
				// `HorizontalMenu::renderMenuItems` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`):
				// `PARTIAL_INVERSION` falls through into `NO_INVERSION`, both reaching this same line-draw -- so this
				// `else` covers both arms with no `NoInversion`-specific branch of its own, exactly as legacy has none.
				// The row is `OLED_MAIN_VISIBLE_HEIGHT + 2` in canvas coordinates, i.e. three rows up from the bottom
				// of the visible area; taken frame-relative here, because the canvas-absolute reading falls off the
				// bottom of a panel with no bezel.
				f.hline(rect.bottom() - 3, current_x, current_x + box_width - 2);
			}
		}

		current_x += box_width;
	}

	placeholders(f, rect, current_x, base_y, column_width);
}

} // namespace

Paging paging_of(std::span<const Column> cols, int32_t focused) {
	return window_of(cols, focused).paging;
}

int32_t column_under_button(std::span<const Column> cols, int32_t focused, int32_t button) {
	const PageWindow w = window_of(cols, focused);
	int32_t x = 0;
	for (int32_t i = w.first; i < w.last; i++) {
		const int32_t slots = std::max<int32_t>(1, cols[i].slots);
		if (button >= x && button < x + slots) {
			return i;
		}
		x += slots;
	}
	return -1;
}

int32_t page_switch(std::span<const Column> cols, int32_t focused, int32_t direction) {
	const PageWindow w = window_of(cols, focused);
	const int32_t total = w.paging.total_pages;
	if (total <= 1) {
		return focused; // legacy's `totalPages <= 1` early return
	}
	int32_t target_page = (w.paging.page + direction) % total;
	if (target_page < 0) {
		target_page += total;
	}

	// `selectMenuItem`'s walk, with its own page break: slots alone, not `window_of`'s relevance-gated rule. A group's
	// member boundary still starts a page.
	const int32_t n = static_cast<int32_t>(cols.size());
	int32_t page = 0;
	int32_t acquired = 0;
	int32_t pos_on_page = 0;
	int32_t candidate = -1;
	for (int32_t i = 0; i < n; i++) {
		const int32_t slots = std::max<int32_t>(1, cols[i].slots);
		if ((i > 0 && cols[i].page_break) || acquired + slots > kPageSlots) {
			if (page == target_page) {
				break; // walked off the target page with a candidate already in hand
			}
			page++;
			acquired = 0;
			pos_on_page = 0;
		}
		if (page == target_page) {
			if (cols[i].relevant) {
				candidate = i;
			}
			if (pos_on_page >= w.paging.focused_on_page) {
				break;
			}
		}
		acquired += slots;
		pos_on_page++;
	}
	return candidate >= 0 ? candidate : focused;
}

void title_paged(OledFrame& f, std::string_view s, bool paged) {
	char buf[kTextBufferSize];
	std::string_view out = s;

	if (paged) {
		// The legacy width is a uint8_t, so a title past 255px wraps and is left alone.
		const uint8_t title_width = static_cast<uint8_t>(measure(s, f.style.title_font).w);
		constexpr int32_t paging_width = core::kTextSpacingX * 2 + 10;

		if (title_width > f.bounds().w - paging_width) {
			// Split on spaces. Only the count and the first two words matter, so the walk stops
			// once a third word appears.
			std::string_view words[2];
			size_t count = 0;
			size_t start = 0;
			while (start < s.size() && count < 3) {
				while (start < s.size() && s[start] == ' ') {
					start++;
				}
				if (start >= s.size()) {
					break;
				}
				size_t end = start;
				while (end < s.size() && s[end] != ' ') {
					end++;
				}
				if (count < 2) {
					words[count] = s.substr(start, end - start);
				}
				count++;
				start = end;
			}

			if (count == 2 && !words[0].empty()) {
				size_t len = 0;
				buf[len++] = words[0][0];
				buf[len++] = '.';
				buf[len++] = ' ';
				for (const char c : words[1]) {
					if (len == kTextBufferSize) {
						break;
					}
					buf[len++] = c;
				}
				out = std::string_view{buf, len};
			}
		}
	}

	title(f, out, false); // matches legacy drawScreenTitle(title, false): no separator rule
}

core::Response columns(OledFrame& f, Rect rect, core::ColumnsState& state, std::span<const Column> cols,
                       std::string_view title_text, const PageRender& page) {
	core::Response resp{};
	const int32_t n = static_cast<int32_t>(cols.size());

	// This control does NOT own the select encoder: the scene reads and claims the turn itself,
	// to edit the focused column's value (`HorizontalMenu::selectEncoderAction`'s port,
	// `MenuScene::apply_column_turn`) -- focus moves by instrument button instead
	// (`HorizontalMenu::buttonAction`'s port, `column_under_button`/`page_switch` above). The
	// *press* is only ours when it enters a submenu -- on a value column it passes through the
	// slot's mask to the widget in the slot, which claims it there -- so that claim sits with the
	// `entered` computation below.
	int32_t focused = std::clamp<int32_t>(state.focused, 0, std::max<int32_t>(0, n - 1));
	// "focus moved" is the clamp alone now: a scene whose column list shrank under a stale
	// `state.focused` gets one `changed` frame as the index is pulled back into range. That is
	// the same bound `list` puts on its cursor.
	resp.changed = focused != state.focused;
	state.focused = static_cast<int8_t>(focused);
	if (resp.changed) {
		f.gate().request_repaint(); // navigation renders before the shell blocks
	}

	const PageWindow w = window_of(cols, focused);
	state.page = w.paging.page;
	// The press legacy routed to handleItemAction -> enterSubmenu. Claimed only for a submenu
	// column, which is the only shape in which `columns` consumes it.
	const bool owns_press = n > 0 && cols[focused].is_submenu && cols[focused].relevant;
	if (owns_press) {
		f.claim_select();
	}
	resp.entered = owns_press && f.select_pressed();

	// Legacy got a cleared panel from renderUIsForOled before renderOLED ran; an immediate-mode
	// widget owns its own area instead, exactly as `list` clears its row bands.
	f.clear(rect);

	if (!title_text.empty()) {
		// Drawn through a region so the title lands at the rect's corner and measures itself
		// against the rect's width; `title` itself has no rect parameter.
		f.region(rect, [&](OledFrame& sub) { title_paged(sub, title_text, w.paging.total_pages > 1); });
	}
	page_counters(f, rect, w.paging);
	if (page.draw != nullptr) {
		page.draw(f, focused, page.ctx);
	}
	else {
		render_page(f, rect, cols, w, focused);
	}
	return resp;
}

void meter_column(OledFrame& slot_frame, bool /*focused*/, void* ctx) {
	const auto* data = static_cast<const MeterColumn*>(ctx);
	if (data == nullptr) {
		return;
	}
	meter(slot_frame, slot_frame.bounds(), data->hint, data->norm, data->raw, data->raw_max);
}

void text_column(OledFrame& slot_frame, bool /*focused*/, void* ctx) {
	const auto* data = static_cast<const TextColumn*>(ctx);
	if (data == nullptr) {
		return;
	}
	// Matches legacy's drawStringCentered call: `TextStyle::truncate` over the region.
	const Rect b = slot_frame.bounds();
	text(slot_frame, Rect{b.x, b.y + core::kHorizontalSlotYOffset, b.w, core::kTextSpacingY}, data->value,
	     TextStyle{.font = slot_frame.style.row_font, .truncate = true});

	if (data->strikethrough) {
		// Transcribes `note::Fill::renderInHorizontalMenu`'s `NOT_FILL` arm
		// (`origin/main:src/deluge/gui/menu_item/note/fill.h`): `center_y = slot.start_y + kHorizontalMenuSlotYOffset
		// + 4`, a line from `line_start_x = slot.start_x + 2` to `line_end_x = slot.start_x +
		// slot.width - 4`, with the rows immediately above and below the line cleared first
		// (legacy clears pixel by pixel; `clear` over a one-row span is the same effect).
		const int32_t center_y = b.y + core::kHorizontalSlotYOffset + 4;
		const int32_t x0 = b.x + 2;
		const int32_t x1 = b.x + b.w - 4;
		slot_frame.clear(Rect{x0, center_y - 1, x1 - x0 + 1, 1});
		slot_frame.clear(Rect{x0, center_y + 1, x1 - x0 + 1, 1});
		slot_frame.hline(center_y, x0, x1);
	}
}

void art_column(OledFrame& slot_frame, bool /*focused*/, void* ctx) {
	const auto* data = static_cast<const ArtColumn*>(ctx);
	if (data == nullptr) {
		return;
	}
	const Rect b = slot_frame.bounds();
	const int32_t x = b.x + data->dx;
	const int32_t y = b.y + core::kHorizontalSlotYOffset + data->dy;
	if (data->icon != nullptr) {
		if (data->twin_dx != 0) {
			slot_frame.icon_centered(*data->icon, x + data->twin_dx, b.w, y);
			slot_frame.icon_centered(*data->icon, x - data->twin_dx, b.w, y, true);
		}
		else if (data->centred) {
			slot_frame.icon_centered(*data->icon, x, b.w, y, data->reversed);
		}
		else {
			slot_frame.icon(*data->icon, x, y, data->reversed);
		}
		if (data->dots) {
			slot_frame.pixel(b.x + b.w / 2, y);
			slot_frame.pixel(b.x + b.w / 2, y + 7);
		}
		if (data->badge != 0) {
			// A canvas row counted from the panel's bottom, as legacy's `OLED_MAIN_HEIGHT_PIXELS - kTextSpacingY - 8`.
			const int32_t badge_x = b.x + 4;
			const int32_t badge_y = slot_frame.canvas.geometry().height - core::kTextSpacingY - 8 - slot_frame.origin.y;
			slot_frame.clear(Rect{badge_x - 1, badge_y - 1, core::kTextSpacingX + 3, core::kTextSpacingY + 3});
			const char letter[] = {data->badge};
			text(slot_frame, Rect{badge_x, badge_y, core::kTextSpacingX, core::kTextSpacingY},
			     std::string_view{letter, 1}, TextStyle{.font = slot_frame.style.row_font, .align = Align::Left});
		}
		return;
	}
	if (data->char_gap != 0) {
		const auto n = static_cast<int32_t>(data->text.size());
		const int32_t step = core::kTextSpacingX + data->char_gap;
		int32_t cx = b.x + (b.w - n * step) / 2 + data->dx;
		for (const char c : data->text) {
			const char glyph[] = {data->zero_as_x && c == '0' ? 'X' : c};
			text(slot_frame, Rect{cx, y, core::kTextSpacingX, core::kTextSpacingY}, std::string_view{glyph, 1},
			     TextStyle{.font = slot_frame.style.row_font, .align = Align::Left});
			cx += step;
		}
		return;
	}
	gfx::oled::FontId font = slot_frame.style.row_font;
	int32_t height = core::kTextSpacingY;
	if (data->face == ArtColumn::Face::Title) {
		font = slot_frame.style.title_font;
		height = text_height_for(font);
	}
	else if (data->face == ArtColumn::Face::Big) {
		// `Style` has no field for legacy's "Big" face; the sync-level leaf names it the same way.
		font = gfx::oled::FontId::MetricBold13;
		height = text_height_for(font);
	}
	text(slot_frame, Rect{x, y, b.w, height}, data->text, TextStyle{.font = font, .truncate = true});
}

void submenu_column(OledFrame& slot_frame, bool /*focused*/, void* /*ctx*/) {
	// The bold arrow, centred with legacy's own off-by-one nudge left.
	const Rect b = slot_frame.bounds();
	const int32_t arrow_y = b.y + core::kHorizontalSlotYOffset;
	const int32_t arrow_x = b.x + (b.w - core::kSubmenuIconSpacingX) / 2 - 1;
	slot_frame.icon(gfx::oled::icons::submenuArrowBold, arrow_x, arrow_y);
}

void toggle_column(OledFrame& slot_frame, bool /*focused*/, void* ctx) {
	const auto* data = static_cast<const ToggleColumn*>(ctx);
	if (data == nullptr) {
		return;
	}
	// Matches legacy's drawIconCentered call, one row above the region.
	const Rect b = slot_frame.bounds();
	slot_frame.icon_centered(data->on ? gfx::oled::icons::switcherOn : gfx::oled::icons::switcherOff, b.x, b.w,
	                         b.y - 1);
}

} // namespace deluge::ui::widgets::oled
