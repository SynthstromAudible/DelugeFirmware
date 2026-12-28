/// @file
/// @brief #5459's automation view rows for automation entered on the grid during playback (`main`'s
///        AutomationViewTests at 2516a216c): eighteen lanes, each with interpolation on and off, walked as `main`'s
///        `enterAutomationDuringPlayback` walks them: a pad in each step as playback reaches it, the lane rotated a
///        step, the clip shortened a step, the grid zoomed in and a pad pressed, scrolled a page and two pressed, and a
///        ramp entered with a long press, the steps and what the grid, the rings and the screen show checked after
///        each.

#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "support/automation_view_check.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "upstream_5459/main_editor.h"
#include "upstream_5459/playback.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;

using namespace deluge::ui::test::upstream_5459;

namespace {

/// @brief The values a lane's rows enter: a route's run from -128 to 128 (ARoutesPadsRunFromMinusFiftyToFifty), and the
///        top row of a MIDI CC, or of an expression's Y or Z on any clip, enters 127 (`main`'s `rowValue`).
enum class Rows : uint8_t { Plain, To127, Route };

/// @brief A lane of the grid: the rig's song, how its editor is opened on the lane, and what the screen names it.
struct Lane {
	K kind;
	std::string (*open)(RootRun& run); ///< what opening it found wrong, empty if nothing
	const char* name;
	Rows rows;
};

int32_t row_value(const Lane& lane, int32_t y) {
	if (lane.rows == Rows::Route) {
		return av::kCableRowValues.at(y);
	}
	return lane.rows == Rows::To127 && y == 7 ? 127 : av::kRowValues.at(y);
}

/// @brief The low-pass filter's shortcut on the overview: the owner's own filter (a synth's, a kit's with affect entire
///        on, an audio clip's, or in the arrangement the song's).
std::string open_filter(RootRun& run) {
	run.feed(Steps{}.pad(kLpfX, kLpfY));
	run.settle();
	return {};
}

/// @brief @p target chosen from outside the view, as the menu chooses it.
template <project::ParamTarget (*Target)()>
std::string open_chosen(RootRun& run) {
	choose(Target());
	run.settle();
	return {};
}

project::ParamTarget expression(uint32_t dimension) {
	return {.space = project::ParamSpace::EXPRESSION, .id = deluge::plugin::ParamId{dimension}};
}
project::ParamTarget pitch_bend() {
	return expression(0);
}
project::ParamTarget timbre() {
	return expression(1);
}
project::ParamTarget pressure() {
	return expression(2);
}
project::ParamTarget midi_pitch_bend() {
	return project::midi_cc_param(CC_NUMBER_PITCH_BEND).target;
}
project::ParamTarget midi_timbre() {
	return project::midi_cc_param(CC_NUMBER_Y_AXIS).target;
}
project::ParamTarget midi_pressure() {
	return project::midi_cc_param(CC_NUMBER_AFTERTOUCH).target;
}
project::ParamTarget cable(PatchSource source, deluge::plugin::ParamId destination) {
	return project::engine_target(deluge::instruments::classic::cable_depth_id(source, destination)->value);
}
/// @brief The route from velocity to volume, which a sample drum has from the start (`main`'s `velocityToVolume`).
project::ParamTarget velocity_to_volume() {
	return cable(PatchSource::Velocity, ip::kVolume);
}
/// @brief The second envelope controlling the depth of the first global LFO's route to pan (`envelopeToLfoToPan`).
project::ParamTarget envelope_to_lfo_to_pan() {
	return cable(PatchSource::Envelope1, deluge::plugin::ParamId{lfo_to_pan().id});
}
/// @brief The first global LFO controlling the depth of velocity's route to volume (`lfoToVelocityToVolume`).
project::ParamTarget lfo_to_velocity_to_volume() {
	return cable(PatchSource::LfoGlobal1, deluge::plugin::ParamId{velocity_to_volume().id});
}

std::string open_cc74(RootRun& run) {
	run.feed(Steps{}.pad(kCc74X, kCc74Y));
	run.settle();
	return {};
}

/// @brief The first global LFO's route to pan given depth, as a user would: chosen with playback stopped and its gold
///        knob turned up (`main`'s `turnUpLfoToPan`), then the depth route chosen.
std::string open_depth_route(RootRun& run) {
	choose(lfo_to_pan());
	run.settle();
	run.feed(turns(EncoderRole::GoldLower, 32));
	run.settle();
	std::string found;
	if (Shown::automated() || Shown::at(0) <= 0) {
		found = std::format("lfo1 -> Pan turned up: automated {}, at 0 {}; ", Shown::automated(), Shown::at(0));
	}
	choose(envelope_to_lfo_to_pan());
	run.settle();
	return found;
}

constexpr Lane kSynthFilter{K::SYNTH, open_filter, "LPF frequency", Rows::Plain};
constexpr Lane kMidiCc74{K::MIDI, open_cc74, "CC 74", Rows::To127};
constexpr Lane kSynthPitchBend{K::SYNTH, open_chosen<pitch_bend>, "Pitch bend", Rows::Plain};
constexpr Lane kSynthTimbre{K::SYNTH, open_chosen<timbre>, "Mod wheel", Rows::To127};
constexpr Lane kSynthPressure{K::SYNTH, open_chosen<pressure>, "Channel pressure", Rows::To127};
constexpr Lane kMidiPitchBend{K::MIDI, open_chosen<midi_pitch_bend>, "Pitch bend", Rows::To127};
constexpr Lane kMidiTimbre{K::MIDI, open_chosen<midi_timbre>, "Mod wheel", Rows::To127};
constexpr Lane kMidiPressure{K::MIDI, open_chosen<midi_pressure>, "Channel pressure", Rows::To127};
constexpr Lane kCvPitchBend{K::CV, open_chosen<pitch_bend>, "Pitch bend", Rows::Plain};
constexpr Lane kCvTimbre{K::CV, open_chosen<timbre>, "Mod wheel", Rows::To127};
constexpr Lane kCvPressure{K::CV, open_chosen<pressure>, "Channel pressure", Rows::To127};
constexpr Lane kSynthRoute{K::SYNTH, open_chosen<lfo_to_pan>, "lfo1 -> Pan", Rows::Route};
constexpr Lane kKitRowRoute{K::KIT, open_chosen<velocity_to_volume>, "velo -> Level", Rows::Route};
constexpr Lane kSynthDepthRoute{K::SYNTH, open_depth_route, "env2 -> lfo1 -> Pan", Rows::Route};
constexpr Lane kKitRowDepthRoute{K::KIT, open_chosen<lfo_to_velocity_to_volume>, "lfo1 -> velo -> Level", Rows::Route};
constexpr Lane kSongFilter{K::ARRANGEMENT, open_filter, "LPF frequency", Rows::Plain};
constexpr Lane kAudioFilter{K::AUDIO, open_filter, "LPF frequency", Rows::Plain};
constexpr Lane kKitFilter{K::KIT_AFFECT_ENTIRE, open_filter, "LPF frequency", Rows::Plain};

/// @brief The row pressed in each step as playback reaches it: every row, each step a different one from the last.
constexpr std::array<uint8_t, 16> kEntryRows{0, 3, 6, 1, 4, 7, 2, 5, 0, 3, 6, 1, 4, 7, 2, 5};

/// @brief The walk's findings, each a line naming where and what; empty when the walk found nothing wrong.
class Walk {
public:
	Walk(RootRun& run, const Lane& lane, bool interpolate)
	    : run_(run), lane_(lane), interpolate_(interpolate), playback_(run),
	      navigation_(lane.kind == K::ARRANGEMENT ? NAVIGATION_ARRANGEMENT : NAVIGATION_CLIP) {}

