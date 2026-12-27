/// @file
/// @brief #5459's automation view row for automation drawn in the editor surviving the clip view and a save (`main`'s
///        AutomationViewTests at 2516a216c): CLIP goes to the clip view and back to the editor on the same param, and a
///        save and a load keep the lane and the clip's chosen param.

#include "gui/views/automation_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "ports/view.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "storage/document_format.h"
#include "support/automation_view_check.h"
#include "support/song_load.h"
#include "ui/scenes/root_kinds.h"

#include <array>
#include <cstdint>
#include <string>

#include "ports/automation_facts.h"
#include "support/current_song.h"
#include <array>
#include <string>

#include "support/automation_steps.h"
#include "upstream_5459/main_editor.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::upstream_5459;
namespace spec = deluge::ui::scenes::spec;

namespace {

/// @brief The low-pass filter's target.
project::ParamTarget lpf_target() {
	return *mp::kSoundParamShortcuts[kLpfX][kLpfY];
}

/// @brief The low-pass filter at each step's start on the current clip.
std::array<int32_t, 16> lpf_steps() {
	std::array<int32_t, 16> out{};
	const project::ParamAddress lpf = lane_of(lpf_target());
	for (int32_t x = 0; x < 16; ++x) {
		out.at(x) = deluge::ports::automation_facts().knob_at(lpf, x * 12).value_or(-999) + 64;
	}
	return out;
}

} // namespace

// clang-format off
describe upstream_5459_save_reopen("scenes/automation #5459's row for automation through the clip view and a save", $ {
	it("AutomationDrawnInTheViewSurvivesTheClipViewAndASave", _ {
		RootRun run{K::SYNTH};
		main_clip();
		run.feed(Steps{}.tap(ButtonId::Clip));
		run.settle(1000);
		run.feed(Steps{}.tap(ButtonId::Clip));
		run.settle(1000);
		const bool opened_overview = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation) && on_overview();
		run.feed(deluge::ui::test::automation_steps::editor(K::SYNTH));
		run.feed(Steps{}.down(0, 1).down(15, 6).up(15, 6).up(0, 1));
		run.feed(Steps{}.pad(4, 7));
		run.settle();
		const std::array<int32_t, 16> drawn = lpf_steps();
		const std::string drawn_shown = av::misrendered(run.last, {}, {});

		run.feed(Steps{}.tap(ButtonId::Clip));
		run.settle(1000);
		const bool in_clip_view = !deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation);
		run.feed(Steps{}.tap(ButtonId::Clip));
		run.settle(1000);
		const bool back_in_editor = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation) && in_param_editor();
		const std::string back_on = text_of(selected());
		const std::array<int32_t, 16> returned = lpf_steps();
		run.settle();
		const std::string returned_shown = av::misrendered(run.last, {}, {});

		// Saved and loaded: the loaded song's clip keeps the lane and its chosen param (next's rig cannot swap the
		// loaded song in under the running view, so the lane is read on the loaded song, the view's own reopening
		// already checked above through the clip view).
		Song* const original = currentSong;
		Clip* const clip = getCurrentClip();
		const std::string json = spec::saved_json(*original);
		Song* const loaded = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		std::string reopened_on = "no song";
		std::array<int32_t, 16> reloaded{};
		std::string saved_again;
		if (loaded != nullptr) {
			SoundInstrument* const synth = spec::first_synth(*loaded);
			Clip* const loaded_clip = synth != nullptr ? synth->getActiveClip() : nullptr;
			if (loaded_clip != nullptr) {
				deluge::test::make_current(loaded);
				loaded->setCurrentClip(loaded_clip);
				reopened_on = text_of(selected());
				reloaded = lpf_steps();
				saved_again = spec::saved_json(*loaded);
			}
		}
		deluge::test::make_current(original);
		original->setCurrentClip(clip);

		expect(opened_overview).to_be_true();
		expect(drawn[0]).to_be_less_than(drawn[15]);
		expect(drawn[4]).to_equal(128);
		expect(drawn_shown).to_equal(std::string{});
		expect(in_clip_view).to_be_true();
		expect(back_in_editor).to_be_true();
		expect(back_on).to_equal(text_of(lpf_target()));
		expect(returned).to_equal(drawn);
		expect(returned_shown).to_equal(std::string{});
		expect(reopened_on).to_equal(text_of(lpf_target()));
		expect(reloaded).to_equal(drawn);
		expect(saved_again).to_equal(json);
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_save_reopen_spec, upstream_5459_save_reopen)
