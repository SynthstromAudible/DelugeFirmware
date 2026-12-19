#include "ui/scenes/services/note_readout.h"

#include "base/notify/notice_queue.h"
#include "project/iterance.h"
#include "project/note_params.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace notify = deluge::base::notify;
using deluge::project::NoteParam;
using deluge::project::RowParam;
using deluge::ui::scenes::services::NoteReadout;
using deluge::ui::scenes::services::ReadoutKind;

namespace {
/// @brief The newest notice the queue holds, the queue emptied; a default notice when it held none.
notify::Notice newest_notice() {
	notify::Notice taken{};
	notify::Notice newest{};
	while (notify::notices().pop(taken)) {
		newest = taken;
	}
	return newest;
}
} // namespace

// clang-format off
describe note_readout_service("services::NoteReadout", $ {
	it("is not up before it shows anything", _ {
		NoteReadout r;
		expect(r.up()).to_be_false();
		expect(r.kind()).to_equal(std::optional<ReadoutKind>{});
	});

	it("shows a persistent popup of its kind's legacy type, up until another popup takes the slot", _ {
		(void)newest_notice();
		NoteReadout r;
		r.show("Probability 50%", ReadoutKind::Probability);
		const notify::Notice shown = newest_notice();
		expect(std::string{shown.text}).to_equal(std::string{"Probability 50%"});
		expect(shown.popup_type).to_equal(uint8_t{3});
		expect(shown.persistent).to_equal(true);
		expect(r.kind()).to_equal(std::optional{ReadoutKind::Probability});
		(void)notify::notice_popup("another");
		expect(r.up()).to_be_false();
		expect(r.kind()).to_equal(std::optional<ReadoutKind>{});
		(void)newest_notice();
	});

	it("owns a popup raised elsewhere as a general readout, and keeps its own for a token of none", _ {
		NoteReadout r;
		r.show("FILL", ReadoutKind::Fill);
		r.own(0);
		expect(r.kind()).to_equal(std::optional{ReadoutKind::Fill});
		r.own(notify::notice_popup("KICK", 0, true));
		expect(r.kind()).to_equal(std::optional{ReadoutKind::General});
		(void)newest_notice();
	});

	it("words probability, a latched one, iterance and fill as the clip views show them", _ {
		NoteReadout r;
		r.show_probability(10, false);
		expect(std::string{newest_notice().text}).to_equal(std::string{"Probability 50%"});
		r.show_probability(10 | 128, true);
		expect(std::string{newest_notice().text}).to_equal(std::string{"Probability 50% latching"});
		r.show_fill(0);
		expect(std::string{newest_notice().text}).to_equal(std::string{"OFF"});
		expect(r.kind()).to_equal(std::optional{ReadoutKind::Fill});
		r.show_iterance(deluge::project::kIteranceOff);
		expect(r.kind()).to_equal(std::optional{ReadoutKind::Iterance});
		(void)newest_notice();
	});

	it("picks probability or iterance for a select turn: the one up, else down for probability and up for iterance", _ {
		NoteReadout r;
		expect(r.probability_or_iterance(-1)).to_equal(std::optional{NoteParam::PROBABILITY});
		expect(r.probability_or_iterance(1)).to_equal(std::optional{NoteParam::ITERANCE});
		expect(r.probability_or_iterance(0)).to_equal(std::optional<NoteParam>{});
		r.show("Iterance: OFF", ReadoutKind::Iterance);
		expect(r.probability_or_iterance(-1)).to_equal(std::optional{NoteParam::ITERANCE});
		expect(r.row_probability_or_iterance(0)).to_equal(std::optional{RowParam::ITERANCE});
		r.show("Probability 5%", ReadoutKind::Probability);
		expect(r.row_probability_or_iterance(1)).to_equal(std::optional{RowParam::PROBABILITY});
		expect(r.param_showing()).to_equal(true);
		r.show("Velocity: 64", ReadoutKind::General);
		expect(r.param_showing()).to_equal(false);
		(void)newest_notice();
	});
});
// clang-format on

DELUGE_SPEC(note_readout_spec, note_readout_service)