	std::string run() {
		if (lane_.kind == K::ARRANGEMENT) {
			main_arrangement();
		}
		else {
			main_clip();
		}
		found_ += lane_.open(run_);
		if (!in_param_editor()) {
			return "no param editor; ";
		}
		if (RootRun::scene().interpolation() != interpolate_) {
			run_.feed(interpolation_toggle());
		}
		equal("interpolation", RootRun::scene().interpolation(), interpolate_);
		playback_.play_ticks(0);
		equal("playing", playbackHandler.isEitherClockActive(), true);
		equal("playing the arrangement", currentPlaybackMode == &arrangement, lane_.kind == K::ARRANGEMENT);

		const Steps entered = enter_each_step();
		const Steps rotated = rotate_a_step(entered);
		if (lane_.kind != K::ARRANGEMENT) {
			shorten_a_step(rotated);
		}
		zoom_in_and_edit(rotated);
		scroll_and_edit(rotated);
		enter_a_ramp();
		stop(run_);
		return found_;
	}

private:
	using Steps = std::array<int32_t, 16>;

	void equal(const std::string& where, int64_t got, int64_t expected) {
		if (got != expected) {
			found_ += std::format("{}: {} not {}; ", where, got, expected);
		}
	}

	/// @brief @p wrong without the pads of a column drawn whole in white: the arrangement editor's play cursor, a tick
	///        square the device lays over the pads, which `main`'s pad image never holds.
	[[nodiscard]] std::string without_play_cursor(std::string wrong) const {
		for (int32_t x = 0; x < 16; ++x) {
			const bool cursor = std::ranges::all_of(
			    run_.last.pads, [&](const auto& row) { return av::look_of(row.at(x)) == av::PadLook::White; });
			if (!cursor) {
				continue;
			}
			for (int32_t y = 0; y < 8; ++y) {
				const std::string pad = std::format("pad ({}, {}); ", x, y);
				if (const size_t at = wrong.find(pad); at != std::string::npos) {
					wrong.erase(at, pad.size());
				}
			}
		}
		return wrong;
	}

