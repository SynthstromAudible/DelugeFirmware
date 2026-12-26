/// @file
/// @brief `bind::ClipEdits::quantize`: the host's port on the live instrument clip view's synth song, each turn's
///        notes, answer and undo step asserted on literal values; and the tempo encoder's quantize arm asserted to
///        reach the port through a recording fake, the view asking to repaint the pad rows of the rows the port
///        answers.
///
/// The synth song's rows r1, r2 and r3 are on pad rows 1, 3 and 5, a square 24 ticks: r1 has notes at 48, 72 and 336,
/// r2 at 120 and 288, r3 at 216, all on the grid. The examples move r2's first note to 125 and r3's to 211 first.

#include "board_layout.hpp"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_runtime.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"

#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/ports.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using deluge::ui::scenes::spec::RecordingClipEdits;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The synth song's square, in ticks.
constexpr uint32_t kSquare = 24;

/// @brief The current clip.
project::ClipAddress current_clip() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

/// @brief The row on pad row @p y of the current clip.
NoteRow& row_at(uint8_t y) {
	return *getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
}

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	return deluge::bridge::address_of(*getCurrentInstrumentClip(), row_at(y)).value_or(project::NoteRowAddress{});
}

/// @return @p rows, each as the fakes describe a row.
std::vector<std::string> names(const std::vector<project::NoteRowAddress>& rows) {
	std::vector<std::string> out;
	for (const project::NoteRowAddress& row : rows) {
		out.push_back(deluge::ui::scenes::spec::describe(project::RowAddress{row}));
	}
	return out;
}

/// @return The positions of the notes of the row on pad row @p y.
std::vector<int32_t> positions(uint8_t y) {
	std::vector<int32_t> out;
	for (const Note& note : row_at(y).notes()) {
		out.push_back(note.pos);
	}
	return out;
}

/// @brief r2's first note to 125 and r3's to 211, off the grid.
void nudge_off_grid() {
	row_at(3).write_notes()[0].pos = 125;
	row_at(5).write_notes()[0].pos = 211;
}

/// @return The newest undo step's type, as a number; none for an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @brief The quantize step type, as a number.
const std::optional<int32_t> kNudgeStep{static_cast<int32_t>(ActionType::NOTE_NUDGE)};

/// @brief One turn of the gesture over @p rows (none: every row) at @p amount tenths.
std::vector<project::NoteRowAddress> turn(std::optional<std::span<const project::NoteRowAddress>> rows, int8_t amount) {
	return deluge::gui::shell_host::clip_edits().quantize(current_clip(), rows, amount, kSquare);
}

/// @brief The instrument clip scene's quantize turns sent to @p fake while it lives.
struct Routed {
	deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	explicit Routed(RecordingClipEdits& fake) {
		ports.clip_edits = &fake;
		deluge::gui::shell_host::route_clip_edits(&fake); // the host's drum creator edits through the routing
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	~Routed() {
		deluge::gui::shell_host::route_clip_edits(nullptr);
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::gui::shell_host::host_ports());
	}
	Routed(const Routed&) = delete;
	Routed& operator=(const Routed&) = delete;
};

/// @brief The quantize feature on while it lives, as it was found after.
struct QuantizeOn {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	QuantizeOn() {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
		                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
	}
	~QuantizeOn() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
	QuantizeOn(const QuantizeOn&) = delete;
	QuantizeOn& operator=(const QuantizeOn&) = delete;
};

} // namespace

