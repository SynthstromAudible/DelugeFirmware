module deluge.ui.shell.router;
import std.compat;
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::shell {

namespace {

/// @brief Is \p e a mod button or a gold-knob turn -- the events `services.mod_knobs->handle` is
///        consulted for, *after* the top scene has had them and declined?
///
/// `mod_knobs` is the port of `View`, and `View` is what `UI`'s **base-class** implementations of
/// `modEncoderAction`/`modButtonAction` forward to in main (`origin/main:src/deluge/gui/ui/ui.cpp`;
/// `origin/main:src/deluge/gui/ui/ui.cpp`'s hooks call `root_knobs::turn`/`mod_button` instead). The dispatchers call
/// the current UI, never `view` directly -- `interpretEncoders` in `origin/main:src/deluge/hid/encoder_input.cpp`,
/// `Buttons::buttonAction`'s mod-button loop in `origin/main:src/deluge/hid/buttons.cpp` -- so a UI that overrides the
/// hook wins and one that does not falls through to `View`. Hence: scene first, service second. See `Router::route`'s
/// doc for the override census.
///
/// A gold knob's own push (`ButtonId::ModEnc0`/`ModEnc1`) is included too, from one step further down the same
/// dispatcher: `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`) handles `MOD_ENCODER_0`/`MOD_ENCODER_1`
/// in its *tail* (`origin/main:src/deluge/hid/buttons.cpp`, reached only past the `getCurrentUI()->buttonAction` call),
/// and the line it runs there is `getCurrentUI()->modEncoderButtonAction(n, on)` (`origin/main:src/deluge/gui/ui/ui.h`)
/// -- again a hook whose base implementation (main's `UI::modEncoderButtonAction`,
/// `origin/main:src/deluge/gui/ui/ui.cpp`, forwards to `view`; `origin/main:src/deluge/gui/ui/ui.cpp`'s calls
/// `root_knobs::push`), and which five UIs override (`origin/main:src/deluge/gui/views/instrument_clip_view.h`,
/// `SoundEditor::modEncoderButtonAction` in `origin/main:src/deluge/gui/ui/sound_editor.h`,
/// `origin/main:src/deluge/gui/views/session_view.h`, `origin/main:src/deluge/gui/views/performance_view.h`,
/// `origin/main:src/deluge/gui/views/automation_view.h`). Scene first, then here.
///
/// @note Legacy reaches the two pushes only *after* the current UI. In a service-first chain that
///       would mean "never a `mod_knobs` event", leaving main's `View::modEncoderButtonAction`
///       (`origin/main:src/deluge/gui/views/view.cpp`) unreachable; the scene-first chain is what lets them be
///       `mod_knobs` events.
bool is_mod_or_gold(const UiEvent& e) {
	switch (e.kind) {
	case UiEvent::Kind::Button:
		return static_cast<uint8_t>(e.button) >= static_cast<uint8_t>(ButtonId::Mod0)
		       && static_cast<uint8_t>(e.button) <= static_cast<uint8_t>(ButtonId::Mod7);
	case UiEvent::Kind::EncoderButton:
		return e.button == ButtonId::ModEnc0 || e.button == ButtonId::ModEnc1;
	case UiEvent::Kind::Encoder:
		return e.encoder == widgets::core::EncoderRole::GoldUpper || e.encoder == widgets::core::EncoderRole::GoldLower;
	default:
		return false;
	}
}

} // namespace

Scene& Router::target_for(const UiEvent& event) {
	Scene& top = stack_.input_top();
	const bool scroll = event.kind == UiEvent::Kind::Encoder
	                    && (event.encoder == widgets::core::EncoderRole::Horizontal
	                        || event.encoder == widgets::core::EncoderRole::Vertical);
	if (!scroll || !top.passes_scroll_to_root() || stack_.scenes().empty()) {
		return top;
	}
	return *stack_.scenes().front();
}

bool Router::run_chain(const UiEvent& event, const UiContext& ctx) {
	// A select turn with CLIP or RECORD held, and a vertical turn with SHIFT and LEARN held, are taken ahead of every
	// UI, as main's encoder task takes them: the pads' refresh time, the threshold readout and the pads' dimmer
	// (`GlobalControls::handle`). A tempo turn over a stacked scene goes there too.
	const bool select_chord = event.encoder == widgets::core::EncoderRole::Select
	                          && (ctx.held.has(ButtonId::Clip) || ctx.held.has(ButtonId::Record));
	const bool vertical_chord =
	    event.encoder == widgets::core::EncoderRole::Vertical && ctx.shift && ctx.held.has(ButtonId::Learn);
	// Main's encoder task turns the tempo whatever the current UI, but for the quantize of the clip view and the
	// automation note editor (`origin/main:src/deluge/hid/encoder_input.cpp`): only the root may take it first.
	const bool tempo_over_root =
	    event.encoder == widgets::core::EncoderRole::Tempo && stack_.has_input_scene_above_root();
	if (event.kind == UiEvent::Kind::Encoder && (select_chord || vertical_chord || tempo_over_root)) {
		(void)route_to_global_controls(event, ctx);
		return true;
	}
	// `input_top()`, not `top()`: a popup, a console line or the working animation sits on the
	// stack without ever taking the input of the scene it is drawn over (`Scene::input_transparent`,
	// and legacy's own popups, which are composited into the OLED image and route nothing --
	// `OLED::sendMainImage` (`origin/main:src/deluge/hid/display/oled.cpp`)).
	const Result scene_result = target_for(event).handle_routed(event, ctx);
	apply(scene_result);
	if (scene_result.handled) {
		return true;
	}

	// `mod_knobs` is `View`, and `View` is the *base-class fallback* the current UI drops through
	// to -- so it is consulted only once the scene has declined. See `is_mod_or_gold`. Main's dispatch ends there for
	// these: the mod-button loop jumps to `dealtWith`, a gold turn is the encoder task's last call, and a gold push is
	// the tail's own arm, so nothing past the hook sees one.
	if (is_mod_or_gold(event)) {
		Result mod_result = services_.mod_knobs->handle(event, ctx);
		apply(mod_result);
		if (mod_result.handled) {
			return true;
		}
		dropped_++;
		return false;
	}

	Result global_result = services_.global_controls->handle(event, ctx);
	apply(global_result);
	if (global_result.handled) {
		return true;
	}

	// `midi_learn` last. The four `View::buttonAction` arms it owns
	// (`origin/main:src/deluge/gui/views/view.cpp`) sit in the SAME `if`/`else if` chain as the arms `global_controls`
	// owns, so their relative order is only observable if both could claim one event -- and
	// `GlobalControls::view_button_action` answers `ViewArm::LearnOwns` for exactly those four, reporting them
	// unhandled and suppressing its own tail for them. Last is what keeps that abstention live.
	//
	// It is also the order of a MIDI learn offer: the input-top scene (the menu, learning into its focused item) and
	// then the song view's learn, as legacy's `SoundEditor` answers before `View` does.
	Result learn_result = services_.midi_learn->handle(event, ctx);
	apply(learn_result);
	if (learn_result.handled) {
		return true;
	}

	dropped_++;
	return false;
}

Service::PreArm Router::pre_arm(const UiEvent& event, const UiContext& ctx) const {
	return services_.global_controls->pre_arm(event, ctx);
}

bool Router::route_to_global_controls(const UiEvent& event, const UiContext& ctx) {
	const Result r = services_.global_controls->handle(event, ctx);
	apply(r);
	return r.handled;
}

bool Router::offer_view_arms(const UiEvent& event, const UiContext& ctx) {
	Result r = services_.global_controls->handed_down_button(event, ctx);
	apply(r);
	return r.handled;
}

bool Router::route(const UiEvent& event, const UiContext& ctx) {
	return run_chain(event, ctx);
}

void Router::apply(const Result& result) {
	const Scene* const input_top_before = &stack_.input_top();
	for (const Action& action : result.actions) {
		switch (action.kind) {
		case Action::Kind::Push:
			stack_.push(action.id);
			break;
		case Action::Kind::Replace:
			stack_.replace_top(action.id);
			break;
		case Action::Kind::ReplaceRoot:
			stack_.replace_root(action.id);
			break;
		case Action::Kind::Pop:
			stack_.pop(action.pop_to);
			break;
		case Action::Kind::Remove:
			stack_.remove(action.pop_to);
			break;
		case Action::Kind::Popup:
			popup_string_ = action.popup_string;
			popup_type_ = action.popup_type;
			popup_if_free_ = action.popup_if_free;
			break;
		case Action::Kind::Repaint: {
			// SurfaceRole::None keeps its "no surface, never matches" meaning (surfaces.cppm): it is
			// a no-op here, not an "all surfaces" sentinel -- RepaintAll is that.
			const size_t i = static_cast<size_t>(action.surface);
			if (i < kSurfaceCount) {
				repaint_[i] = true;
			}
			break;
		}
		case Action::Kind::RepaintAll:
			for (bool& flag : repaint_) {
				flag = true;
			}
			// The grid too. `SurfaceRole` names OLED panels only, so this is the only action that
			// can reach the pads at all -- see `grid_repaint_requested()`.
			grid_repaint_ = true;
			break;
		case Action::Kind::LockInput:
			lowering_.set_input_lock(action.lock);
			break;
		case Action::Kind::UseUpSelect:
			lowering_.mark_press_used_up(ButtonId::SelectEnc);
			break;
		}
	}
	// A scene that acts on Select's release and has just taken the input -- opened, or returned to -- uses the current
	// press up now, before another event of this tick can release it: legacy's `SoundEditor::opened` and
	// `focusRegained` set `Buttons::selectButtonPressUsedUp` (`origin/main:src/deluge/hid/buttons.h`) at that moment
	// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	if (Scene& top = stack_.input_top(); &top != input_top_before && top.select_acts_on_release()) {
		lowering_.mark_press_used_up(ButtonId::SelectEnc);
	}
}

bool Router::repaint_requested(SurfaceRole role) const {
	const size_t i = static_cast<size_t>(role);
	return i < kSurfaceCount && repaint_[i];
}

void Router::clear_repaint_requests() {
	for (bool& flag : repaint_) {
		flag = false;
	}
	grid_repaint_ = false;
}

} // namespace deluge::ui::shell
