// The type LEDs a clip's track swap leaves (the engine host presenting OutputTypeBlink through the Indicators port):
// the type blinking, the other types out, and the clip's own view LEDs as the clip shows them.
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "ports/engine_host.h"
#include "ports/root_steps.h"
#include "project/lane_write_scope.h"
#include "ui/scenes/bind/ports/root_steps.h"

#include "support/shell_frame.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;

namespace {

namespace spec = deluge::ui::scenes::spec;
using deluge::ui::shell::ButtonId;

/// One LED as the board shows it after the shell's next tick: "blink", "on" or "off".
std::string state_of(ButtonId button) {
	if (spec::led_blinking(button)) {
		return "blink";
	}
	return spec::led_lit(button) ? "on" : "off";
}

/// SYNTH KIT MIDI CV KEYBOARD SCALE CROSS, each as a word, once the shell has ticked.
std::string leds() {
	spec::tick_shell();
	std::string out;
	for (const ButtonId button : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv, ButtonId::Keyboard,
	                              ButtonId::Scale, ButtonId::CrossScreen}) {
		out += state_of(button) + " ";
	}
	return out;
}

/// The engine host presents an OutputTypeBlink for @p type, the clip @p clip shown.
void blink(OutputType type, uint32_t clip) {
	deluge::ports::handleOutcome(
	    {deluge::base::notify::OutcomeKind::OutputTypeBlink,
		 deluge::base::notify::BlinkOutcome{.output_type = static_cast<uint8_t>(type), .clip = clip}});
}

} // namespace

// clang-format off
describe output_blink_spec_body("engine host's OutputTypeBlink", ${
	it("blinks a synth's type and lights the clip's keyboard, scale and cross-screen LEDs", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->onKeyboardScreen = true;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.clip->set_in_scale_mode(true);
		}
		f.clip->wrapEditing = true;
		blink(OutputType::SYNTH, f.clip->id());
		expect(leds()).to_equal(std::string{"blink off off off on on on "});
	});

	it("puts SCALE out for a kit's clip in scale mode", _ {
		spec::SongFixture f = spec::make_kit_song();
		f.clip->onKeyboardScreen = false;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.clip->set_in_scale_mode(true);
		}
		f.clip->wrapEditing = false;
		blink(OutputType::KIT, f.clip->id());
		expect(leds()).to_equal(std::string{"off blink off off off off off "});
	});

	it("blinks no type for an audio track, and puts the clip's LEDs out with no instrument clip", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		blink(OutputType::AUDIO, f.clip->id());
		expect(leds()).to_equal(std::string{"off off off off off off off "});
	});

	// `SessionView::setCentralLEDStates` and `ArrangerView::setLedStates` put the type LEDs out at the focus, which
	// ends the blink: a clip view after it that declares no type LED (an audio clip's) shows none.
	it("ends the blink and the clip's LEDs at the song view's focus", _ {
		spec::SongFixture f = spec::make_kit_song();
		f.clip->onKeyboardScreen = true;
		blink(OutputType::KIT, f.clip->id());
		deluge::ports::root_steps().session_focus(false);
		expect(leds()).to_equal(std::string{"off off off off off off off "});
	});

	it("ends the blink and the clip's LEDs at the arrangement's focus", _ {
		spec::SongFixture f = spec::make_kit_song();
		f.clip->onKeyboardScreen = true;
		blink(OutputType::KIT, f.clip->id());
		deluge::ports::root_steps().arranger_focus(false);
		expect(leds()).to_equal(std::string{"off off off off off off off "});
	});
});
// clang-format on

DELUGE_SPEC(output_blink_spec, output_blink_spec_body)
