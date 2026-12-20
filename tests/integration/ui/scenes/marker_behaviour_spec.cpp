/// @file
/// @brief What the sample marker editor does to a sample's markers and its view: a marker never lands on another's
///        column, no gesture sequence leaves the markers out of order or past the file, and every hold ends with its
///        release. The sample is the fixture's, answered from its seeded peak index; no card is read.

#include "model/sample/sample_holder_for_voice.h"
#include "project/sample_marker.h"
#include "ui/scenes/marker/marker_scene.h"

#include "hid/display/display.h"
#include "support/marker_scene_fixtures.h"
#include "support/popup_capture.h"

#include <cstdint>
#include <random>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

namespace {

using deluge::project::SampleMarker;
using deluge::ui::scenes::marker::marker_scene;
using deluge::ui::scenes::spec::marker_fx::kSampleLength;
using deluge::ui::scenes::spec::marker_fx::kZoomMax;
using deluge::ui::scenes::spec::marker_fx::Rig;

} // namespace

// clang-format off
describe marker_behaviour("the sample marker editor, through the board", $ {
	before_each([] {
		if (display == nullptr) {
			display = &deluge::ui::scenes::spec::quiet_display();
		}
	});

	it("never moves START onto END's column, however long the select encoder turns", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 10 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		uint32_t t = 10;
		for (int i = 0; i < 14; i++, t += 10) {
			r.turn_select(1, t);
			r.tick(t);
		}
		// END sits in column 9, so START rests one column before it.
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(8 * kZoomMax);
		expect(static_cast<int32_t>(r.range->sampleHolder.endPos)).to_equal(10 * kZoomMax);
	});

	it("never moves END onto START's column, and a turn that cannot move it changes nothing", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 10 * kZoomMax;
		r.open(SampleMarker::END);
		r.tick(0);
		uint32_t t = 10;
		for (int i = 0; i < 14; i++, t += 10) {
			r.turn_select(-1, t);
			r.tick(t);
		}
		const uint64_t rested = r.range->sampleHolder.endPos;
		expect(rested).to_be_greater_than(r.range->sampleHolder.startPos);
		r.turn_select(-1, t);
		r.tick(t);
		expect(r.range->sampleHolder.endPos).to_equal(rested);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(2 * kZoomMax);
	});

	it("stops a sound's END at the file's length, however far the select encoder turns it", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 15 * kZoomMax;
		r.open(SampleMarker::END);
		r.tick(0);
		uint32_t t = 10;
		for (int i = 0; i < 3; i++, t += 10) {
			r.turn_select(1, t);
			r.tick(t);
		}
		expect(r.range->sampleHolder.endPos).to_equal(static_cast<uint64_t>(kSampleLength));
	});

	it("lets an audio clip's END pass the file's length, which a sound's may not", _ {
		deluge::ui::scenes::spec::marker_fx::AudioRig r;
		r.open(SampleMarker::END);
		r.tick(0);
		uint32_t t = 10;
		for (int i = 0; i < 3; i++, t += 10) {
			r.turn_select(1, t);
			r.tick(t);
		}
		expect(r.played().second).to_be_greater_than(static_cast<uint64_t>(kSampleLength));
	});

	it("keeps its markers in order and inside the file, and its view inside its bounds, under any gesture", _ {
		// A fixed-seed walk of select and horizontal turns, taps and holds on the main grid, and X_ENC holds that zoom.
		for (const uint32_t seed : {1u, 7u, 42u, 2024u}) {
			Rig r;
			r.range->sampleHolder.startPos = 3 * kZoomMax;
			r.range->sampleHolder.endPos = 12 * kZoomMax;
			r.open(SampleMarker::START);
			r.tick(0);
			const auto sane = [&] {
				const SampleHolderForVoice& h = r.range->sampleHolder;
				expect(h.startPos).to_be_less_than(h.endPos);
				to_be_at_most(expect(h.endPos), static_cast<uint64_t>(kSampleLength));
				to_be_at_least(expect(marker_scene().x_zoom()), int64_t{1});
				to_be_at_most(expect(marker_scene().x_zoom()), static_cast<int64_t>(kZoomMax));
				to_be_at_least(expect(marker_scene().x_scroll()), int64_t{0});
			};
			std::mt19937 rng{seed};
			uint32_t t = 10;
			bool xenc = false;
			int held_x = -1, held_y = -1;
			for (int step = 0; step < 120; step++) {
				t += 200; // clear of the zoom slide each time
				switch (rng() % 6) {
				case 0:
					r.turn_select(static_cast<int32_t>(rng() % 5) - 2, t);
					break;
				case 1:
					r.turn_horizontal((rng() & 1) != 0 ? 1 : -1, t);
					break;
				case 2:
					xenc = !xenc;
					r.x_enc_button(xenc, t);
					break;
				case 3:
					if (held_x < 0) {
						held_x = static_cast<int32_t>(rng() % 16);
						held_y = static_cast<int32_t>(rng() % 8);
						r.pad(held_x, held_y, true, t);
					}
					break;
				case 4:
					if (held_x >= 0) {
						r.pad(held_x, held_y, false, t);
						held_x = -1;
					}
					break;
				default: {
					const int32_t x = static_cast<int32_t>(rng() % 16);
					r.pad(x, 0, true, t);
					r.pad(x, 0, false, t + 5);
					break;
				}
				}
				r.tick(t);
				sane();
			}
			if (held_x >= 0) {
				r.pad(held_x, held_y, false, t + 300);
			}
			if (xenc) {
				r.x_enc_button(false, t + 300);
			}
			r.tick(t + 300);
			expect(marker_scene().holding_marker()).to_be_false();
			expect(marker_scene().holding_xenc()).to_be_false();
		}
	});
});
// clang-format on

DELUGE_SPEC(marker_behaviour_spec, marker_behaviour)
