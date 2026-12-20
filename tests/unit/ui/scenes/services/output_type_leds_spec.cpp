// The type LEDs a track's type change leaves: the type blinking (none for audio), and the clip's own view LEDs.
#include "project/track_kind.h"
#include "ui/scenes/services/output_type_leds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std;

namespace svc = deluge::ui::scenes::services;
using deluge::project::TrackKind;

// clang-format off
describe output_type_leds_rule("services::output_type_leds", $ {
	it("blinks a synth and lights keyboard, scale and cross-screen as its clip shows them", _ {
		const auto leds = svc::output_type_leds(TrackKind::SYNTH, svc::OutputTypeClip{
		    .instrument = true, .on_keyboard = true, .in_scale_mode = true, .kit = false, .wrap_editing = true});
		expect(leds.blink).to_equal(std::optional{TrackKind::SYNTH});
		expect(leds.keyboard).to_be_true();
		expect(leds.scale).to_be_true();
		expect(leds.cross_screen).to_be_true();
	});
	it("puts SCALE out for a kit's clip in scale mode", _ {
		const auto leds = svc::output_type_leds(TrackKind::KIT, svc::OutputTypeClip{
		    .instrument = true, .on_keyboard = false, .in_scale_mode = true, .kit = true, .wrap_editing = false});
		expect(leds.blink).to_equal(std::optional{TrackKind::KIT});
		expect(leds.scale).to_be_false();
	});
	it("blinks nothing for audio or no type, and puts the view LEDs out with no instrument clip", _ {
		const deluge::ui::scenes::bind::OutputTypeLeds dark{};
		expect(svc::output_type_leds(TrackKind::AUDIO, std::nullopt)).to_equal(dark);
		expect(svc::output_type_leds(std::nullopt, std::nullopt)).to_equal(dark);
		expect(svc::output_type_leds(TrackKind::CV, svc::OutputTypeClip{.instrument = false, .on_keyboard = true})
		           .keyboard).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(output_type_leds_spec, output_type_leds_rule)
