/// @file
/// @brief The automation view on a sound's two shortcut cables, vibrato (LFO 1 onto pitch) and sidechain volume, while
///        neither cable exists.
///
/// `main` makes a cable the moment the view looks at it (its lane lookup creates). Ours makes one only for an edit,
/// through the mod matrix, so the view has to show, select and draw a missing shortcut cable as an unautomated lane at
/// zero itself: the overview offers both shortcuts, the editor draws the lane, and nothing but an edit adds the cable.
///
/// Runs over the automation view's scene and a fresh synth (`spec::make_synth_song`), whose default patching has
/// neither cable.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable_set.h"
#include "ports/automation_view.h"
#include "support/held_gestures.h"
#include "ui/scenes/automation/automation_scene.h"

#include "support/printers/color_printer.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "unit/ui/widgets/support/frames.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.instruments.classic.patch;

using deluge::ui::gfx::Color;

namespace params = deluge::modulation::params;
namespace spec = deluge::ui::scenes::spec;
namespace colors = deluge::ui::gfx::colors;
using deluge::instruments::classic::patch::CableTarget;

namespace {

using Image = Color[kDisplayHeight][kDisplayWidth + kSideBarWidth];

/// A colour no automation-view render produces, so a cell left holding it was not drawn.
constexpr Color kUndrawn{1, 2, 3};

/// The vibrato shortcut's cable, in the view's numbering: its descriptor word.
constexpr int32_t kVibratoCable =
    static_cast<int32_t>(CableTarget::depth_of(params::LOCAL_PITCH_ADJUST, PatchSource::LfoGlobal1).word);

bool cable_exists(InstrumentClip* clip, PatchSource source, uint8_t param) {
	PatchCableSet* set = clip->paramManager.getPatchCableSetAllowJibberish();
	return set != nullptr && set->getPatchCableIndex(source, CableTarget::param(param)) != 255;
}

bool vibrato_exists(InstrumentClip* clip) {
	return cable_exists(clip, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
}

bool sidechain_volume_exists(InstrumentClip* clip) {
	return cable_exists(clip, PatchSource::Sidechain, params::GLOBAL_VOLUME_POST_REVERB_SEND);
}

/// Render the scene's main pads into @p image, every cell first set to `kUndrawn`.
void render(Image& image) {
	deluge::ui::test::GridRig g;
	for (uint8_t y = 0; y < kDisplayHeight; y++) {
		for (uint8_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			g.grid.at(x, y) = kUndrawn;
		}
	}
	g.begin_tick(0);
	deluge::ui::scenes::automation::automation_scene().render_grid(g.frame);
	for (uint8_t y = 0; y < kDisplayHeight; y++) {
		for (uint8_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			image[y][x] = g.grid.at(x, y);
		}
	}
}

/// The automation view on @p clip's overview, nothing selected.
void on_overview(InstrumentClip* clip) {
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
	clip->selectedParam.reset();
	// The view's scene opened on the clip, as the view opens it when it is the root.
	deluge::ui::scenes::automation::automation_scene().open(deluge::edits::clipAddressFor(*clip),
	                                                        &currentSong->project);
	deluge::ui::scenes::spec::stage({});
}

/// The automation view on @p clip's vibrato cable, as its overview shortcut selects it.
void on_vibrato(InstrumentClip* clip) {
	on_overview(clip);
	automation_select_param(*deluge::bridge::pluginParamOf(params::Kind::PatchCable, kVibratoCable), true);
}

} // namespace

// clang-format off
describe automation_cable_lane("the automation view -- a shortcut cable's lane before the cable exists", $ {
	it("offers the vibrato and sidechain-volume shortcuts on the overview, as main does", _ {
		spec::SongFixture fx = spec::make_synth_song();
		expect(vibrato_exists(fx.clip)).to_be_false();
		expect(sidechain_volume_exists(fx.clip)).to_be_false();
		on_overview(fx.clip);
		Image image;
		render(image);
		expect(image[2][6]).to_equal(colors::grey);
		expect(image[2][10]).to_equal(colors::grey);
	});

	it("draws a missing cable's lane in the editor", _ {
		spec::SongFixture fx = spec::make_synth_song();
		on_vibrato(fx.clip);
		expect(automation_in_automation_editor()).to_be_true();
		Image image;
		render(image);
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t x = 0; x < kDisplayWidth; x++) {
				expect(image[y][x]).not_().to_equal(kUndrawn);
			}
		}
	});

	it("makes no cable by looking at one", _ {
		spec::SongFixture fx = spec::make_synth_song();
		on_overview(fx.clip);
		Image image;
		render(image);
		on_vibrato(fx.clip);
		render(image);
		expect(vibrato_exists(fx.clip)).to_be_false();
		expect(sidechain_volume_exists(fx.clip)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(automation_cable_lane_spec, automation_cable_lane)
