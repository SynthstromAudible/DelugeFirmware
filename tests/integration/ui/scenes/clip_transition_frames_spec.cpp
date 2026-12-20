/// @file
/// @brief The clip transitions' ported frames (`deluge.ui.gfx.grid.clip_transition`,
/// `widgets/grid/waveform_collapse.h`)
///        against the live `PadLEDs` renderers, on the inputs the open and the back really set up.
///
/// Each example walks a transition case of the note-edit rig up to the step that starts its animation, feeds it, and
/// then, at every progress, draws the frame with the live renderer and with the port: the port is fed the transition
/// store and the animation's parameters copied out of what the open set up, and the clip's own facts read the way the
/// transitions read them. So the inputs are proved, not just the maths.

#include "board_layout.hpp"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_host/status_pad.h"
#include "gui/waveform/waveform_renderer.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/profile.h"
#include "ui/views/waveform/peaks.h"
#include "ui/widgets/grid/sidebar.h"
#include "ui/widgets/grid/waveform_collapse.h"

#include "base/divide.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "hid/led/pad_leds.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/sample/waveform_scan.h"
#include "model/song/song.h"
#include "util/functions.h"

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/printers/color_printer.h"

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.clip_transition;

using deluge::ui::gfx::Color;
using namespace deluge::ui::gfx::grid;

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace host = deluge::gui::shell_host;
namespace wg = deluge::ui::widgets::grid;
using deluge::ui::shell::ButtonId;

namespace {

using K = ne::SongKind;
using S = ne::Start;
using O = ne::ClipOpensIn;

constexpr std::array<int32_t, 8> kProgresses = {0, 1, 8192, 16384, 32768, 49152, 65535, 65536};

/// @brief A case's steps, as `clip_frames_spec` walks them: the open, its animation run out, then SESSION tapped.
std::vector<diff::Step> case_steps(S start, bool audio) {
	std::vector<diff::Step> s;
	const auto pad = [&](uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
	};
	const auto idle = [&] { s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(600)); };
	switch (start) {
	case S::SESSION_ROWS:
		pad(3, audio ? 7 : 6);
		break;
	case S::SESSION_GRID:
		pad(17, 6);
		pad(audio ? 1 : 0, 7);
		break;
	default:
		pad(4, 0);
		break;
	}
	idle();
	s.push_back(diff::Step::press(ButtonId::Session, true));
	s.push_back(diff::Step::press(ButtonId::Session, false));
	idle();
	return s;
}

/// @brief The steps that start the open's animation and the back's (`clip_frames_spec`'s `triggers`).
struct Triggers {
	size_t open;
	size_t back;
};
Triggers triggers(S start, bool back_on_release) {
	const size_t release = back_on_release ? 1 : 0;
	return start == S::SESSION_GRID ? Triggers{3, 5 + release} : Triggers{1, 3 + release};
}

/// @brief A case walked up to a trigger, then the trigger fed: the animation set up and its first frame drawn.
struct Walk {
	ne::Rig rig{K::SYNTH};
	ne::LiveSide live{rig};

	void fire(const std::vector<diff::Step>& steps, size_t trigger) {
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)live.frame(at);
		for (size_t i = 0; i < trigger; ++i) {
			at += 1;
			live.feed(steps[i], at);
			at += steps[i].wait_ms;
			(void)live.frame(at);
		}
		live.feed(steps[trigger], at + 1);
	}
};

std::string image_text() {
	std::string s;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const Color c = PadLEDs::image[y][x];
			s += std::format("{},{},{} ", c.r, c.g, c.b);
		}
		s += '\n';
	}
	return s;
}

std::string grid_text(const PadGrid& g) {
	std::string s;
	for (uint8_t y = 0; y < kDelugeGrid.rows; ++y) {
		for (uint8_t x = 0; x < kDelugeGrid.cols(); ++x) {
			const Color c = g.at(x, y);
			s += std::format("{},{},{} ", c.r, c.g, c.b);
		}
		s += '\n';
	}
	return s;
}

