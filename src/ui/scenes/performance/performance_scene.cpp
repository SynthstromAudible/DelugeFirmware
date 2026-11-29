#include "ui/scenes/performance/performance_scene.h"

#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/effects.h"

namespace deluge::ui::scenes::performance {

using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::widgets::core::LedId;
using deluge::ui::widgets::core::LedState;

namespace {

namespace gp = deluge::host::chains::param;
namespace colours = deluge::gui::colours;

/// `PerformanceView`'s song params: each one's shortcut pad and colours.
constexpr std::array<SongParam, 20> kSongParams{{
    {gp::kLpfFrequency, 8, 7, colours::red, colours::red.forTail()},
    {gp::kLpfResonance, 8, 6, colours::red, colours::red.forTail()},
    {gp::kLpfMorph, 8, 4, colours::red, colours::red.forTail()},
    {gp::kHpfFrequency, 9, 7, colours::pastel::orange, colours::pastel::orangeTail},
    {gp::kHpfResonance, 9, 6, colours::pastel::orange, colours::pastel::orangeTail},
    {gp::kHpfMorph, 9, 4, colours::pastel::orange, colours::pastel::orangeTail},
    {gp::kBass, 10, 6, colours::pastel::yellow, colours::pastel::yellow.forTail()},
    {gp::kTreble, 11, 6, colours::pastel::yellow, colours::pastel::yellow.forTail()},
    {gp::kBassFreq, 10, 7, colours::pastel::yellow, colours::pastel::yellow.forTail()},
    {gp::kTrebleFreq, 11, 7, colours::pastel::yellow, colours::pastel::yellow.forTail()},
    {gp::kReverbAmount, 13, 3, colours::pastel::green, colours::pastel::green.forTail()},
    {gp::kDelayFeedback, 14, 3, colours::pastel::blue, colours::pastel::blue.forTail()},
    {gp::kDelayRate, 14, 0, colours::pastel::blue, colours::pastel::blue.forTail()},
    {gp::kModFXRate, 12, 7, colours::pastel::pink, colours::pastel::pinkTail},
    {gp::kModFXDepth, 12, 6, colours::pastel::pink, colours::pastel::pinkTail},
    {gp::kModFXFeedback, 12, 5, colours::pastel::pink, colours::pastel::pinkTail},
    {gp::kModFXOffset, 12, 4, colours::pastel::pink, colours::pastel::pinkTail},
    {gp::kSampleRateReduction, 6, 5, colours::magenta, colours::magenta.forTail()},
    {gp::kBitcrushAmount, 6, 6, colours::magenta, colours::magenta.forTail()},
    {gp::kStutterRate, 5, 7, colours::blue, colours::blue.forTail()},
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

void PerformanceScene::open(std::optional<deluge::project::ClipAddress> /*clip*/, const deluge::project::Song* model) {
	model_ = model;
	state_ = PerformanceState{};
	state_.layout = default_layout();
	state_.saved.layout = state_.layout;
	// The card's layout file, read once; until it arrives the columns are the default's.
	layout_pending_ = ports_ != nullptr && ports_->performance_layouts != nullptr;
	if (layout_pending_) {
		ports_->performance_layouts->request_read();
	}
	// `loadDefaultLayout`: a quantized stutter's column takes one row per stutter length.
	if (ports_ != nullptr && ports_->performance != nullptr) {
		for (size_t x = 0; x < kColumns; x++) {
			ColumnLayout& column = state_.layout[x];
			if (column.param && ports_->performance->quantized_stutter(*column.param)) {
				column.row_values = kQuantizedStutterRowValues;
				state_.saved.layout[x].row_values = kQuantizedStutterRowValues;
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
	poll_layout();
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
	case UiEvent::Kind::Button:
		return button(event, ctx);
	case UiEvent::Kind::Encoder:
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Select && state_.mode == EditingMode::Value
		    && state_.last_press.active) {
			select_turn(event.delta);
			Result r;
			r.handled = true;
			(void)r.actions.push_back(deluge::ui::shell::Action{.kind = deluge::ui::shell::Action::Kind::RepaintAll});
			return r;
		}
		return {};
	default:
		return {};
	}
}

deluge::ui::widgets::grid::GreyoutMask PerformanceScene::greyout_mask() const {
	return state_.mode != EditingMode::Off ? deluge::ui::widgets::grid::GreyoutMask{.cols = 0x03u, .rows = 0}
	                                       : deluge::ui::widgets::grid::GreyoutMask{};
}

} // namespace deluge::ui::scenes::performance
