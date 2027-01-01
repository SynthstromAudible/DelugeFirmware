#include "ui/scenes/services/drum_alert.h"

#include "project/drum_type.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.profile;

using deluge::project::DrumType;
using deluge::ui::scenes::services::DrumAlert;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::LedFrame;
using deluge::ui::widgets::core::LedId;
using deluge::ui::widgets::core::LedState;

namespace {
/// @return @p id's declaration in the frame @p alert declares at @p now_ms; none for none.
std::optional<LedState::Kind> declared(const DrumAlert& alert, uint32_t now_ms, ButtonId id) {
	LedFrame frame;
	frame.begin(now_ms);
	alert.leds(frame);
	for (const auto& [led, state] : frame.entries()) {
		if (led == static_cast<LedId>(id)) {
			return state.kind;
		}
	}
	return std::nullopt;
}
} // namespace

// clang-format off
describe drum_alert("services::DrumAlert", $ {
	it("lights MIDI for one fast flash from the tick after a MIDI drum is named, then gives it back", _ {
		DrumAlert a;
		a.show(DrumType::MIDI);
		expect(declared(a, 990, ButtonId::Midi)).to_equal(std::optional{LedState::Kind::Shared});
		expect(a.due_in(990)).to_equal(std::optional<uint32_t>{0});
		a.tick(1000);
		expect(declared(a, 1000, ButtonId::Midi)).to_equal(std::optional{LedState::Kind::Shared});
		expect(declared(a, 1059, ButtonId::Midi)).to_equal(std::optional{LedState::Kind::Shared});
		expect(a.due_in(1020)).to_equal(std::optional<uint32_t>{40});
		expect(declared(a, 1060, ButtonId::Midi)).to_equal(std::optional<LedState::Kind>{});
		a.tick(1060);
		expect(a.due_in(1060)).to_equal(std::optional<uint32_t>{});
		expect(declared(a, 1060, ButtonId::Midi)).to_equal(std::optional<LedState::Kind>{});
	});

	it("lights CV for a gate drum; a sound drum lights nothing and leaves a running flash alone", _ {
		DrumAlert a;
		a.show(DrumType::SOUND);
		expect(a.due_in(0)).to_equal(std::optional<uint32_t>{});
		a.show(DrumType::GATE);
		a.tick(0);
		expect(declared(a, 10, ButtonId::Cv)).to_equal(std::optional{LedState::Kind::Shared});
		expect(declared(a, 10, ButtonId::Midi)).to_equal(std::optional<LedState::Kind>{});
		a.show(DrumType::SOUND);
		expect(declared(a, 10, ButtonId::Cv)).to_equal(std::optional{LedState::Kind::Shared});
		expect(a.due_in(10)).to_equal(std::optional<uint32_t>{50});
	});

	it("starts again when another drum is named during the flash", _ {
		DrumAlert a;
		a.show(DrumType::MIDI);
		a.tick(100);
		a.show(DrumType::MIDI);
		a.tick(150);
		expect(declared(a, 200, ButtonId::Midi)).to_equal(std::optional{LedState::Kind::Shared});
	});
});
// clang-format on

DELUGE_SPEC(drum_alert_spec, drum_alert)
