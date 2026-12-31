#include "ui/scenes/bind/ports/engine_view.h"
#include "ui/scenes/services/engine_pacing.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.repaint_gate;

using deluge::ui::scenes::bind::EngineLive;
using deluge::ui::scenes::services::pace_engine_drawing;
using deluge::ui::widgets::core::RepaintGate;

// clang-format off
describe engine_pacing("pace_engine_drawing", $ {
	it("asks for a frame 33 ms on while sounding", _ {
		RepaintGate gate;
		uint32_t last = 0;
		std::ignore = pace_engine_drawing(gate, {.sounding = true, .sequence = 1}, last, 1000);
		expect(gate.next_deadline()).to_equal(std::optional<uint32_t>{1033});
	});

	it("repaints only on a new sequence", _ {
		RepaintGate gate;
		uint32_t last = 0;
		expect(pace_engine_drawing(gate, {.sounding = true, .sequence = 4}, last, 0)).to_be_true();
		expect(last).to_equal(4U);
		expect(pace_engine_drawing(gate, {.sounding = true, .sequence = 4}, last, 33)).to_be_false();
		expect(pace_engine_drawing(gate, {.sounding = true, .sequence = 5}, last, 66)).to_be_true();
		expect(last).to_equal(5U);
	});

	it("asks nothing while silent", _ {
		RepaintGate gate;
		uint32_t last = 7;
		expect(pace_engine_drawing(gate, {.sounding = false, .sequence = 7}, last, 500)).to_be_false();
		expect(gate.next_deadline().has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(engine_pacing_spec, engine_pacing)
