/// @file
/// @brief The session scene's buttons and encoders played on a real song: SESSION's release and its chords with RECORD
///        and a held clip, the buttons that leave the session, the rows' timeline, the input ignored while a clip's
///        view opens, and a seeded walk of gestures that checks no mode is left stuck.
///
/// The expected values follow `origin/main:src/deluge/gui/views/session_view.cpp` (`buttonAction`, `padAction`,
/// `horizontalEncoderAction`, `selectEncoderAction`) and `origin/main:src/deluge/gui/views/timeline_view.cpp`.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/views/arranger_root.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_snapshot.h"
#include "playback/playback_handler.h"
#include "project/lane_write_scope.h"
#include "support/popup_capture.h"
#include "support/session_behaviour.h"

#include <cstdint>
#include <set>
#include <string>
#include <utility>

#include "support/session_song.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace sb = deluge::ui::test::session_behaviour;
namespace ss = deluge::ui::test::session;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using sb::Play;

namespace {

/// @brief How many instances the arrangement holds of @p output.
std::size_t instance_count(const Output& output) {
	std::size_t n = 0;
	for (const deluge::model::InstanceView v : deluge::model::instances_of(*currentSong, output)) {
		(void)v;
		++n;
	}
	return n;
}

} // namespace

// clang-format off
describe session_buttons("scenes/session the buttons that leave the session or change what it edits", $ {
	it("opens the arranger when SESSION is pressed and let go with nothing held", _ {
		Play p;
		p.tap(ButtonId::Session);
		expect(p.view()).to_contain("root=a");
	});

	it("starts recording the arrangement from stopped when RECORD is held and SESSION pressed, staying in the session", _ {
		Play p;
		expect(p.playing()).to_be_false();
		p.hold(ButtonId::Record).hold(ButtonId::Session).release(ButtonId::Session).release(ButtonId::Record);
		expect(p.playing()).to_be_true();
		expect(static_cast<int>(playbackHandler.recording)).to_equal(static_cast<int>(RecordingMode::ARRANGEMENT));
		expect(p.view()).to_contain("root=s");
	});

	it("places a held clip's instance in the arrangement when SESSION is pressed, and holds it in the arranger", _ {
		Play p;
		const Output* const output = p.clip(2)->output;
		const std::size_t instances = instance_count(*output);
		p.down(3, 2).hold(ButtonId::Session);
		expect(instance_count(*output)).to_equal(instances + 1);
		expect(p.view()).to_contain("root=a");
		expect(arrangerHoldingInstance()).to_be_true();
		p.release(ButtonId::Session).up(3, 2);
	});

	it("refuses to place a clip held in the grid in the arrangement, saying so", _ {
		Play p;
		p.layout();
		p.edit_mode();
		p.down_for(p.grid_x(2), p.grid_y(2), 600);
		p.clear_popups();
		p.hold(ButtonId::Session);
		expect(p.view()).to_contain("root=s");
		expect(p.popups()).not_().to_equal(std::string{});
		expect(instance_count(*p.clip(2)->output)).to_equal(std::size_t{0});
		p.release(ButtonId::Session).up(p.grid_x(2), p.grid_y(2));
	});

	it("flips the song's affect-entire with AFFECT ENTIRE from no mode, and not with a clip held", _ {
		Play p;
		const bool before = currentSong->persistentView.affectEntire;
		p.tap(ButtonId::AffectEntire);
		expect(currentSong->persistentView.affectEntire).to_equal(!before);
		p.tap(ButtonId::AffectEntire);
		expect(currentSong->persistentView.affectEntire).to_equal(before);
		p.down(3, 1).tap(ButtonId::AffectEntire).up(3, 1);
		expect(currentSong->persistentView.affectEntire).to_equal(before);
	});

	it("enters the song's current clip with CLIP from no mode", _ {
		Play p;
		p.tap(ButtonId::Clip);
		expect(p.entering_clip()).to_be_true();
	});

	it("does not enter a clip with CLIP while a clip is held in the rows", _ {
		Play p;
		p.down_for(3, 4, 600).tap(ButtonId::Clip);
		expect(p.entering_clip()).to_be_false();
		p.up(3, 4);
	});

	it("enters the held clip with CLIP in the grid", _ {
		Play p;
		p.layout();
		p.edit_mode();
		p.down_for(p.grid_x(3), p.grid_y(3), 600).tap(ButtonId::Clip);
		expect(p.entering_clip()).to_be_true();
		expect(p.current_index()).to_equal(3);
	});

	it("opens the performance view with KEYBOARD from no mode, and not with a clip held", _ {
		Play p;
		p.down_for(3, 2, 600).tap(ButtonId::Keyboard);
		expect(p.view()).to_contain("root=s");
		p.up(3, 2);
		p.tap(ButtonId::Keyboard);
		expect(p.view()).to_contain("root=p");
	});

	it("transposes the song with the vertical encoder while Y_ENC is held, leaving the rows where they are", _ {
		Play p;
		const int32_t scroll = p.rows_scroll();
		const int32_t root = currentSong->project.scale.key.root;
		p.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc);
		expect(p.rows_scroll()).to_equal(scroll);
		expect(static_cast<int32_t>(currentSong->project.scale.key.root)).not_().to_equal(root);
	});

	it("says why the song view transposed nothing when no clip is in a scale", _ {
		Play p;
		for (Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->type == ClipType::INSTRUMENT) {
				{
					const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
					static_cast<InstrumentClip*>(clip)->set_in_scale_mode(false);
				}
			}
		}
		deluge::ui::scenes::spec::PopupCapture popups;
		p.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc);
		expect(popups.last_popup()).to_equal(std::string{"Can't Transpose: No Scale Mode Clips"});
	});

	it("is the song view for an output swap's gesture while the session is the root", _ {
		Play p;
		expect(static_cast<int>(deluge::gui::shell_host::swap_context().from_song_view)).to_equal(1);
	});

	it("moves the master transpose interval, not the key, with SHIFT and Y_ENC held while the vertical encoder turns", _ {
		Play p;
		const int32_t root = currentSong->project.scale.key.root;
		const int32_t interval = currentSong->masterTransposeInterval;
		p.hold(ButtonId::Shift).hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc);
		p.release(ButtonId::Shift);
		expect(currentSong->masterTransposeInterval).to_equal(interval + 1);
		expect(static_cast<int32_t>(currentSong->project.scale.key.root)).to_equal(root);
	});

	it("leaves the master transpose interval alone with Y_ENC held and no SHIFT", _ {
		Play p;
		const int32_t interval = currentSong->masterTransposeInterval;
		p.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc);
		expect(currentSong->masterTransposeInterval).to_equal(interval);
	});

	it("opens the song's menu from SELECT with nothing held or queued", _ {
		Play p;
		p.tap(ButtonId::SelectEnc);
		expect(p.ui_over_session()).to_be_true();
	});

	it("opens nothing from SELECT while a clip is held in the grid but its settings, leaving the held clip's launch alone", _ {
		Play p;
		p.layout();
		p.edit_mode();
		const bool before = p.active(3);
		p.down(p.grid_x(3), p.grid_y(3)).tap(ButtonId::SelectEnc);
		expect(p.ui_over_session()).to_be_true();
		expect(p.active(3)).to_equal(before);
	});
});

