/// @file
/// @brief The tempo encoder's turn is decided by `services::GlobalControls` from what is held: each combination of
///        TAP TEMPO, X_ENC, SHIFT, LEARN and the encoder's own push, and the song screen, sends the transport port the
///        command `origin/main:src/deluge/playback/playback_handler.cpp`'s `tempoEncoderAction` ran, with its
///        arguments.

#include "libdeluge/control_surface.h"
#include "support/browser_behaviour.h"
#include "support/fake_song_ports.h"

#include "fakes.h"

#include "base/notify/notice_queue.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "plugin/types/sync.h"
#include "project/device_settings.h"
#include "project/features.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/services/global_controls.h"

#include "support/current_song.h"
#include "support/printers/transport_action_printer.h"
#include "support/song_fixture.h"
#include "support/spec_root.h"

#include <cstdint>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

namespace bind = deluge::ui::scenes::bind;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::services::GlobalControls;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::InputLowering;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using Call = bind::test::RecordingTransportActions::Call;
using K = Call::Kind;

namespace {

/// @brief A global-controls service with the transport fakes installed, and a tempo turn it can be handed under any
///        set of held buttons.
struct TurnRig {
	deluge::ui::scenes::spec::WithSpecRoot with_root;
	deluge::ui::shell::SceneRegistry reg = with_root.registry();
	deluge::ui::shell::SceneStack stack{reg};
	InputLowering lowering{deluge::ui::shell::deluge_profile(), {}};
	GlobalControls gc{stack, lowering};
	bind::test::FakeHost host;
	bind::Ports ports = host.ports();
	ButtonSet held;
	bool shift = false;
	bool sticky = false;

	TurnRig() { gc.set_ports(&ports); }

	/// @brief Whether the Fine Tempo Knob setting is on.
	void fine_knob(bool on) {
		(void)host.device.write(deluge::project::device_path::feature(deluge::project::Feature::FINE_TEMPO_KNOB),
		                        on ? 1 : 0);
	}

	/// @brief Whether the screen is one where the tempo edits at once.
	void song_screen(bool on) { with_root.set(stack, {.song_screen = on}); }

	/// @brief Hold @p b.
	void hold(ButtonId b) { held.set(b, true); }

	/// @brief Turn the tempo encoder @p delta detents with what is held.
	/// @return "taken" when the service took the turn, else "declined".
	[[nodiscard]] std::string turn(int8_t delta) {
		UiEvent e{UiEvent::Kind::Encoder};
		e.encoder = deluge::ui::widgets::core::EncoderRole::Tempo;
		e.delta = delta;
		const UiContext ctx{held,
		                    lowering.held_pads(),
		                    shift,
		                    sticky,
		                    1'000,
		                    lowering.profile(),
		                    lowering.presses(),
		                    lowering.hold_time_ms()};
		return gc.handle(e, ctx).handled ? "taken" : "declined";
	}

	[[nodiscard]] const std::vector<Call>& calls() const { return host.transport_actions.calls; }
};

/// @brief The melodic pattern browser open over nothing but the shell, with the global controls the shell routes to
///        and the fake transport port they send to. The browser answers every encoder it is given.
struct PatternBrowserRig : deluge::ui::scenes::spec::BoardDriver {
	deluge::ui::scenes::spec::FakePatternLoad load;
	bind::test::FakeLister lister;
	bind::test::RecordingCardActions cards;
	GlobalControls gc{shell.stack(), shell.lowering()};
	bind::test::FakeHost host;
	bind::Ports ports = host.ports();

	PatternBrowserRig() {
		lister.answers["PATTERNS/MELODIC"] = {{.name = "ARP1.XML"}, {.name = "ARP2.XML"}};
		gc.set_ports(&ports);
		deluge::ui::shell::Services services;
		services.global_controls = &gc;
		shell.set_services(services);
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &lister;
		ctx.ports.pattern_load = &load;
		ctx.ports.card_actions = &cards;
		deluge::ui::scenes::pattern_load::pattern_load_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{deluge::ui::scenes::pattern_load::kPatternLoadSceneKind, 0});
		run(300);
		drain_notices();
	}
	~PatternBrowserRig() { unwind(); }

	[[nodiscard]] const std::vector<Call>& calls() const { return host.transport_actions.calls; }
};

} // namespace

// clang-format off
describe tempo_turn_overlay("a UI over the root does not take the tempo encoder", $ {
	it("the pattern browser, which answers every encoder, leaves the turn to the global controls", _ {
		PatternBrowserRig r;
		(void)r.host.device.write(deluge::project::device_path::feature(deluge::project::Feature::FINE_TEMPO_KNOB), 0);
		expect(r.shell.stack().has_input_scene_above_root()).to_equal(true);
		// One detent of the tempo encoder (the board's encoder 2; a detent is two edges).
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 2, 0, 2}, r.now);
		r.run(20);
		expect(r.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = false, .fine = false, .offset = 1}});
	});
});
// clang-format on

