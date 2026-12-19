#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/services/note_code_notice.h"

#include "base/notify/notice_queue.h"
#include "project/drum_type.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace notify = deluge::base::notify;
using deluge::ui::scenes::bind::DrumShown;
using deluge::ui::scenes::bind::NoteShown;
using deluge::ui::scenes::bind::ShownNote;
using deluge::ui::scenes::services::note_code_text;
using deluge::ui::scenes::services::NoteEditSession;
using deluge::ui::scenes::services::show_shown;

namespace {
/// @brief Every notice the queue holds, oldest first, the queue emptied.
std::vector<notify::Notice> take_notices() {
	std::vector<notify::Notice> out;
	notify::Notice n{};
	while (notify::notices().pop(n)) {
		out.push_back(n);
	}
	return out;
}
} // namespace

// clang-format off
describe note_code_notice("services::show_shown", $ {
	it("spells a note as the song does, with its octave: middle C is C3", _ {
		expect(note_code_text({.note_code = 60, .sharps = true})).to_equal(std::string{"C3"});
		expect(note_code_text({.note_code = 61, .sharps = true})).to_equal(std::string{"C#3"});
		expect(note_code_text({.note_code = 61, .sharps = false})).to_equal(std::string{"D\x81" "3"});
		expect(note_code_text({.note_code = 0, .sharps = true})).to_equal(std::string{"C-2"});
		expect(note_code_text({.note_code = -1, .sharps = true})).to_equal(std::string{"B-3"});
	});

	it("names a note in a popup that times out, owned by the readout", _ {
		(void)take_notices();
		NoteEditSession r;
		show_shown(r, ShownNote{NoteShown{.note_code = 64, .sharps = true}});
		const std::vector<notify::Notice> raised = take_notices();
		expect(raised.size()).to_equal(size_t{1});
		expect(std::string{raised[0].text}).to_equal(std::string{"E3"});
		expect(raised[0].persistent).to_be_false();
		expect(r.readout().up()).to_be_true();
	});

	it("names a drum in a popup that stays, and flashes a MIDI drum's LED", _ {
		(void)take_notices();
		NoteEditSession r;
		show_shown(r, ShownNote{DrumShown{.name = "KICK", .type = deluge::project::DrumType::MIDI}});
		const std::vector<notify::Notice> raised = take_notices();
		expect(raised.size()).to_equal(size_t{1});
		expect(std::string{raised[0].text}).to_equal(std::string{"KICK"});
		expect(raised[0].persistent).to_be_true();
		expect(r.readout().up()).to_be_true();
		expect(r.drum_alert().lit(0)).to_be_true(); // a MIDI drum flashes its LED
	});

	it("raises nothing for nothing to name", _ {
		(void)take_notices();
		NoteEditSession r;
		show_shown(r, std::nullopt);
		expect(take_notices().empty()).to_be_true();
		expect(r.readout().up()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(note_code_notice_spec, note_code_notice)
