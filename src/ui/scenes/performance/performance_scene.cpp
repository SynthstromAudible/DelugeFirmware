#include "ui/scenes/performance/performance_scene.h"
#include "base/notify/dirty_set.h"
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/session/session_scene.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.performance;
import deluge.ui.views.oled.performance;
import deluge.ui.views.oled.session_main;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::performance {

using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::widgets::core::LedId;
using deluge::ui::widgets::core::LedState;

namespace {

namespace gp = deluge::host::chains::param;
namespace colors = deluge::ui::gfx::colors;

/// `PerformanceView`'s song params: each one's shortcut pad and colours.
constexpr std::array<SongParam, 20> kSongParams{{
    {.param = gp::kLpfFrequency, .x = 8, .y = 7, .colour = colors::red, .tail = colors::red.for_tail()},
    {.param = gp::kLpfResonance, .x = 8, .y = 6, .colour = colors::red, .tail = colors::red.for_tail()},
    {.param = gp::kLpfMorph, .x = 8, .y = 4, .colour = colors::red, .tail = colors::red.for_tail()},
    {.param = gp::kHpfFrequency, .x = 9, .y = 7, .colour = colors::pastel::orange, .tail = colors::pastel::orangeTail},
    {.param = gp::kHpfResonance, .x = 9, .y = 6, .colour = colors::pastel::orange, .tail = colors::pastel::orangeTail},
    {.param = gp::kHpfMorph, .x = 9, .y = 4, .colour = colors::pastel::orange, .tail = colors::pastel::orangeTail},
    {.param = gp::kBass, .x = 10, .y = 6, .colour = colors::pastel::yellow, .tail = colors::pastel::yellow.for_tail()},
    {.param = gp::kTreble,
	 .x = 11,
	 .y = 6,
	 .colour = colors::pastel::yellow,
	 .tail = colors::pastel::yellow.for_tail()},
    {.param = gp::kBassFreq,
	 .x = 10,
	 .y = 7,
	 .colour = colors::pastel::yellow,
	 .tail = colors::pastel::yellow.for_tail()},
    {.param = gp::kTrebleFreq,
	 .x = 11,
	 .y = 7,
	 .colour = colors::pastel::yellow,
	 .tail = colors::pastel::yellow.for_tail()},
    {.param = gp::kReverbAmount,
	 .x = 13,
	 .y = 3,
	 .colour = colors::pastel::green,
	 .tail = colors::pastel::green.for_tail()},
    {.param = gp::kDelayFeedback,
	 .x = 14,
	 .y = 3,
	 .colour = colors::pastel::blue,
	 .tail = colors::pastel::blue.for_tail()},
    {.param = gp::kDelayRate, .x = 14, .y = 0, .colour = colors::pastel::blue, .tail = colors::pastel::blue.for_tail()},
    {.param = gp::kModFXRate, .x = 12, .y = 7, .colour = colors::pastel::pink, .tail = colors::pastel::pinkTail},
    {.param = gp::kModFXDepth, .x = 12, .y = 6, .colour = colors::pastel::pink, .tail = colors::pastel::pinkTail},
    {.param = gp::kModFXFeedback, .x = 12, .y = 5, .colour = colors::pastel::pink, .tail = colors::pastel::pinkTail},
    {.param = gp::kModFXOffset, .x = 12, .y = 4, .colour = colors::pastel::pink, .tail = colors::pastel::pinkTail},
    {.param = gp::kSampleRateReduction, .x = 6, .y = 5, .colour = colors::magenta, .tail = colors::magenta.for_tail()},
    {.param = gp::kBitcrushAmount, .x = 6, .y = 6, .colour = colors::magenta, .tail = colors::magenta.for_tail()},
    {.param = gp::kStutterRate, .x = 5, .y = 7, .colour = colors::blue, .tail = colors::blue.for_tail()},
}};

/// `defaultLayoutForPerformance`'s params, column by column.
constexpr std::array<deluge::plugin::ParamId, kColumns> kDefaultColumns{
    gp::kLpfFrequency, gp::kLpfResonance,  gp::kHpfFrequency,  gp::kHpfResonance,        gp::kBass,
    gp::kTreble,       gp::kReverbAmount,  gp::kDelayFeedback, gp::kDelayRate,           gp::kModFXRate,
    gp::kModFXDepth,   gp::kModFXFeedback, gp::kModFXOffset,   gp::kSampleRateReduction, gp::kBitcrushAmount,
    gp::kStutterRate};

} // namespace

std::span<const SongParam> song_params() {
	return kSongParams;
}

const SongParam* shortcut_at(int32_t x, int32_t y) {
	for (const SongParam& p : kSongParams) {
		if (p.x == x && p.y == y) {
			return &p;
		}
	}
	return nullptr;
}

std::array<ColumnLayout, kColumns> default_layout() {
	std::array<ColumnLayout, kColumns> out{};
	for (size_t x = 0; x < kColumns; x++) {
		for (const SongParam& p : kSongParams) {
			if (p.param == kDefaultColumns[x]) {
				out[x] = ColumnLayout{.param = p.param,
				                      .shortcut_x = p.x,
				                      .shortcut_y = p.y,
				                      .row_values = p.param == gp::kDelayFeedback ? kDelayRowValues : kRowValues,
				                      .colour = p.colour,
				                      .tail = p.tail};
			}
		}
	}
	return out;
}

PerformanceScene& performance_scene() {
	static PerformanceScene scene;
	return scene;
}

void PerformanceScene::open(std::optional<deluge::project::ClipAddress> clip, const deluge::project::Song* model) {
	model_ = model;
	clip_ = clip;
	// The columns, their presses and their edits outlive a visit, and the card's file is read once a boot, as legacy's
	// `successfullyReadDefaultsFromFile` has it.
	if (initialised_) {
		return;
	}
	initialised_ = true;
	state_ = PerformanceState{};
	seen_undo_generation_ =
	    ports_ != nullptr && ports_->performance != nullptr ? ports_->performance->undo_generation() : 0;
	state_.layout = default_layout();
	state_.saved.layout = state_.layout;
	// The card's layout file, read once; until it arrives the columns are the default's.
	layout_pending_ = ports_ != nullptr && ports_->performance_layouts != nullptr;
	if (layout_pending_) {
		ports_->performance_layouts->request_read();
	}
	quantize_stutter_rows();
}

void PerformanceScene::quantize_stutter_rows() {
	// `loadDefaultLayout`: a quantized stutter's column takes one row per stutter length.
	if (ports_ == nullptr || ports_->performance == nullptr) {
		return;
	}
	for (size_t x = 0; x < kColumns; x++) {
		ColumnLayout& column = state_.layout[x];
		if (column.param && ports_->performance->quantized_stutter(*column.param)) {
			column.row_values = kQuantizedStutterRowValues;
			state_.saved.layout[x].row_values = kQuantizedStutterRowValues;
		}
	}
}

bool PerformanceScene::on_enter(const deluge::ui::shell::SceneId& /*id*/) {
	// The arranger beneath shows the rows at its scroll, as it did when the view was entered from it.
	if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().performance_entered();
	}
	return true;
}

