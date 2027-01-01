module deluge.ui.shell.loading_scene;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::shell {

bool LoadingScene::on_enter(const SceneId&) {
	// Zero re-arms: `period_ms` doubles as "armed" for `ui::widgets::oled::working` (see `Blink`'s own
	// doc), so resetting it here restarts the animation from its first frame on every entry
	// rather than continuing wherever a previous loading run's clock left it.
	blink_.period_ms = 0;
	return true;
}

Result LoadingScene::handle(const UiEvent& event, const UiContext& /*ctx*/) {
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return Result{.handled = true};
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		if ((event.button == ButtonId::Load || event.button == ButtonId::SelectEnc) && load_button_ != nullptr) {
			load_button_(event.on);
			return Result{.handled = true};
		}
		return Result::unhandled();
	case UiEvent::Kind::Encoder:
		if (event.encoder == widgets::core::EncoderRole::Select && select_turn_ != nullptr) {
			select_turn_(event.delta);
			return Result{.handled = true};
		}
		return Result::unhandled();
	default:
		return Result::unhandled();
	}
}

void LoadingScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main) {
		return;
	}
	ui::widgets::oled::working(frame, frame.bounds(), "Loading", blink_);
}

} // namespace deluge::ui::shell