/// @brief The transition store's rows 0-9, as the port reads them.
MarginedImage store() {
	MarginedImage m;
	for (size_t y = 0; y < kMarginedRows; ++y) {
		for (size_t x = 0; x < kMarginedCols; ++x) {
			m.pads[y][x] = PadLEDs::imageStore[y][x];
			m.occupancy[y][x] = PadLEDs::occupancyMaskStore[y][x];
		}
	}
	return m;
}

/// @brief The collapse's inputs: the rows the open set moving, and the clip's facts as the transitions read them.
ClipCollapse collapse_of(bool keyboard) {
	ClipCollapse c;
	c.rows = PadLEDs::numAnimatedRows;
	for (size_t i = 0; i < c.rows; ++i) {
		c.row_from[i] = PadLEDs::animatedRowGoingFrom[i];
		c.row_to[i] = PadLEDs::animatedRowGoingTo[i];
	}
	c.expanding = isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING);
	Clip& clip = *getCurrentClip();
	c.mute_colour = wg::status_colour(host::status_pad_of(clip, true), host::status_colours());
	const int32_t row = c.row_to[0];
	if (keyboard && row >= 0 && row < kDisplayHeight) {
		c.keyboard_section_colour = deluge::ui::scenes::session::session_scene().transition_pads().at(
		    kDisplayWidth + 1, static_cast<uint8_t>(row));
	}
	const deluge::ui::scenes::timeline::TimelineState timeline = host::song_clip_timeline();
	c.grey_start = timeline.square_from_pos(clip.loopLength() - 1) + 1;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		if (!timeline.square_defined(x)) {
			c.undefined_cols |= 1u << x;
		}
	}
	return c;
}

/// @brief The audio clip's waveform as the transitions read it.
wg::WaveformTransition waveform_of(AudioClip& clip) {
	namespace wv = deluge::ui::views::waveform;
	wg::WaveformTransition w;
	auto* sample = static_cast<Sample*>(clip.sampleHolder.audioFile);
	const auto& view = currentSong->persistentView;
	int64_t scroll = 0;
	int64_t zoom = 0;
	clip.getScrollAndZoomInSamples(view.xScroll[NAVIGATION_CLIP], view.xZoom[NAVIGATION_CLIP], &scroll, &zoom);
	const wv::PeakRead read = deluge::sample::waveform_columns(
	    *sample, clip.recorder != nullptr ? std::optional<uint64_t>{clip.recorder->numSamplesCaptured} : std::nullopt,
	    {.scroll = scroll, .zoom = zoom});
	const int32_t max_peak = sample->getMaxPeakFromZero();
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		const std::optional<wv::Peak> peak = read.column(x).peak();
		if (!peak) {
			continue;
		}
		const wv::Bar bar = wv::bar_of(*peak, sample->getFoundValueCentrePoint(), sample->getValueSpan());
		w.columns[x] = {.min24 = bar.bottom,
		                .max24 = bar.top,
		                .brightness = wv::single_row_brightness(*peak, max_peak),
		                .valid = true};
	}
	w.colour = clip.getColour();
	w.reversed = clip.sampleControls.isCurrentlyReversed();
	w.to_row = waveformRenderer.collapseAnimationToWhichRow;
	w.grey_start =
	    divide_round_negative(clip.loopLength() - view.xScroll[NAVIGATION_CLIP] - 1, view.xZoom[NAVIGATION_CLIP]) + 1;
	return w;
}

/// @brief Which animation the fed trigger started, by the mode it left.
enum class Animation : uint8_t { CLIP_COLLAPSE, EXPLODE, AUDIO_COLLAPSE, NONE };
Animation animation_now() {
	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING) || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING)) {
		return Animation::CLIP_COLLAPSE;
	}
	if (isUIModeActive(UI_MODE_EXPLODE_ANIMATION) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return Animation::EXPLODE;
	}
	if (isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING) || isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING)) {
		return Animation::AUDIO_COLLAPSE;
	}
	return Animation::NONE;
}

} // namespace