	/// @brief Each step 12 ticks wide at the value expected at its start; without interpolation held to its end, and
	///        with it, its middle between its value and the next step's (`main`'s `checkSteps`).
	void check_steps(const Steps& expected, int32_t length, const char* when) {
		for (int32_t x = 0; x < 16 && x * 12 < length; ++x) {
			const std::string where = std::format("{}, step {}", when, x);
			equal(where, Shown::at(x * 12), expected.at(x));
			if (!interpolate_) {
				equal(where + " end", Shown::at((x * 12) + 11), expected.at(x));
			}
			else if ((x + 1) * 12 < length) {
				const int32_t middle = Shown::at((x * 12) + 6);
				if (middle < std::min(expected.at(x), expected.at(x + 1))
				    || middle > std::max(expected.at(x), expected.at(x + 1))) {
					found_ += std::format("{} middle: {} not between; ", where, middle);
				}
			}
		}
	}

	/// @brief What the grid, the rings and the screen show a tick on, the screen naming the lane (`checkShown`).
	///        `main`'s row redraws the screen by calling `displayAutomation()` itself; the device redraws it when the
	///        automation playing changes the param (`View::notifyParamAutomationOccurred`'s timer), so the walk plays
	///        on a tick at a time until the value playing changes, a step and a half at most.
	void check_shown(const char* when, const std::vector<int32_t>& shown = {}) {
		if (shown.empty()) {
			const int32_t before = playing_now();
			for (int32_t tick = 0; tick < 18; ++tick) {
				playback_.play_ticks(1);
				if (playing_now() != before) {
					break;
				}
			}
		}
		run_.settle(30); // the automation display's timer, once due
		const std::string wrong =
		    without_play_cursor(av::misrendered(run_.last, shown, {})) + av::name_misrendered(lane_.name);
		if (!wrong.empty()) {
			found_ += std::format("{}: {}", when, wrong);
		}
	}

	Steps enter_each_step() {
		Steps entered{};
		for (uint8_t x = 0; x < 16; ++x) {
			if (x > 0) {
				playback_.play_ticks(12);
			}
			run_.feed(Steps2{}.pad(x, kEntryRows.at(x)));
			entered.at(x) = row_value(lane_, kEntryRows.at(x));
		}
		run_.settle();
		equal("entered, automated", Shown::automated(), true);
		check_steps(entered, 192, "entered");
		check_shown("entered");
		return entered;
	}