void PerformanceScene::on_exit() {
	if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().performance_left();
	}
}

void PerformanceScene::render_oled(deluge::ui::shell::SurfaceRole /*role*/,
                                   deluge::ui::widgets::oled::OledFrame& frame) {
	// The OLED renders first in a tick: the columns follow the song before either surface presents them. An undo
	// reaches the song without a fact this scene is told of, and repaints; reading the song here is what catches it.
	poll_layout();
	rederive_presses();
	// A queued launch's countdown over the screen, as the session's graphics routine drew it under the view.
	if (const std::optional<std::string> countdown = countdown_text()) {
		deluge::ui::widgets::core::ScrollText name{};
		deluge::ui::widgets::core::ScrollText info{};
		deluge::ui::views::oled::session_main(frame, deluge::ui::views::oled::SessionNotice{.text = *countdown}, name,
		                                      info);
		return;
	}
	// A held track's names over the arranger, drawn over an FX display until one is drawn again, a knob turn draws
	// the view's own display, or the view draws its whole screen.
	if (over_arranger() && deluge::ui::scenes::arranger::arranger_scene().render_names_under_performance(frame)) {
		return;
	}
	deluge::ui::views::oled::performance_display(frame, present_display());
}

void PerformanceScene::render_grid(deluge::ui::widgets::grid::GridFrame& frame) {
	frame.region(deluge::ui::gfx::grid::Rect{0, 0, static_cast<int32_t>(kColumns), static_cast<int32_t>(kRows)},
	             [&](deluge::ui::widgets::grid::GridFrame& main) {
		             deluge::ui::views::grid::performance_pads(main, present_pads());
	             });
	// The sidebar: the session's or the arranger's, drawn by its scene.
	if (over_session()) {
		deluge::ui::scenes::session::session_scene().render_under_performance(frame);
	}
	else if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().render_under_performance(frame);
	}
	// The VU meter over it while it takes the sidebar, drawn as legacy's sidebar render drew it (its two columns
	// cleared first).
	if (const std::optional<bind::VuLevels> vu = ports_->performance_root->sidebar_vu_meter()) {
		deluge::ui::widgets::grid::vu_meter(frame, static_cast<int32_t>(kColumns), vu->left, vu->right);
	}
}

