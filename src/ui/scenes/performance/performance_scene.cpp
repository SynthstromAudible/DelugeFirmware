#include "ui/scenes/performance/performance_scene.h"

#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/effects.h"

namespace deluge::ui::scenes::performance {

using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::LedId;
using deluge::ui::widgets::core::LedState;

std::array<ColumnLayout, kColumns> default_layout() {
	namespace gp = deluge::host::chains::param;
	namespace colours = deluge::gui::colours;
	const auto column = [](deluge::plugin::ParamId param, RGB colour, RGB tail) {
		return ColumnLayout{.param = param,
		                    .row_values = param == gp::kDelayFeedback ? kDelayRowValues : kRowValues,
		                    .colour = colour,
		                    .tail = tail};
	};
	return {
	    column(gp::kLpfFrequency, colours::red, colours::red.forTail()),
	    column(gp::kLpfResonance, colours::red, colours::red.forTail()),
	    column(gp::kHpfFrequency, colours::pastel::orange, colours::pastel::orangeTail),
	    column(gp::kHpfResonance, colours::pastel::orange, colours::pastel::orangeTail),
	    column(gp::kBass, colours::pastel::yellow, colours::pastel::yellow.forTail()),
	    column(gp::kTreble, colours::pastel::yellow, colours::pastel::yellow.forTail()),
	    column(gp::kReverbAmount, colours::pastel::green, colours::pastel::green.forTail()),
	    column(gp::kDelayFeedback, colours::pastel::blue, colours::pastel::blue.forTail()),
	    column(gp::kDelayRate, colours::pastel::blue, colours::pastel::blue.forTail()),
	    column(gp::kModFXRate, colours::pastel::pink, colours::pastel::pinkTail),
	    column(gp::kModFXDepth, colours::pastel::pink, colours::pastel::pinkTail),
	    column(gp::kModFXFeedback, colours::pastel::pink, colours::pastel::pinkTail),
	    column(gp::kModFXOffset, colours::pastel::pink, colours::pastel::pinkTail),
	    column(gp::kSampleRateReduction, colours::magenta, colours::magenta.forTail()),
	    column(gp::kBitcrushAmount, colours::magenta, colours::magenta.forTail()),
	    column(gp::kStutterRate, colours::blue, colours::blue.forTail()),
	};
}

PerformanceScene& performance_scene() {
	static PerformanceScene scene;
	return scene;
}

void PerformanceScene::open(std::optional<deluge::project::ClipAddress> /*clip*/, const deluge::project::Song* model) {
	model_ = model;
	state_ = PerformanceState{};
	state_.layout = default_layout();
	// `loadDefaultLayout`: a quantized stutter's column takes one row per stutter length.
	if (ports_ != nullptr && ports_->performance != nullptr) {
		for (ColumnLayout& column : state_.layout) {
			if (column.param && ports_->performance->quantized_stutter(*column.param)) {
				column.row_values = kQuantizedStutterRowValues;
			}
		}
	}
}

bool PerformanceScene::on_enter(const deluge::ui::shell::SceneId& /*id*/) {
	return true;
}

void PerformanceScene::render_oled(deluge::ui::shell::SurfaceRole /*role*/,
                                   deluge::ui::widgets::oled::OledFrame& frame) {
	// The OLED renders first in a tick: the columns follow the song before either surface presents them. An undo
	// reaches the song without a fact this scene is told of, and repaints; reading the song here is what catches it.
	rederive_presses();
	deluge::ui::views::oled::performance_display(frame, present_display());
}

void PerformanceScene::render_grid(deluge::ui::widgets::grid::GridFrame& frame) {
	frame.region(deluge::ui::gfx::grid::Rect{0, 0, static_cast<int32_t>(kColumns), static_cast<int32_t>(kRows)},
	             [&](deluge::ui::widgets::grid::GridFrame& main) {
		             deluge::ui::views::grid::performance_pads(main, present_pads());
	             });
}

void PerformanceScene::leds(deluge::ui::widgets::core::LedFrame& frame) {
	// `PerformanceView::setCentralLEDStates`: KEYBOARD lit while performing; in an editing mode KEYBOARD and BACK
	// blink, and SAVE while there are changes to save.
	constexpr LedState kOff{LedState::Kind::Off, 0, 0};
	constexpr LedState kOn{LedState::Kind::On, 0, 0};
	// `indicator_leds::blinkLed`: lit for `kInitialFlashTime`, then toggling every `kFlashTime`.
	constexpr LedState kBlink{.kind = LedState::Kind::Blink,
	                          .period_ms = static_cast<uint16_t>(deluge::ui::widgets::core::kFlashTime),
	                          .until_ms = 0,
	                          .first_ms = static_cast<uint16_t>(deluge::ui::widgets::core::kInitialFlashTime)};
	const bool editing = state_.mode != EditingMode::Off;
	(void)frame.set(static_cast<LedId>(ButtonId::Keyboard), editing ? kBlink : kOn);
	(void)frame.set(static_cast<LedId>(ButtonId::Back), editing ? kBlink : kOff);
	(void)frame.set(static_cast<LedId>(ButtonId::Save), editing && state_.any_changes_to_save ? kBlink : kOff);
	for (const ButtonId b :
	     {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv, ButtonId::Scale, ButtonId::CrossScreen}) {
		(void)frame.set(static_cast<LedId>(b), kOff);
	}
}

deluge::ui::shell::Result PerformanceScene::handle(const deluge::ui::shell::UiEvent& event,
                                                   const deluge::ui::shell::UiContext& ctx) {
	using deluge::ui::shell::UiEvent;
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return pad(event.x, event.y, event.on, ctx);
	default:
		return {};
	}
}

deluge::ui::widgets::grid::GreyoutMask PerformanceScene::greyout_mask() const {
	return state_.mode != EditingMode::Off ? deluge::ui::widgets::grid::GreyoutMask{.cols = 0x03u, .rows = 0}
	                                       : deluge::ui::widgets::grid::GreyoutMask{};
}

} // namespace deluge::ui::scenes::performance