// clang-format off
describe clip_quantize_group("scenes::bind ClipEdits::quantize, the host's port over the clip view's "
                             "quantize turns", $ {
	it("puts every row's notes on the grid, answering the rows it moved, in one step the undo takes away", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		nudge_off_grid();

		const std::vector<project::NoteRowAddress> changed = turn(std::nullopt, 10);

		expect(positions(1)).to_equal(std::vector<int32_t>{48, 72, 336});
		expect(positions(3)).to_equal(std::vector<int32_t>{120, 288});
		expect(positions(5)).to_equal(std::vector<int32_t>{216});
		expect(names(changed)).to_equal(names({address_at(3), address_at(5)}));
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNudgeStep);

		(void)actionLogger.undo();
		expect(positions(3)).to_equal(std::vector<int32_t>{125, 288});
		expect(positions(5)).to_equal(std::vector<int32_t>{211});
	});

	it("measures each turn from the notes before the gesture's first, its turns one step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		nudge_off_grid();
		const std::vector<project::NoteRowAddress> r2{address_at(3)};

		// Half way from 125 to 120: -5 * 5 / 10, toward zero
		expect(names(turn(r2, 5))).to_equal(names(r2));
		expect(positions(3)).to_equal(std::vector<int32_t>{123, 288});
		expect(names(turn(r2, 10))).to_equal(names(r2));
		expect(positions(3)).to_equal(std::vector<int32_t>{120, 288});
		// Back to half way, from 125 again rather than from 120
		expect(names(turn(r2, 5))).to_equal(names(r2));
		expect(positions(3)).to_equal(std::vector<int32_t>{123, 288});
		expect(positions(5)).to_equal(std::vector<int32_t>{211});
		expect(ne::undo_steps()).to_equal(1);

		(void)actionLogger.undo();
		expect(positions(3)).to_equal(std::vector<int32_t>{125, 288});
	});

	it("answers nothing for a turn that moves no note", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		nudge_off_grid();
		const std::vector<project::NoteRowAddress> r2{address_at(3)};

		// A tenth of 5 ticks is no tick
		expect(names(turn(r2, 1))).to_equal(std::vector<std::string>{});
		expect(positions(3)).to_equal(std::vector<int32_t>{125, 288});
	});

	it("files the step of a turn that reaches notes and moves none, which BACK then takes, as main does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::vector<project::NoteRowAddress> r2{address_at(3)};

		// Its notes on the grid already: the turn reaches them and moves none
		expect(names(turn(r2, 10))).to_equal(std::vector<std::string>{});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNudgeStep);
	});

	it("puts back a row an earlier turn reached and this one does not, answering it", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		nudge_off_grid();
		const std::vector<project::NoteRowAddress> r2{address_at(3)};
		const std::vector<project::NoteRowAddress> r3{address_at(5)};

		(void)turn(r2, 10);
		const std::vector<project::NoteRowAddress> changed = turn(r3, 10);

		expect(positions(3)).to_equal(std::vector<int32_t>{125, 288});
		expect(positions(5)).to_equal(std::vector<int32_t>{216});
		expect(names(changed)).to_equal(names({address_at(3), address_at(5)}));
		expect(ne::undo_steps()).to_equal(1);
	});

	it("files one empty step for turns that reach no notes, as main does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::vector<project::NoteRowAddress> none;

		expect(names(turn(none, 3))).to_equal(std::vector<std::string>{});
		expect(names(turn(none, 4))).to_equal(std::vector<std::string>{});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNudgeStep);
		int32_t records = 0;
		for (const Consequence* c = actionLogger.firstAction[BEFORE]->firstConsequence; c != nullptr; c = c->next) {
			records++;
		}
		expect(records).to_equal(0);
	});

	it("sends the tempo encoder's turns with an audition held to the port, the held row and the running amount", _ {
		const QuantizeOn quantize;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		RecordingClipEdits fake;
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, 3, true), Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1),
		          Step::turn(EncoderRole::Tempo, 1)});

		const std::string r2 = deluge::ui::scenes::spec::describe(project::RowAddress{address_at(3)});
		expect(fake.calls).to_equal(std::vector<std::string>{
		    std::format("quantize {} {} +1 24", current_clip().clip_id, r2),
		    std::format("quantize {} {} +2 24", current_clip().clip_id, r2)});
	});

	it("sends quantize-all for every row with the tempo encoder pressed, and repaints the grid for the rows "
	   "answered", _ {
		const QuantizeOn quantize;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		RecordingClipEdits fake;
		fake.quantized = {address_at(1), address_at(5)};
		const Routed routed{fake};

		run.feed({Step::pad(kAudition, 3, true), Step::press(ButtonId::TempoEnc, true),
		          Step::turn(EncoderRole::Tempo, 1)});
		const uint32_t renders = deluge::gui::ui::shellRuntime().shell().grid_renders();
		run.feed({Step::turn(EncoderRole::Tempo, 1)});

		expect(fake.calls).to_equal(
		    std::vector<std::string>{std::format("quantize {} all +1 24", current_clip().clip_id)});
		// The scene draws the whole grid from the model, so the answered rows are in the grid it draws after the turn.
		expect(deluge::gui::ui::shellRuntime().shell().grid_renders()).not_().to_equal(renders);
	});
});
// clang-format on

DELUGE_SPEC(clip_quantize_spec, clip_quantize_group)