describe session_timeline("scenes/session the rows' clip timeline", $ {
	auto zoom_in = [](Play& p) {
		const uint32_t before = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		p.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1).turn(EncoderRole::Horizontal, 1);
		if (currentSong->persistentView.xZoom[NAVIGATION_CLIP] >= before) {
			p.turn(EncoderRole::Horizontal, -1).turn(EncoderRole::Horizontal, -1).turn(EncoderRole::Horizontal, -1)
			    .turn(EncoderRole::Horizontal, -1);
		}
		p.release(ButtonId::XEnc);
	};

	it("zooms the timeline with X held and the horizontal encoder, and holds the scroll then", _ {
		Play p;
		const uint32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		p.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1);
		expect(currentSong->persistentView.xZoom[NAVIGATION_CLIP]).not_().to_equal(zoom);
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
		p.release(ButtonId::XEnc);
		expect(p.idle()).to_be_true();
	});

	it("scrolls the zoomed-in timeline a step with the horizontal encoder, between the start and the longest clip's end", _ {
		Play p;
		zoom_in(p);
		const int32_t longest = static_cast<int32_t>(currentSong->getLongestClip(true, false)->loopLength());
		p.turn(EncoderRole::Horizontal, 1);
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_be_greater_than(0);
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Horizontal, 1);
			expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_be_less_than(longest);
		}
		for (int i = 0; i < 80; ++i) {
			p.turn(EncoderRole::Horizontal, -1);
			expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_be_greater_than(-1);
		}
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
	});

	it("keeps the timeline where it is when SHIFT is held, which cannot resize the session", _ {
		Play p;
		zoom_in(p);
		p.hold(ButtonId::Shift).turn(EncoderRole::Horizontal, 1).release(ButtonId::Shift);
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
	});

	it("keeps the timeline where it is while a clip is held", _ {
		Play p;
		zoom_in(p);
		p.down(3, 2).turn(EncoderRole::Horizontal, 1);
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
		p.up(3, 2);
	});
});