	Steps rotate_a_step(const Steps& entered) {
		run_.feed(shift_lane(1));
		run_.settle();
		Steps rotated{};
		for (int32_t x = 0; x < 16; ++x) {
			rotated.at(x) = entered.at((x + 15) % 16);
		}
		check_steps(rotated, 192, "rotated");
		check_shown("rotated");
		return rotated;
	}

	void shorten_a_step(const Steps& rotated) {
		run_.feed(Steps2{}.hold(ButtonId::Shift).turn(EncoderRole::Horizontal, -1).release(ButtonId::Shift));
		run_.settle(1000);
		equal("shortened, length", getCurrentClip()->loopLength(), 180);
		check_steps(rotated, getCurrentClip()->loopLength(), "shortened");
		check_shown("shortened");
	}

	void zoom_in_and_edit(const Steps& rotated) {
		run_.feed(Steps2{}.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::XEnc));
		run_.settle(1000);
		equal("zoomed in, zoom", currentSong->persistentView.xZoom[navigation_], 6);
		run_.feed(Steps2{}.pad(3, 7));
		run_.settle();
		equal("zoomed in, 18", Shown::at(18), row_value(lane_, 7));
		equal("zoomed in, 12", Shown::at(12), rotated.at(1));
		if (!interpolate_) {
			equal("zoomed in, 23", Shown::at(23), row_value(lane_, 7));
		}
		equal("zoomed in, 24", Shown::at(24), rotated.at(2));
		check_shown("zoomed in");
	}

	void scroll_and_edit(const Steps& rotated) {
		run_.feed(Steps2{}.turn(EncoderRole::Horizontal, 1));
		run_.settle(1000);
		equal("scrolled, scroll", currentSong->persistentView.xScroll[navigation_], 96);
		run_.feed(Steps2{}.pad(2, 1).pad(9, 6));
		run_.settle();
		equal("scrolled, 108", Shown::at(108), row_value(lane_, 1));
		equal("scrolled, 150", Shown::at(150), row_value(lane_, 6));
		equal("scrolled, 96", Shown::at(96), rotated.at(8));
		equal("scrolled, 120", Shown::at(120), rotated.at(10));
		check_shown("scrolled");
	}

	/// @brief A long press from the page's fifth pad, at tick 120, to its twelfth, ending at tick 167 (`enterARamp`).
	void enter_a_ramp() {
		run_.feed(Steps2{}.down(4, 0).down(11, 7));
		check_shown("ramp held", {4, 11});
		run_.feed(Steps2{}.up(11, 7).up(4, 0));
		run_.settle();
		equal("ramp, 120", Shown::at(120), row_value(lane_, 0));
		equal("ramp, 165", Shown::at(165), row_value(lane_, 7));
		if (!interpolate_) {
			equal("ramp, 122", Shown::at(122), row_value(lane_, 0));
		}
		for (int32_t pad = 5; pad <= 11; ++pad) {
			const int32_t start = 96 + (pad * 6);
			if (Shown::at(start) <= Shown::at(start - 6)) {
				found_ += std::format("ramp, pad {}: {} not above {}; ", pad, Shown::at(start), Shown::at(start - 6));
			}
			if (interpolate_ && Shown::at(start + 3) <= Shown::at(start)) {
				found_ +=
				    std::format("ramp, pad {} middle: {} not above {}; ", pad, Shown::at(start + 3), Shown::at(start));
			}
			else if (!interpolate_ && pad < 11) {
				equal(std::format("ramp, pad {} held", pad), Shown::at(start + 3), Shown::at(start));
			}
		}
		check_shown("ramp");
	}

	using Steps2 = deluge::ui::test::automation_steps::Steps;

	RootRun& run_;
	const Lane& lane_;
	bool interpolate_;
	Playback playback_;
	int navigation_;
	std::string found_;
};

/// @brief `main`'s `enterAutomationDuringPlayback` on @p lane: what the walk found wrong, empty if nothing.
std::string entered_during_playback(const Lane& lane, bool interpolate) {
	RootRun run{lane.kind, false, lane.kind == K::ARRANGEMENT ? arrangement_of_192 : nullptr};
	return Walk{run, lane, interpolate}.run();
}

} // namespace