// clang-format off
describe clip_transition_frames("the clip transitions' ported frames against the live PadLEDs renderers", $ {
	const auto compare = [](auto& self, const std::string& name, bool keyboard) {
		const Animation a = animation_now();
		expect(static_cast<int>(a)).not_().to_equal(static_cast<int>(Animation::NONE), name + " animates");
		const MarginedImage from = store();
		for (const int32_t p : kProgresses) {
			PadGrid port{kDelugeGrid};
			const std::string at = std::format("{} at {}", name, p);
			switch (a) {
			case Animation::CLIP_COLLAPSE: {
				const ClipCollapse c = collapse_of(keyboard);
				PadLEDs::renderInstrumentClipCollapseAnimation(0, kDisplayWidth + kSideBarWidth, p);
				clip_collapse(from, c, p, port);
				break;
			}
			case Animation::EXPLODE: {
				Clip& clip = *getCurrentClip();
				if (clip.type == ClipType::INSTRUMENT || clip.onAutomationClipView) {
					PadLEDs::renderExplodeAnimation(p, false);
					explode_margined(from, p, PadLEDs::explodeAnimationXStartBig, PadLEDs::explodeAnimationXWidthBig,
					                 PadLEDs::explodeAnimationYOriginBig, port);
				}
				else {
					PadLEDs::renderAudioClipExplodeAnimation(p, false);
					const int32_t width = wg::waveform_explode_width(p, PadLEDs::explodeAnimationXWidthBig);
					const auto ratio = static_cast<int32_t>(deluge::base::trunc_div(int64_t{16 << 16} << 16, width));
					wg::waveform_explode(waveform_of(static_cast<AudioClip&>(clip)), p, PadLEDs::explodeAnimationXStartBig,
					                     ratio, port);
				}
				break;
			}
			case Animation::AUDIO_COLLAPSE:
				PadLEDs::renderAudioClipCollapseAnimation(p);
				wg::waveform_collapse(waveform_of(*getCurrentAudioClip()), p, port);
				break;
			case Animation::NONE:
				return;
			}
			expect(grid_text(port)).to_equal(image_text(), at);
		}
	};

	it("draws each instrument clip's expand, collapse, explode and implode as the live renderers do", _ {
		Walk w;
		for (const K k : {K::SYNTH, K::KIT, K::MIDI}) {
			for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD}) {
				for (const S start : {S::SESSION_ROWS, S::SESSION_GRID, S::ARRANGER}) {
					const std::string name = std::format("{} {} {}", static_cast<int>(start), static_cast<int>(k),
					                                     static_cast<int>(o));
					w.rig.kind = k;
					w.rig.start = start;
					w.rig.opens_in = o;
					w.rig.playing = false;
					const std::vector<diff::Step> steps = case_steps(start, false);
					const Triggers t = triggers(start, o == O::INSTRUMENT_CLIP);
					w.fire(steps, t.open);
					compare(self, name + " open", o == O::KEYBOARD);
					currentUIMode = UI_MODE_NONE;
					w.fire(steps, t.back);
					compare(self, name + " back", o == O::KEYBOARD);
					currentUIMode = UI_MODE_NONE;
				}
			}
		}
	});

	it("draws the audio clip's waveform collapse and explode as the live renderers do", _ {
		Walk w;
		for (const S start : {S::SESSION_ROWS, S::SESSION_GRID, S::ARRANGER_AUDIO}) {
			const std::string name = std::format("audio {}", static_cast<int>(start));
			w.rig.kind = K::SYNTH;
			w.rig.start = start;
			w.rig.opens_in = O::INSTRUMENT_CLIP;
			w.rig.playing = false;
			const std::vector<diff::Step> steps = case_steps(start, true);
			const Triggers t = triggers(start, true);
			w.fire(steps, t.open);
			compare(self, name + " open", false);
			currentUIMode = UI_MODE_NONE;
			w.fire(steps, t.back);
			compare(self, name + " back", false);
			currentUIMode = UI_MODE_NONE;
		}
	});
});
// clang-format on

DELUGE_SPEC(clip_transition_frames_spec, clip_transition_frames)
