/// @file
/// @brief `StemExportScene`. See `stem_export_scene.h`.

#include "ui/scenes/overlay/stem_export_scene.h"

#include "ui/scenes/bind/ports/audio_facts.h"
import std.compat;
import deluge.base.text.number_format;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::overlay {

using deluge::ui::shell::Result;
using deluge::ui::shell::SurfaceRole;

std::string stem_export_text(const bind::StemExportProgress& progress) {
	std::string_view noun;
	switch (progress.kind) {
	case bind::StemExportKind::Tracks:
		noun = " instruments";
		break;
	case bind::StemExportKind::Clips:
		noun = " clips";
		break;
	case bind::StemExportKind::Drums:
		noun = " drums";
		break;
	case bind::StemExportKind::Mixdown:
		break;
	}
	return "Exported " + base::text::int_text(progress.done) + " of " + base::text::int_text(progress.total)
	       + std::string{noun};
}

bool StemExportScene::on_enter(const deluge::ui::shell::SceneId& /*id*/) {
	shown_.reset();
	read();
	return true;
}

void StemExportScene::tick(uint32_t /*dt_ms*/) {
	read();
}

void StemExportScene::read() {
	const std::optional<bind::StemExportProgress> now = audio_ != nullptr ? audio_->stem_export() : std::nullopt;
	if (!now.has_value() || now == shown_) {
		return;
	}
	shown_ = now;
	text_ = stem_export_text(*now);
	moved_ = true;
}

void StemExportScene::render_oled(SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main) {
		return;
	}
	// Main clears the screen and draws the count in its permanent popup-looking box.
	deluge::ui::widgets::oled::popup_text(frame, text_, deluge::ui::widgets::oled::PopupStyle::Permanent);
	moved_ = false;
}

Result StemExportScene::handle(const deluge::ui::shell::UiEvent& /*event*/,
                               const deluge::ui::shell::UiContext& /*ctx*/) {
	return {};
}

std::optional<uint32_t> StemExportScene::next_timer() const {
	return moved_ ? 0 : kStemExportPollMs;
}

StemExportScene& stem_export_scene() {
	static StemExportScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::overlay
