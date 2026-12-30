/// @file
/// @brief The host's pattern loader through its port: a visit's undo action, a preview and a paste into the clip, a
///        paste replacing the one before it, a scroll over the clip, without overwriting and without scaling (a drum's
///        row alone on a drum's visit), undoing the visit, and a file that is not a pattern. On
///        `tests/fixtures/card-pattern.card`, with real reads, which land inline: a spec never finishes booting, so a
///        read still out is the scene spec's, over the fake loader.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/drum/gate_drum.h"
#include "modulation/action/action_type.h"
#include "project/note.h"
#include "support/pattern_card.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "ports/instrument_clip_view.h"
#include "ports/pattern_load.h"
#include "storage/load/pattern_loader.h"
#include "ui/scenes/bind/ports/pattern_load.h"

#include <cstdint>
#include <optional>
#include <string>

#include "definitions_cxx.hpp"
#include "modulation/action/action_type.h"
#include <expected>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::spec::PopupCapture;

/// @brief Run the pattern read until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::patternLoader.inFlight(); ++i) {
		deluge::storage::load::patternLoader.routine();
	}
}

/// @brief A synth song holding one note of its own over the clip view, the loader bound to its melodic row and begun;
///        current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	bind::PatternLoad& port = deluge::ports::pattern_load();
	explicit Scope(bind::PasteMode mode = bind::PasteMode::Plain) {
		fx::write_card();
		fx::make_current(song.song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		fx::add_note(song.clip, 62, fx::kOwnNotePos, 12);
		actionLogger.deleteAllLogs();
		deluge::ports::bind_pattern_load(bind::PatternRow::Melodic, mode);
		port.begin();
	}
	~Scope() {
		run_out();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		fx::make_current(saved);
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	[[nodiscard]] std::string notes() const { return fx::notes_of(song.clip); }
};

constexpr const char* kPat000 = "PATTERNS/MELODIC/PAT000.XML";
constexpr const char* kPat001 = "PATTERNS/MELODIC/PAT001.XML";

/// @return The undo log's newest action, or -1 for none.
int undo_top() {
	const Action* const top = actionLogger.firstAction[BEFORE];
	return top != nullptr ? static_cast<int>(top->type) : -1;
}

} // namespace

// clang-format off
describe pattern_load_port("the host's pattern loader", $ {
	it("opens a pattern paste action as the visit begins", _ {
		Scope scope;
		expect(undo_top()).to_equal(static_cast<int>(ActionType::PATTERN_PASTE));
	});

	it("previews a pattern into the clip and says so once, as a preview with no error", _ {
		Scope scope;
		const std::string own = scope.notes();
		scope.port.preview(kPat000);
		run_out();
		expect(scope.notes()).not_().to_equal(own);
		const std::optional<bind::PatternOutcome> out = scope.port.take_outcome();
		expect(out.has_value()).to_be_true();
		expect(out->preview).to_be_true();
		expect(out->error.has_value()).to_be_false();
		expect(scope.port.take_outcome().has_value()).to_be_false();
	});

	it("pastes over the paste before it, so the newest pattern is the one kept", _ {
		Scope scope;
		scope.port.paste(kPat001);
		run_out();
		const std::string alone = scope.notes();
		scope.port.paste(kPat000);
		run_out();
		scope.port.paste(kPat001);
		run_out();
		expect(scope.notes()).to_equal(alone);
	});

	it("undoes the whole visit, putting the clip's own notes back", _ {
		Scope scope;
		const std::string own = scope.notes();
		scope.port.preview(kPat000);
		run_out();
		scope.port.undo_all();
		expect(scope.notes()).to_equal(own);
	});

	it("ends a file that is not a pattern with its own error, shown, and leaves the clip alone", _ {
		Scope scope;
		const std::string own = scope.notes();
		PopupCapture popups;
		scope.port.preview("PATTERNS/MELODIC/ZBROKEN.XML");
		run_out();
		const std::optional<bind::PatternOutcome> out = scope.port.take_outcome();
		expect(out.has_value()).to_be_true();
		expect(out->error.has_value()).to_be_true();
		expect(out->error.value_or(0)).not_().to_equal(int16_t{0});
		// The read's own error: `main` shows the error code for no error.
		bool shown = false;
		for (const auto& e : popups.events()) {
			shown = shown || (e.kind == deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE && e.text != "0");
		}
		expect(shown).to_be_true();
		expect(scope.notes()).to_equal(own);
	});

	it("leaves the paste in place on a scroll when pasting over the clip", _ {
		Scope scope;
		scope.port.paste(kPat000);
		run_out();
		const std::string pasted = scope.notes();
		scope.port.scrolled();
		expect(scope.notes()).to_equal(pasted);
	});

	it("undoes the last paste on a scroll without overwriting, keeping the clip's own notes", _ {
		Scope scope{bind::PasteMode::NoOverwrite};
		const std::string own = scope.notes();
		scope.port.paste(kPat000);
		run_out();
		expect(scope.notes()).not_().to_equal(own);
		scope.port.scrolled();
		expect(scope.notes()).to_equal(own);
		expect(undo_top()).to_equal(static_cast<int>(ActionType::PATTERN_PASTE));
	});

	it("clears the clip as a visit without scaling begins and on each scroll; undoing the visit puts it back", _ {
		std::string own;
		{
			Scope probe;
			own = probe.notes();
		}
		Scope scope{bind::PasteMode::NoScaling};
		expect(scope.notes()).to_equal(std::string{"-"});
		scope.port.preview(kPat000);
		run_out();
		expect(scope.notes()).not_().to_equal(std::string{"-"});
		scope.port.scrolled();
		expect(scope.notes()).to_equal(std::string{"-"});
		scope.port.undo_all();
		expect(scope.notes()).to_equal(own);
	});

	it("clears only the selected drum's row on a drum's visit without scaling", _ {
		fx::SongFixture kit = fx::make_kit_song();
		Song* const saved = currentSong;
		fx::write_card();
		fx::make_current(kit.song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)fx::add_drum<GateDrum>(kit);
		(void)fx::add_drum<GateDrum>(kit); // selected
		for (NoteRow& row : kit.clip->noteRows) {
			const auto i = row.write_notes().insert_sorted(0);
			row.write_notes()[*i] = deluge::project::new_note(row.notes()[*i].pos, 12, static_cast<uint8_t>(64));
		}
		actionLogger.deleteAllLogs();
		deluge::ports::bind_pattern_load(bind::PatternRow::Drum, bind::PasteMode::NoScaling);
		deluge::ports::pattern_load().begin();
		expect(static_cast<int>(kit.clip->noteRows[0].notes().size())).to_equal(1);
		expect(static_cast<int>(kit.clip->noteRows[1].notes().size())).to_equal(0);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		fx::make_current(saved);
	});

	it("answers the paste mode and row it was bound to", _ {
		Scope scope{bind::PasteMode::NoScaling};
		expect(static_cast<int>(scope.port.mode())).to_equal(static_cast<int>(bind::PasteMode::NoScaling));
		expect(static_cast<int>(scope.port.row())).to_equal(static_cast<int>(bind::PatternRow::Melodic));
	});
});
// clang-format on

DELUGE_SPEC(pattern_load_port_spec, pattern_load_port)