// clang-format off
describe upstream_5459_entering("scenes/automation #5459's rows for automation entered during playback", $ {
	it("ASynthsFilterEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthFilter, true)).to_equal(std::string{});
	});

	it("ASynthsFilterEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthFilter, false)).to_equal(std::string{});
	});

	it("AMidiClipsCCEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kMidiCc74, true)).to_equal(std::string{});
	});

	it("AMidiClipsCCEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kMidiCc74, false)).to_equal(std::string{});
	});

	it("ASynthsPitchBendEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthPitchBend, true)).to_equal(std::string{});
	});

	it("ASynthsPitchBendEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthPitchBend, false)).to_equal(std::string{});
	});

	it("ASynthsTimbreEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthTimbre, true)).to_equal(std::string{});
	});

	it("ASynthsTimbreEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthTimbre, false)).to_equal(std::string{});
	});

	it("ASynthsPressureEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthPressure, true)).to_equal(std::string{});
	});

	it("ASynthsPressureEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthPressure, false)).to_equal(std::string{});
	});

	it("AMidiClipsPitchBendEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kMidiPitchBend, true)).to_equal(std::string{});
	});

	it("AMidiClipsPitchBendEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kMidiPitchBend, false)).to_equal(std::string{});
	});

	it("AMidiClipsTimbreEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kMidiTimbre, true)).to_equal(std::string{});
	});

	it("AMidiClipsTimbreEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kMidiTimbre, false)).to_equal(std::string{});
	});

	it("AMidiClipsPressureEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kMidiPressure, true)).to_equal(std::string{});
	});

	it("AMidiClipsPressureEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kMidiPressure, false)).to_equal(std::string{});
	});

	it("ACvClipsPitchBendEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kCvPitchBend, true)).to_equal(std::string{});
	});

	it("ACvClipsPitchBendEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kCvPitchBend, false)).to_equal(std::string{});
	});

	it("ACvClipsTimbreEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kCvTimbre, true)).to_equal(std::string{});
	});

	it("ACvClipsTimbreEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kCvTimbre, false)).to_equal(std::string{});
	});

	it("ACvClipsPressureEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kCvPressure, true)).to_equal(std::string{});
	});

	it("ACvClipsPressureEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kCvPressure, false)).to_equal(std::string{});
	});

	it("ASynthsRouteEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthRoute, true)).to_equal(std::string{});
	});

	it("ASynthsRouteEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthRoute, false)).to_equal(std::string{});
	});

	it("AKitRowsRouteEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kKitRowRoute, true)).to_equal(std::string{});
	});

	it("AKitRowsRouteEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kKitRowRoute, false)).to_equal(std::string{});
	});

	it("ASynthsDepthRouteEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kSynthDepthRoute, true)).to_equal(std::string{});
	});

	it("ASynthsDepthRouteEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kSynthDepthRoute, false)).to_equal(std::string{});
	});

	it("AKitRowsDepthRouteEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kKitRowDepthRoute, true)).to_equal(std::string{});
	});

	it("AKitRowsDepthRouteEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kKitRowDepthRoute, false)).to_equal(std::string{});
	});

	it("TheSongsFilterEnteredAsTheArrangementPlaysWithInterpolation", _ {
		expect(entered_during_playback(kSongFilter, true)).to_equal(std::string{});
	});

	it("TheSongsFilterEnteredAsTheArrangementPlaysWithoutInterpolation", _ {
		expect(entered_during_playback(kSongFilter, false)).to_equal(std::string{});
	});

	it("AnAudioClipsFilterEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kAudioFilter, true)).to_equal(std::string{});
	});

	it("AnAudioClipsFilterEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kAudioFilter, false)).to_equal(std::string{});
	});

	it("AKitsFilterEnteredDuringPlaybackWithInterpolation", _ {
		expect(entered_during_playback(kKitFilter, true)).to_equal(std::string{});
	});

	it("AKitsFilterEnteredDuringPlaybackWithoutInterpolation", _ {
		expect(entered_during_playback(kKitFilter, false)).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_entering_spec, upstream_5459_entering)
