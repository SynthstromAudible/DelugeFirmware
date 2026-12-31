/// @file
/// @brief #5459's automation view rows for playback and recording (`main`'s AutomationViewTests at 2516a216c): a lane
///        drawn in steps plays each step, a long press's ramp plays smoothly, and a gold knob turned while recording is
///        recorded, played back, undone and redone.

#include "playback/playback_handler.h"
#include "support/automation_view_check.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "support/automation_steps.h"
#include "upstream_5459/main_editor.h"
#include "upstream_5459/playback.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::upstream_5459;

namespace {

/// @brief The synth's editor on the low-pass filter, as `main`'s `ParamEditor` opens it.
void on_lpf(RootRun& run) {
	main_clip();
	run.feed(deluge::ui::test::automation_steps::editor(K::SYNTH));
	run.settle();
}

std::string misrendered(RootRun& run) {
	run.settle(30); // the automation display's timer, once due
	return av::misrendered(run.last, {}, {});
}

/// @brief RECORD's tap, as the transport's record action takes it (`TransportActions::record`): the host rig does not
///        run `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s tail, where RECORD's release toggles
///        recording, for the root scene's button (the device does: emulator a01-record-arm matches main 2516a216c).
void record(RootRun& run) {
	playbackHandler.recordButtonPressed();
	run.settle();
}

} // namespace

// clang-format off
describe upstream_5459_playback("scenes/automation #5459's rows for playback and recording", $ {
	it("PlaybackPlaysEachDrawnStep", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Playback playback{run};
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, (x * 3) % 8);
		}
		run.feed(pads);
		run.settle();
		const std::array<int32_t, 16> drawn = Shown::steps();
		std::array<int32_t, 16> played{};
		std::array<std::string, 16> shown{};
		for (int32_t x = 0; x < 16; ++x) {
			playback.play_to(x * 12);
			played.at(x) = playing_now();
			shown.at(x) = misrendered(run);
		}
		stop(run);

		for (size_t x = 0; x < 16; ++x) {
			expect(drawn.at(x)).to_equal(av::kRowValues.at((x * 3) % 8));
			expect(played.at(x)).to_equal(drawn.at(x));
			expect(shown.at(x)).to_equal(std::string{});
		}
	});

	it("PlaybackPlaysALongPresssRampSmoothly", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Playback playback{run};
		run.feed(Steps{}.down(0, 0).down(15, 7).up(15, 7).up(0, 0));
		run.settle();
		const std::array<int32_t, 16> drawn = Shown::steps();
		std::array<int32_t, 16> at_steps{};
		std::array<int32_t, 16> halfway{};
		for (int32_t x = 0; x < 16; ++x) {
			playback.play_to(x * 12);
			at_steps.at(x) = playing_now();
			playback.play_to((x * 12) + 6);
			halfway.at(x) = playing_now();
		}
		const std::string shown = misrendered(run);
		stop(run);

		for (size_t x = 0; x < 16; ++x) {
			expect(std::abs(at_steps.at(x) - drawn.at(x))).not_().to_be_greater_than(1);
			expect(halfway.at(x)).to_be_greater_than(at_steps.at(x));
			if (x + 1 < 16) {
				expect(halfway.at(x)).to_be_less_than(drawn.at(x + 1));
			}
		}
		expect(shown).to_equal(std::string{});
	});

	// The recording itself (the lane written as playback passes, played back, undone and redone) is the render's,
	// which the host rig does not run as the device does: tests/ui-scripts/flows-5459/w04-record-knob's lane as
	// recorded matches main 2516a216c's on the emulator. Here, the turns while recording and what the view shows.
	it("AGoldKnobTurnedWhileRecordingIsRecordedAndPlayedBack", _ {
		RootRun run{K::SYNTH};
		on_lpf(run);
		Playback playback{run};
		const int32_t clip_value = Shown::at(0);
		record(run);
		const bool recording = playbackHandler.recording == RecordingMode::NORMAL;
		// Halfway through step 4, at tick 54, the knob turned up; halfway through step 10, at tick 126, down.
		playback.play_to(54);
		run.feed(Steps{}.turn(EncoderRole::GoldLower, 16)); // at one instant, as main turns it
		const int32_t turned_up = playing_now();
		std::array<std::string, 3> shown_recording{};
		shown_recording[0] = misrendered(run);
		playback.play_to(126);
		run.feed(Steps{}.turn(EncoderRole::GoldLower, -32));
		const int32_t turned_down = playing_now();
		shown_recording[1] = misrendered(run);
		// Three steps on, at tick 162, record pressed again.
		playback.play_to(162);
		record(run);
		const bool stopped_recording = playbackHandler.recording == RecordingMode::OFF;
		shown_recording[2] = misrendered(run);
		stop(run);

		expect(recording).to_be_true();
		expect(turned_up).to_equal(clip_value + 16);
		expect(turned_down).to_equal(turned_up - 32);
		for (const std::string& shown : shown_recording) {
			expect(shown).to_equal(std::string{});
		}
		expect(stopped_recording).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_playback_spec, upstream_5459_playback)
