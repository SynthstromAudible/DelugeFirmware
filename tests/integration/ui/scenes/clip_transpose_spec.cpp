/// @file
/// @brief `bind::ClipEdits::transpose_screen`: the host's port on the live instrument clip view's synth song, each
///        transpose's rows, notes and undo step asserted on literal values; and the clip view's X-held vertical turn
///        asserted to reach the port through a recording fake. The comparison of the gesture with legacy is the frozen
///        oracle's (`clip_note_edits_differential_spec`'s transpose cases).
///
/// The synth song is in C major, a square 24 ticks, the screen 384: its rows are pitches 62 (notes at 48, 72 and 336,
/// velocity 60), 65 (120 and 288, velocity 80) and 69 (216, velocity 100).

#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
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
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "project/iterance.h"
#include "project/note_probability.h"

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/note_expression.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "modulation/action/action_type.h"
#include "project/note_address.h"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/ports.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace mpe = deluge::ui::test::note_expression;
namespace project = deluge::project;
using deluge::ui::scenes::spec::RecordingClipEdits;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

/// @brief The synth song's screen, in ticks.
constexpr int32_t kScreen = 384;

/// @brief The current clip.
project::ClipAddress current_clip() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

/// @return The notes on the current clip's row at @p pitch, each `pos/velocity`; none without the row.
std::vector<std::string> notes_at(int32_t pitch) {
	std::vector<std::string> out;
	if (const NoteRow* row = getCurrentInstrumentClip()->getNoteRowForYNote(pitch)) {
		for (const Note& note : row->notes) {
			out.push_back(std::format("{}/{}", note.pos, note.velocity));
		}
	}
	return out;
}

/// @brief A note at @p pos on the current clip's row at @p pitch (made if none), outside any undo step.
void add_note_at(int32_t pitch, int32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* clip = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithNoteRow* row = getCurrentInstrumentClip()->getOrCreateNoteRowForYNote(pitch, clip);
	(void)row->getNoteRow()->attemptNoteAdd(pos, 24, 40, project::kProbabilityValueCount, project::Iterance{},
	                                        std::to_underlying(project::FillMode::OFF), row);
}

/// @brief The current clip's row at @p pitch, by its address; an empty address with none.
project::NoteRowAddress row_of_pitch(int32_t pitch) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowForYNote(pitch);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @return The newest undo step's type, as a number; none for an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @brief The note-edit step type, as a number.
const std::optional<int32_t> kNoteEditStep{static_cast<int32_t>(ActionType::NOTE_EDIT)};

/// @brief One transpose of the current clip's notes in [@p start, @p end) through the port.
bool transpose(int32_t start, int32_t end, int8_t offset, bool in_octave = false) {
	return deluge::gui::shell_host::clip_edits().transpose_screen(current_clip(), start, end, offset, in_octave);
}

/// @brief The instrument clip scene's clip edits sent to @p fake while it lives.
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

} // namespace

// clang-format off
describe clip_transpose_group("scenes::bind ClipEdits::transpose_screen, the host's port over the clip view's "
                              "screen transpose", $ {
	it("moves every row's screen notes a step up the key, in one NOTE_EDIT step the undo takes away", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		expect(transpose(0, kScreen, 1)).to_be_true();

		expect(notes_at(62)).to_equal(std::vector<std::string>{});
		expect(notes_at(64)).to_equal(std::vector<std::string>{"48/60", "72/60", "336/60"});
		expect(notes_at(65)).to_equal(std::vector<std::string>{});
		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/80", "288/80"});
		expect(notes_at(71)).to_equal(std::vector<std::string>{"216/100"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNoteEditStep);

		(void)actionLogger.undo();
		expect(notes_at(62)).to_equal(std::vector<std::string>{"48/60", "72/60", "336/60"});
		expect(notes_at(65)).to_equal(std::vector<std::string>{"120/80", "288/80"});
		expect(notes_at(69)).to_equal(std::vector<std::string>{"216/100"});
		expect(notes_at(64)).to_equal(std::vector<std::string>{});
	});

	it("carries each moved note's MPE to its new row", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		mpe::set_expression(row_of_pitch(65), mpe::kPressure, 120, 24, mpe::stored(300));

		expect(transpose(0, kScreen, 1)).to_be_true();

		expect(mpe::expression_at(row_of_pitch(67), mpe::kPressure, 120)).to_equal(mpe::stored(300));
	});

	it("moves only the notes starting on the screen, and a step down for a turn down", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		expect(transpose(0, 200, -1)).to_be_true();

		expect(notes_at(60)).to_equal(std::vector<std::string>{"48/60", "72/60"});
		expect(notes_at(62)).to_equal(std::vector<std::string>{"336/60"});
		expect(notes_at(64)).to_equal(std::vector<std::string>{"120/80"});
		expect(notes_at(65)).to_equal(std::vector<std::string>{"288/80"});
		expect(notes_at(69)).to_equal(std::vector<std::string>{"216/100"});
	});

	it("wraps within the octave with the vertical encoder pressed too", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		(void)transpose(0, kScreen, 1);

		expect(transpose(0, kScreen, 1, /*in_octave=*/true)).to_be_true();

		expect(notes_at(60)).to_equal(std::vector<std::string>{"216/100"});
		expect(notes_at(65)).to_equal(std::vector<std::string>{"48/60", "72/60", "336/60"});
		expect(notes_at(69)).to_equal(std::vector<std::string>{"120/80", "288/80"});
		expect(notes_at(71)).to_equal(std::vector<std::string>{});
	});

	it("keeps an accidental beside the in-scale row it shows on", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		deluge::ui::test::clip_note::prepare_scale_synth(); // a note at 168 on pitch 63, beside 62

		expect(transpose(0, kScreen, 1)).to_be_true();

		expect(notes_at(64)).to_equal(std::vector<std::string>{"48/60", "72/60", "336/60"});
		expect(notes_at(65)).to_equal(std::vector<std::string>{"168/90"});
		expect(notes_at(67)).to_equal(std::vector<std::string>{"120/80", "288/80"});
	});

	it("moves nothing, opening no step, when a row with a screen note would leave the range", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		// The highest row a synth plays: one whose step up sounds above 127 through its lowest oscillator transpose
		auto* const sound = static_cast<SoundInstrument*>(getCurrentInstrumentClip()->output);
		const int32_t top = 127 - sound->getMinOscTranspose();
		add_note_at(top, 0);
		const std::string before = ne::model_digest();

		expect(transpose(0, kScreen, 1)).to_be_false();

		expect(ne::model_digest()).to_equal(before);
		expect(ne::undo_steps()).to_equal(0);
	});

	it("refuses a kit clip", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const std::string before = ne::model_digest();

		expect(transpose(0, kScreen, 1)).to_be_false();

		expect(ne::model_digest()).to_equal(before);
	});

	it("sends the clip view's X-held vertical turns to the port, the screen's ticks and the octave with Y held", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		RecordingClipEdits fake;
		const Routed routed{fake};

		run.feed({Step::press(ButtonId::XEnc, true), Step::turn(EncoderRole::Vertical, 1),
		          Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Vertical, -1),
		          Step::press(ButtonId::YEnc, false), Step::press(ButtonId::XEnc, false)});

		const int32_t clip = current_clip().clip_id;
		expect(fake.calls).to_equal(std::vector<std::string>{std::format("transpose_screen {} 0-384 +1", clip),
		                                                     std::format("transpose_screen {} 0-384 -1 octave", clip)});
	});
});
// clang-format on

DELUGE_SPEC(clip_transpose_spec, clip_transpose_group)