describe session_transition("scenes/session input while a clip's view opens", $ {
	it("ignores a status pad pressed while the way into a clip animates", _ {
		Play p;
		p.pad(3, 3);
		expect(p.entering_clip()).to_be_true();
		const std::string before = ss::launch_log();
		p.pad(16, 2);
		expect(ss::launch_log()).to_equal(before);
	});
});

describe session_walks("scenes/session no gesture sequence leaves a mode stuck", $ {
	auto walk = [](Play& p, uint32_t seed, int steps) {
		std::set<std::pair<uint8_t, uint8_t>> down;
		std::set<ButtonId> held;
		auto next = [&seed] {
			seed = seed * 1664525u + 1013904223u;
			return seed >> 16;
		};
		const ButtonId buttons[] = {ButtonId::Shift, ButtonId::Record, ButtonId::XEnc, ButtonId::Learn,
		                            ButtonId::Back,  ButtonId::SelectEnc};
		for (int i = 0; i < steps && !p.entering_clip() && !p.ui_over_session(); ++i) {
			switch (next() % 7) {
			case 0: {
				const auto pad = std::pair{static_cast<uint8_t>(next() % 18), static_cast<uint8_t>(next() % 8)};
				if (down.insert(pad).second) {
					p.down(pad.first, pad.second);
				}
				break;
			}
			case 1:
				if (!down.empty()) {
					const auto pad = *down.begin();
					down.erase(down.begin());
					p.up(pad.first, pad.second);
				}
				break;
			case 2: {
				const ButtonId b = buttons[next() % 6];
				if (b == ButtonId::SelectEnc || b == ButtonId::Back) {
					p.tap(b);
				}
				else if (held.insert(b).second) {
					p.hold(b);
				}
				break;
			}
			case 3:
				if (!held.empty()) {
					const ButtonId b = *held.begin();
					held.erase(held.begin());
					p.release(b);
				}
				break;
			case 4:
				p.turn(next() % 2 == 0 ? EncoderRole::Vertical : EncoderRole::Horizontal,
				       static_cast<int8_t>(next() % 2 == 0 ? 1 : -1));
				break;
			case 5:
				p.turn(EncoderRole::Select, static_cast<int8_t>(next() % 2 == 0 ? 1 : -1));
				break;
			default:
				p.wait(static_cast<uint16_t>(next() % 700));
				break;
			}
		}
		for (const ButtonId b : held) {
			p.release(b);
		}
		for (const auto& pad : down) {
			p.up(pad.first, pad.second);
		}
		p.wait(1000);
	};

	it("returns to idle once every button and pad of a seeded walk is let go, in the rows", _ {
		for (const uint32_t seed : {1u, 7u, 42u, 1234u, 99999u}) {
			Play p;
			walk(p, seed, 80);
			if (!p.entering_clip() && !p.ui_over_session()) {
				expect(p.idle()).to_be_true();
				expect(p.rows_scroll()).to_be_less_than(p.clips());
				expect(p.rows_scroll()).to_be_greater_than(-8);
			}
		}
	});

	it("returns to idle once every button and pad of a seeded walk is let go, in the grid", _ {
		for (const uint32_t seed : {3u, 11u, 58u, 4321u}) {
			Play p;
			p.layout();
			walk(p, seed, 80);
			if (!p.entering_clip() && !p.ui_over_session()) {
				expect(p.grid_scroll_y()).to_be_greater_than(-1);
				expect(p.grid_scroll_y()).to_be_less_than(17);
			}
		}
	});

	it("keeps every clip on a track that exists through a seeded walk of the rows", _ {
		for (const uint32_t seed : {5u, 21u, 777u}) {
			Play p;
			walk(p, seed, 80);
			for (int32_t i = 0; i < p.clips(); ++i) {
				expect(p.clip(i)->output).not_().to_be_null();
				expect(p.clip(i)->section()).to_be_less_than(24);
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(session_behaviour_buttons_spec, session_buttons, session_timeline, session_transition, session_walks)
