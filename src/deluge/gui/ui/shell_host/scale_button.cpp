/// @file
/// @brief The host's `ScaleButton`: the SCALE button's bodies run on the current instrument clip through the clip
///        screen's own scale commands, which the instrument clip view runs too, so both screens run one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/clip.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/scale_button.h"

#include <cstdint>
#include <optional>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;

/// @return Whether @p clip is the current clip and an instrument clip.
[[nodiscard]] bool current_instrument_clip(project::ClipAddress clip) {
	const ::Clip* current = current_clip_at(clip);
	return current != nullptr && current->type == ClipType::INSTRUMENT;
}

/// The SCALE button's bodies, on the clip screen's commands.
class HostScaleButton final : public bind::ScaleButton {
public:
	void hold(project::ClipAddress clip) override {
		if (!current_instrument_clip(clip)) {
			return;
		}
		currentUIMode = UI_MODE_SCALE_MODE_BUTTON_PRESSED;
		(void)instrumentClipView.commandFlashRootNote();
	}

	void release() override { exitUIMode(UI_MODE_SCALE_MODE_BUTTON_PRESSED); }

	void enter_scale_mode(project::ClipAddress clip, std::optional<uint8_t> y) override {
		if (current_instrument_clip(clip)) {
			// 255: the default root note, pinned where it shows.
			instrumentClipView.enterScaleMode(y.value_or(255));
		}
	}

	void exit_scale_mode(project::ClipAddress clip) override {
		if (current_instrument_clip(clip)) {
			instrumentClipView.exitScaleMode();
		}
	}

	void root_from_row(project::ClipAddress clip, uint8_t y) override {
		if (current_instrument_clip(clip)) {
			(void)instrumentClipView.commandChangeRootNote(y);
		}
	}

	void learn_user_scale(project::ClipAddress clip) override {
		if (current_instrument_clip(clip)) {
			(void)instrumentClipView.commandLearnUserScale();
		}
	}
};

} // namespace

bind::ScaleButton& scale_button() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostScaleButton host;
	return host;
}

} // namespace deluge::gui::shell_host