void PerformanceScene::leds(deluge::ui::widgets::core::LedFrame& frame) {
	// `PerformanceView::setCentralLEDStates`: KEYBOARD lit while performing; in an editing mode KEYBOARD and BACK
	// blink, and SAVE while there are changes to save. Legacy's blinks share one phase, which each `blinkLed`
	// restarts (`indicator_leds` (`origin/main:src/deluge/hid/led/indicator_leds.h`)): the shell's shared phase,
	// restarted where legacy restarted it.
	using deluge::ui::widgets::core::BlinkRate;
	constexpr LedState kOff{LedState::Kind::Off, 0, 0};
	constexpr LedState kOn{LedState::Kind::On, 0, 0};
	constexpr LedState kBlink = LedState::shared(BlinkRate::Normal);
	const bool editing = state_.mode != EditingMode::Off;
	// A track held in the arranger beneath: its names' LEDs (`displayOutputName`), its type blinking and KEYBOARD out,
	// until its release sets the view's own again.
	auto* const arranger = over_arranger() ? &deluge::ui::scenes::arranger::arranger_scene() : nullptr;
	const deluge::ui::scenes::arranger::ArrangerScene::TypeLeds type =
	    arranger != nullptr ? arranger->type_leds_under_performance()
		                    : deluge::ui::scenes::arranger::ArrangerScene::TypeLeds{};
	const std::optional<deluge::project::TrackKind> held_kind = type.blinking;
	(void)frame.set(static_cast<LedId>(ButtonId::Keyboard), type.shown ? kOff : editing ? kBlink : kOn);
	(void)frame.set(static_cast<LedId>(ButtonId::Back), editing ? kBlink : kOff);
	(void)frame.set(static_cast<LedId>(ButtonId::Save), editing && state_.any_changes_to_save ? kBlink : kOff);
	for (const auto& [b, kind] : {std::pair{ButtonId::Synth, deluge::project::TrackKind::SYNTH},
	                              std::pair{ButtonId::Kit, deluge::project::TrackKind::KIT},
	                              std::pair{ButtonId::Midi, deluge::project::TrackKind::MIDI_OUT},
	                              std::pair{ButtonId::Cv, deluge::project::TrackKind::CV}}) {
		(void)frame.set(static_cast<LedId>(b), held_kind == kind ? kBlink : kOff);
	}
	for (const ButtonId b : {ButtonId::Scale, ButtonId::CrossScreen}) {
		(void)frame.set(static_cast<LedId>(b), kOff);
	}
	if (arranger != nullptr && arranger->take_blink_restart()) {
		blink_restart_ = true;
	}
	if (blink_restart_) {
		frame.restart(BlinkRate::Normal);
		blink_restart_ = false;
	}
}

deluge::ui::shell::Result PerformanceScene::handle(const deluge::ui::shell::UiEvent& event,
                                                   const deluge::ui::shell::UiContext& ctx) {
	using deluge::ui::shell::UiEvent;
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return pad(event.x, event.y, event.on, ctx);
	case UiEvent::Kind::EncoderButton:
		// A gold knob's push the view takes from the knobs: a held stutter's.
		if (event.button == deluge::ui::shell::ButtonId::ModEnc0
		    || event.button == deluge::ui::shell::ButtonId::ModEnc1) {
			Result r;
			r.handled = gold_knob_pushed(event.button == deluge::ui::shell::ButtonId::ModEnc0 ? 0 : 1, event.on);
			return r;
		}
		return button(event, ctx); // SELECT, X_ENC and Y_ENC pressed: the lowering's encoder pushes
	case UiEvent::Kind::Button:
		return button(event, ctx);
	case UiEvent::Kind::Encoder: {
		using deluge::ui::widgets::core::EncoderRole;
		Result r;
		r.handled = true;
		(void)r.actions.try_push_back(deluge::ui::shell::Action{.kind = deluge::ui::shell::Action::Kind::RepaintAll});
		switch (event.encoder) {
		case EncoderRole::Select:
			// Value editing's row value; otherwise the session's or the arranger's select.
			if (state_.mode == EditingMode::Value && state_.last_press.active) {
				select_turn(event.delta);
			}
			else {
				turn_beneath(event, ctx);
			}
			return r;
		case EncoderRole::Vertical:
			turn_beneath(event, ctx);
			return r;
		case EncoderRole::Horizontal:
			return r; // the view neither scrolls nor zooms
		default:
			return {};
		}
	}
	default:
		return {};
	}
}

