/// @file
/// @brief The menu's open value follows a change made behind it: the show of what played automation moved
///        (`bind::PlayedAutomation::show`), outside the automation editor, re-reads the menu as main re-reads its item
///        after a gold-knob turn, a learned or followed MIDI CC or automation playback.
///
/// Each example writes the param with the edit a gold knob makes (`edits::SetParamValue`, which
/// `HostEditSink::write_param` applies), then runs the show itself.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"

#include "project/param_address.h"
#include "project/while_recording.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/registry.h"

#include "support/feature_setting.h"
#include "support/global_guest_menu.h"
#include "support/played_automation.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "gui/ui/shell_host/played_automation.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;

namespace {

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace spec = deluge::ui::scenes::spec;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
using deluge::ui::scenes::menu_scene;
using deluge::ui::scenes::spec::FeatureSetting;

/// @brief The synth's LPF frequency on the fixture's clip, by address (`knob_writes_spec.cpp`'s shape).
ParamAddress lpf_on(spec::SongFixture& fx) {
	auto* synth = static_cast<SoundInstrument*>(fx.instrument);
	return ParamAddress{.owner = OwnerId::instrument(*synth->id()),
	                    .space = ParamSpace::ENGINE,
	                    .id = deluge::instruments::classic::params::kLpfFrequency,
	                    .clip_id = fx.clip->id()};
}

/// @brief A gold knob's write of @p value to the LPF frequency.
bool knob_write(spec::SongFixture& fx, int32_t value) {
	deluge::edits::Context ctx{*fx.song, fx.song->project};
	deluge::edits::SetParamValue write{lpf_on(fx), value, deluge::project::WhileRecording::Record,
	                                   0,          0,     deluge::edits::SetParamValue::Resolve::WRITE};
	return deluge::edits::apply(ctx, write) == Error::NONE;
}

/// @brief The show of what played automation moved, outside the automation editor, its levels unmoved.
void display_automation_fires() {
	deluge::gui::shell_host::played_automation().show(false);
}

/// @brief The guest over the clip view on the sound menu, at @p node (a leaf's full screen, or a page).
bool open_sound_menu_at(spec::SongFixture& fx, const menu::Node& node) {
	if (!spec::open_note_mode_over_clip_view(fx, menu::MenuContext::Root::Sound)) {
		return false;
	}
	menu_scene().enter_submenu(node);
	(void)shellHostUI.timerCallback();
	return menu_scene().focused() == &node;
}

/// @brief Did something ask the guest's shell for an OLED frame since the last drain?
bool shell_asked_for_a_frame() {
	(void)deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Legacy);
	return deluge::base::notify::dirty()
	    .drain(deluge::base::notify::DirtyConsumer::Shell)
	    .has(deluge::base::notify::Dirty::Oled);
}

} // namespace

// clang-format off
describe menu_value_follow("played automation's show under the menu scene", $ {
	it("a full-screen param takes the value a gold knob wrote behind it", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_sound_menu_at(fx, nodes::lpf_freq)).to_be_true();
		const int32_t before = menu_scene().state().edit_int;
		// A value the screen is not already showing, whichever way the fixture's LPF default falls.
		expect(knob_write(fx, 0)).to_be_true();
		int32_t now = menu::bindings::read(nodes::lpf_freq, menu_scene().menu_context());
		if (now == before) {
			expect(knob_write(fx, 1 << 30)).to_be_true();
			now = menu::bindings::read(nodes::lpf_freq, menu_scene().menu_context());
		}
		expect(now).not_().to_equal(before); // the write moved what the screen shows
		display_automation_fires();
		expect(menu_scene().state().edit_int).to_equal(now);
	});

	it("a horizontal page asks for the frame that shows its columns' new values", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		FeatureSetting horizontal(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_sound_menu_at(fx, nodes::lpf)).to_be_true();
		expect(knob_write(fx, 0)).to_be_true();
		(void)deluge::base::notify::dirty().drain();
		display_automation_fires();
		expect(shell_asked_for_a_frame()).to_be_true();
	});

	it("re-reads on the settings root too, as legacy re-reads whatever item is current", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(spec::open_note_mode_over_clip_view(fx, menu::MenuContext::Root::Settings)).to_be_true();
		(void)shellHostUI.timerCallback();
		(void)deluge::base::notify::dirty().drain();
		display_automation_fires();
		expect(shell_asked_for_a_frame()).to_be_true();
	});

	it("the knob's write arms the knobs' show under the guest", _ {
		// The trigger half: the menu's clip is the knobs' owner, so `knobOwner()` matches.
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_sound_menu_at(fx, nodes::lpf_freq)).to_be_true();
		deluge::gui::shell_host::focus_knobs_on(fx.clip, false);
		spec::forget_played_automation();
		expect(knob_write(fx, 0)).to_be_true();
		expect(spec::played_automation_arms_show()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(menu_value_follow_spec, menu_value_follow)
