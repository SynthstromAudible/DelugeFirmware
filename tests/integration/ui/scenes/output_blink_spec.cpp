// The type LEDs a clip's track swap leaves (the engine host presenting OutputTypeBlink through the Indicators port):
// the type blinking, the other types out, and the clip's own view LEDs as the clip shows them.
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/instrument_clip.h"
#include "project/lane_write_scope.h"

#include "support/song_fixture.h"

#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace spec = deluge::ui::scenes::spec;
using indicator_leds::LED;

/// One LED as a word: "blink", "on" or "off".
std::string state_of(LED led) {
	if (indicator_leds::getLedBlinkerIndex(led) != 255) {
		return "blink";
	}
	return indicator_leds::ledStates[static_cast<int32_t>(led)] ? "on" : "off";
}

/// SYNTH KIT MIDI CV KEYBOARD SCALE CROSS, each as a word.
std::string leds() {
	std::string out;
	for (const LED led :
	     {LED::SYNTH, LED::KIT, LED::MIDI, LED::CV, LED::KEYBOARD, LED::SCALE_MODE, LED::CROSS_SCREEN_EDIT}) {
		out += state_of(led) + " ";
	}
	return out;
}

/// Every LED the blink sets, lit, so the spec sees which it puts out.
void light_all() {
	for (const LED led :
	     {LED::SYNTH, LED::KIT, LED::MIDI, LED::CV, LED::KEYBOARD, LED::SCALE_MODE, LED::CROSS_SCREEN_EDIT}) {
		indicator_leds::setLedState(led, true);
	}
}

void put_out_all() {
	for (const LED led :
	     {LED::SYNTH, LED::KIT, LED::MIDI, LED::CV, LED::KEYBOARD, LED::SCALE_MODE, LED::CROSS_SCREEN_EDIT}) {
		indicator_leds::setLedState(led, false);
	}
}

/// The engine host presents an OutputTypeBlink for @p type, the clip @p clip shown.
void blink(OutputType type, uint32_t clip) {
	deluge::gui::shell_host::handleOutcome(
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
		light_all();
		blink(OutputType::SYNTH, f.clip->id());
		expect(leds()).to_equal(std::string{"blink off off off on on on "});
		put_out_all();
	});

	it("puts SCALE out for a kit's clip in scale mode", _ {
		spec::SongFixture f = spec::make_kit_song();
		f.clip->onKeyboardScreen = false;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.clip->set_in_scale_mode(true);
		}
		f.clip->wrapEditing = false;
		light_all();
		blink(OutputType::KIT, f.clip->id());
		expect(leds()).to_equal(std::string{"off blink off off off off off "});
		put_out_all();
	});

	it("blinks no type for an audio track, and puts the clip's LEDs out with no instrument clip", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		light_all();
		blink(OutputType::AUDIO, f.clip->id());
		expect(leds()).to_equal(std::string{"off off off off off off off "});
		put_out_all();
	});
});
// clang-format on

DELUGE_SPEC(output_blink_spec, output_blink_spec_body)
