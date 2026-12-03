#include "ui/views/oled/value_editor.h"

#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/popup.h"
#include "ui/widgets/oled/text.h"

namespace deluge::ui::views::oled {

namespace {

using gfx::oled::FontId;
using widgets::oled::Align;
using widgets::oled::OledFrame;

bool tall(const OledFrame& f) {
	return f.style.menu_base_y == widgets::core::kMenuBaseY64;
}

/// One Apple7 line across the frame at @p y.
void line(OledFrame& f, int32_t y, std::string_view s, widgets::oled::TextStyle style) {
	widgets::oled::text(f, gfx::oled::Rect{0, y, f.bounds().w, widgets::core::kTextSpacingY}, s, style);
}

void value_line(OledFrame& f, int32_t y, const ValueLine& v) {
	if (v.right.empty()) {
		line(f, y, v.left, {.font = FontId::Apple7, .align = Align::Centre});
		return;
	}
	line(f, y, v.left, {.font = FontId::Apple7, .align = Align::Left});
	line(f, y, v.right, {.font = FontId::Apple7, .align = Align::Right});
}

/// The editors' three lines: a name shrunk to fit, a centred line, the value line.
void three_lines(OledFrame& f, std::string_view first, std::string_view second, const ValueLine& value) {
	int32_t y = tall(f) ? kValueEditorFirstY64 : kValueEditorFirstY48;
	line(f, y, first, {.font = FontId::Apple7, .shrink = true});
	y += kValueEditorLinePitch;
	line(f, y, second, {.font = FontId::Apple7, .align = Align::Centre});
	y += kValueEditorLinePitch;
	value_line(f, y, value);
}

} // namespace

void value_editor(OledFrame& f, const ValueEditor& d) {
	if (const auto* overview = std::get_if<ValueEditor::Overview>(&d.screen)) {
		line(f, tall(f) ? kValueEditorOverviewY64 : kValueEditorOverviewY48, overview->text,
		     {.font = FontId::Apple7, .align = Align::Centre});
	}
	else if (const auto* select = std::get_if<ValueEditor::SelectRow>(&d.screen)) {
		widgets::oled::popup_text(f, select->text, widgets::oled::PopupStyle::Permanent);
	}
	else if (const auto* param = std::get_if<ValueEditor::Param>(&d.screen)) {
		three_lines(f, param->name, param->status, param->value);
	}
	else if (const auto* note = std::get_if<ValueEditor::Note>(&d.screen)) {
		three_lines(f, note->param, note->note, note->value);
	}
}

} // namespace deluge::ui::views::oled