// clang-format off
describe tempo_turn("scenes::services::GlobalControls: the tempo encoder's turn", $ {
	it("TAP TEMPO held turns the swing interval, by the turn as it came and before every other button", _ {
		TurnRig rig;
		rig.hold(ButtonId::TapTempo);
		rig.hold(ButtonId::XEnc);
		rig.hold(ButtonId::Learn);
		rig.shift = true;
		expect(rig.turn(3)).to_equal(std::string{"taken"});
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_SWING_INTERVAL, .offset = 3}});
	});

	it("X_ENC held nudges the clock by one step, ahead of SHIFT and LEARN", _ {
		TurnRig rig;
		rig.hold(ButtonId::XEnc);
		rig.hold(ButtonId::Learn);
		rig.shift = true;
		(void)rig.turn(-4);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::NUDGE_CLOCK, .offset = -1}});
	});

	it("SHIFT held turns the swing amount by one step, ahead of LEARN", _ {
		TurnRig rig;
		rig.hold(ButtonId::Learn);
		rig.shift = true;
		(void)rig.turn(5);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_SWING_AMOUNT, .offset = 1}});
	});

	it("a latched SHIFT counts as held", _ {
		TurnRig rig;
		rig.shift = true;
		rig.sticky = true;
		(void)rig.turn(-1);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_SWING_AMOUNT, .offset = -1}});
	});

	it("LEARN held edits the clock-out scale by one step", _ {
		TurnRig rig;
		rig.hold(ButtonId::Learn);
		(void)rig.turn(-2);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::EDIT_CLOCK_OUT_SCALE, .offset = -1}});
	});

	it("with nothing held and the fine knob off, the tempo turns coarse", _ {
		TurnRig rig;
		rig.fine_knob(false);
		(void)rig.turn(1);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = false, .fine = false, .offset = 1}});
	});

	it("with the encoder pushed and the fine knob off, the tempo turns fine", _ {
		TurnRig rig;
		rig.fine_knob(false);
		rig.hold(ButtonId::TempoEnc);
		(void)rig.turn(1);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = false, .fine = true, .offset = 1}});
	});

	it("with nothing held and the fine knob on, the tempo turns fine", _ {
		TurnRig rig;
		rig.fine_knob(true);
		(void)rig.turn(-1);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = false, .fine = true, .offset = -1}});
	});

	it("with the encoder pushed and the fine knob on, the tempo turns coarse", _ {
		TurnRig rig;
		rig.fine_knob(true);
		rig.hold(ButtonId::TempoEnc);
		(void)rig.turn(-1);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = false, .fine = false, .offset = -1}});
	});

	it("a tempo turn says whether the screen is the song screen, and clamps the turn to one step", _ {
		TurnRig rig;
		rig.fine_knob(false);
		rig.song_screen(true);
		(void)rig.turn(7);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TURN_TEMPO, .flag = true, .fine = false, .offset = 1}});
	});

	it("takes the turn with no transport port installed, and sends nothing", _ {
		TurnRig rig;
		bind::Ports none = rig.host.ports();
		none.transport_actions = nullptr;
		rig.gc.set_ports(&none);
		expect(rig.turn(1)).to_equal(std::string{"taken"});
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
});
// clang-format on

// clang-format off
describe tempo_turn_playback("PlaybackHandler: what a tempo turn does to the song, with the screen and the clock as arguments", $ {
	it("edits the tempo at once on the song screen, coarse or fine", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::test::make_current(fixture.song);
		playbackHandler.playbackState = 0;
		const uint32_t before = currentSong->getTimePerTimerTickRounded();
		playbackHandler.turnTempo(1, false, true);
		const uint32_t coarse = currentSong->getTimePerTimerTickRounded();
		expect(coarse).not_().to_equal(before);
		playbackHandler.turnTempo(1, true, true);
		expect(currentSong->getTimePerTimerTickRounded()).not_().to_equal(coarse);
	});

	it("shows the tempo first off the song screen, and edits it on the next turn, its popup being up", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::test::make_current(fixture.song);
		playbackHandler.playbackState = 0;
		deluge::base::notify::popup_slot_taken();
		const uint32_t before = currentSong->getTimePerTimerTickRounded();
		playbackHandler.turnTempo(1, false, false);
		expect(currentSong->getTimePerTimerTickRounded()).to_equal(before);
		playbackHandler.turnTempo(1, false, false);
		expect(currentSong->getTimePerTimerTickRounded()).not_().to_equal(before);
	});

	it("leaves the tempo to an external clock", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::test::make_current(fixture.song);
		playbackHandler.playbackState = PLAYBACK_CLOCK_EXTERNAL_ACTIVE;
		const uint32_t before = currentSong->getTimePerTimerTickRounded();
		playbackHandler.turnTempo(1, false, true);
		playbackHandler.playbackState = 0;
		expect(currentSong->getTimePerTimerTickRounded()).to_equal(before);
	});

	it("shows the swing amount first and steps it on the next turn, its popup being up", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::test::make_current(fixture.song);
		deluge::base::notify::popup_slot_taken();
		const int8_t amount = currentSong->settings().groove.swing_amount;
		playbackHandler.turnSwingAmount(1);
		expect(currentSong->settings().groove.swing_amount).to_equal(amount);
		playbackHandler.turnSwingAmount(1);
		expect(currentSong->settings().groove.swing_amount).to_equal(static_cast<int8_t>(amount + 1));
	});

	it("shows the swing interval first and steps it on the next turn, its popup being up", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::test::make_current(fixture.song);
		deluge::base::notify::popup_slot_taken();
		const int32_t interval = deluge::plugin::index_of(currentSong->settings().groove.swing_interval);
		playbackHandler.turnSwingInterval(1);
		expect(deluge::plugin::index_of(currentSong->settings().groove.swing_interval)).to_equal(interval);
		playbackHandler.turnSwingInterval(1);
		expect(deluge::plugin::index_of(currentSong->settings().groove.swing_interval)).not_().to_equal(interval);
	});
});
// clang-format on

DELUGE_SPEC(tempo_turn_spec, tempo_turn, tempo_turn_playback, tempo_turn_overlay)