bool PerformanceScene::whole_screen_rendered(uint32_t /*now_ms*/) {
	if (own_render_pending_) {
		own_render_pending_ = false; // the redraw an outside write's FX display asked for
		// One render: a landing's ask for it beneath is spent too.
		if (over_arranger()) {
			deluge::ui::scenes::arranger::arranger_scene().own_render_seen();
		}
		return false;
	}
	const bool had = state_.fx_display.has_value();
	state_.fx_display.reset();
	const bool names = over_arranger() && deluge::ui::scenes::arranger::arranger_scene().names_end_under_performance();
	return had || names;
}

bool PerformanceScene::over_session() const {
	return ports_ != nullptr && ports_->performance_root != nullptr && !ports_->performance_root->over_arranger();
}

bool PerformanceScene::over_arranger() const {
	return ports_ != nullptr && ports_->performance_root != nullptr && ports_->performance_root->over_arranger();
}

void PerformanceScene::turn_beneath(const deluge::ui::shell::UiEvent& event, const deluge::ui::shell::UiContext& ctx) {
	if (over_session()) {
		(void)deluge::ui::scenes::session::session_scene().performance_turn(event, ctx);
	}
	else if (over_arranger()) {
		(void)deluge::ui::scenes::arranger::arranger_scene().performance_turn(event, ctx);
	}
}

std::optional<uint32_t> PerformanceScene::next_timer() const {
	if (over_session()) {
		return deluge::ui::scenes::session::session_scene().next_timer();
	}
	if (over_arranger()) {
		return deluge::ui::scenes::arranger::arranger_scene().next_timer();
	}
	return std::nullopt;
}

void PerformanceScene::tick(uint32_t dt_ms) {
	if (over_session()) {
		deluge::ui::scenes::session::session_scene().tick(dt_ms);
	}
	else if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().tick(dt_ms);
	}
}

void PerformanceScene::tick_at(uint32_t now_ms, uint32_t dt_ms) {
	// The scene beneath takes the shell's own time, as it does as the root: a sidebar pad sets its clock to the
	// press's, and a tick adding its whole `dt_ms` on top would count the time before the press twice.
	if (over_session()) {
		deluge::ui::scenes::session::session_scene().tick_at(now_ms, dt_ms);
	}
	else if (over_arranger()) {
		deluge::ui::scenes::arranger::arranger_scene().tick_at(now_ms, dt_ms);
	}
}

std::optional<std::string> PerformanceScene::countdown_text() const {
	if (!over_session() || state_.mode != EditingMode::Off || ports_->session == nullptr) {
		return std::nullopt;
	}
	const std::optional<int32_t> remaining = ports_->session->launch_countdown();
	if (!remaining || *remaining <= 0) {
		return std::nullopt;
	}
	return views::oled::launch_countdown_text(*remaining);
}

bool PerformanceScene::frame_driven() const {
	return over_session() && ports_->session != nullptr && ports_->session->launch_countdown().has_value();
}

deluge::ui::widgets::grid::GreyoutMask PerformanceScene::greyout_mask() const {
	return state_.mode != EditingMode::Off ? deluge::ui::widgets::grid::GreyoutMask{.cols = 0x03u, .rows = 0}
	                                       : deluge::ui::widgets::grid::GreyoutMask{};
}

RootFacts PerformanceScene::root_facts() const {
	// The view answers for the session or the arranger it was entered from; its knobs are the song's.
	const bool over_arranger =
	    ports_ != nullptr && ports_->performance_root != nullptr && ports_->performance_root->over_arranger();
	return {.view = over_arranger ? RootContext::Arranger : RootContext::Session, .performance = true};
}

void PerformanceScene::root_focus_regained() {
	if (ports_ != nullptr && ports_->performance_root != nullptr) {
		ports_->performance_root->focus_regained();
	}
}

void PerformanceScene::root_frame() {
	if (ports_ != nullptr && ports_->performance_root != nullptr) {
		ports_->performance_root->frame();
	}
}

void PerformanceScene::root_knob_turned() {
	// `PerformanceView::modEncoderAction`'s tail: the knobs' write shows on the FX display, the display's own redraw
	if (mod_knob_turned()) {
		expect_own_render();
		base::notify::raise(base::notify::Dirty::Oled);
	}
}

bool PerformanceScene::gold_knob_pushed(uint8_t which, bool on) {
	// `PerformanceView::modEncoderButtonAction`: the stutter knob is mod 6's upper knob
	const bool stutter_knob =
	    ports_ != nullptr && ports_->performance_root != nullptr && ports_->performance_root->stutter_knob(which);
	const bool taken = mod_knob_pushed(on, stutter_knob);
	if (on && stutter_knob) {
		// The stutter let go: the view's pads and display again.
		base::notify::raise(base::notify::Dirty::GridMain);
		base::notify::raise(base::notify::Dirty::Oled);
	}
	return taken;
}

} // namespace deluge::ui::scenes::performance
