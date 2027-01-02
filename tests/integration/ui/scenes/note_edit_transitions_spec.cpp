/// @file
/// @brief The live automation view hosting an audio clip opened from the grid: the explode out of its pads.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "support/note_edit_rig.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/scene_steps.h"
#include "ui/scenes/services/clip_transition.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

using deluge::ui::gfx::Color;

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief What a case covers.
enum class Group : uint8_t {
	NOTE_EDITOR,      ///< the menu's note editor over the clip view (`n01-note-edit-note`)
	ROW_EDITOR,       ///< the menu's note-row editor (`n01-note-edit-row`)
	ENTRY,            ///< the velocity-editor entry and CLIP (`n01-note-edit-entry`)
	HOLDS,            ///< pads held across a root switch (`n01-note-edit-holds`)
	EDIT_PADS,        ///< the press buffer
	AUDITIONS,        ///< the audition state, the selected row and its blink
	ROW_EDITS,        ///< the held-audition row edits
	AUTOMATION_NOTES, ///< the automation view's note editor
	TRANSITIONS,      ///< into and out of each clip kind
	QN,               ///< a fixed quirk's driver case
	WALK,             ///< a seeded walk over all of it
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<script::Step> s;
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(script::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(script::Step::pad(x, y, false));
		return *this;
	}
};

/// @brief The song's audio clip opening in the automation view.
void audio_on_automation() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
		}
	}
}

} // namespace

// clang-format off
describe note_edit_transitions("scenes/note editing: the live clip and automation views' transitions", $ {

	// The explode is the destination's: the automation view's pads gathered into the clip's grid square, not the
	// one-square waveform explode an audio clip opened in its own view plays.
	it("explodes an audio clip opened on the automation view from the grid out of the automation view's pads", _ {
		// The main pads, top row first, every pad dark but one.
		const auto one_lit = [](int32_t lit_x, int32_t lit_y, std::string_view colour) {
			std::string out;
			for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
				for (int32_t x = 0; x < kDisplayWidth; ++x) {
					out += std::format("{}{}", x == 0 ? "" : " ", x == lit_x && y == lit_y ? colour : "000000");
				}
				out += '\n';
			}
			return out;
		};
		ne::Rig rig{ne::SongKind::SYNTH};
		ne::AppSide live{rig};
		rig.start = ne::Start::SESSION_GRID;
		rig.prepare = audio_on_automation;
		live.enter();
		const std::vector<script::Step> steps = Steps{}.pad(17, 6).pad(1, 7).s;
		uint32_t at = script::kFirstFrameMs;
		for (const script::Step& step : steps) {
			at += 1;
			live.feed(step, at);
		}
		using Kind = deluge::ui::scenes::services::ClipTransitionSpec::Kind;
		expect(deluge::ui::scenes::services::clip_transition().spec().kind).to_equal(Kind::Explode);
		// The explode's first frame: the automation view's pads gathered into the clip's square.
		const script::Frame first = live.frame(at);
		std::string shown;
		for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				const script::Frame::Rgb& c = first.pads[y][x];
				shown += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", c.r, c.g, c.b);
			}
			shown += '\n';
		}
		expect(shown).to_equal(one_lit(1, 7, "070707"));
	});

});
// clang-format on

DELUGE_SPEC(note_edit_transitions_spec, note_edit_transitions)
