/// @file
/// @brief `bind::RootViews::to_automation(AutomationEntry)` and `to_instrument_clip()` through the host, each compared
///        with the legacy view's own gesture on a copy of the song (`ne::TwinRun`); and the automation view's param
///        editor going back to its overview inside the kit's drum change, whoever changed the drum.
///
/// The synth song's rows with notes are on pad rows 1, 3 and 5 (`ne::kNoteRows`). The kit song's three drums are on
/// pad rows 0 to 2.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/shell_host.h"
#include "ui/scenes/bind/ports/root_views.h"

#include "definitions_cxx.hpp"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"

#include "fakes.h"

#include "cppspec.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::scenes::bind::AutomationEntry;
using deluge::ui::scenes::bind::ShortcutPad;
using deluge::ui::shell::ButtonId;
using diff::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief The automation overview's pad for the low-pass filter's frequency.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief The synth song's pad row with notes the auditions hold.
constexpr uint8_t kRow = 3;
/// @brief When each frame compared is read, the same in both runs of a twin.
constexpr uint32_t kFrameMs = 2000;

/// @brief The root views' request performed as the shell performs it, after its tick.
void dispatched() {
	deluge::gui::shell_host::dispatchRootViewOpens();
}

/// @brief The note-editing state, the clip's last selected shortcut and the automation view's editor kind.
std::string entry_state() {
	const Clip* clip = getCurrentClip();
	return std::format("{} | shortcut={},{} type={}", ne::ui_digest(), clip->lastSelectedParamShortcutX,
	                   clip->lastSelectedParamShortcutY, static_cast<int32_t>(automationView.automationParamType));
}

/// @brief The pads and the display at `kFrameMs`, which one run of a twin compares with the other's.
diff::Frame frame_of(ne::TwinRun& run) {
	return run.live.frame(kFrameMs);
}

/// @brief Whether @p a and @p b show the same pads, display, popups and state.
bool same(const diff::Frame& a, const diff::Frame& b) {
	return diff::first_difference(a, b, {}).empty();
}

/// @brief Pad row @p y's drum on the current kit clip.
Drum* drum_on_row(uint8_t y) {
	const NoteRow* row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? row->drum : nullptr;
}

/// @brief @p drum selected on the current kit as a MIDI note's selection makes it (`Kit::possiblySetSelectedDrum…`):
///        not through either view's handlers.
void select_drum_from_outside(Drum* drum) {
	deluge::gui::views::clip_set_selected_drum(drum, true, static_cast<Kit*>(getCurrentClip()->output));
}

/// @brief The automation view's editor as the digest names it: `n` note, `p` param, `o` overview, `-` not the root.
char editor() {
	if (getRootUI() != &automationView) {
		return '-';
	}
	return automationView.inNoteEditor() ? 'n' : automationView.inAutomationEditor() ? 'p' : 'o';
}

} // namespace

// clang-format off
describe automation_entry_group("scenes::bind RootViews, the clip views' switches to each other through the host", $ {
	it("opens the note editor on velocity at the shortcut, the audition held, as the shortcut pad with it does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		run.feed({Step::pad(kShortcutX, kShortcutY, true)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin({Step::pad(kAudition, kRow, true)});
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::NOTE_VELOCITY,
		     .velocity_shortcut = ShortcutPad{.x = kShortcutX, .y = kShortcutY}});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		dispatched();

		expect(legacy).to_contain(std::string{"root=t"});
		expect(editor()).to_equal('n');
		expect(static_cast<int32_t>(automationView.automationParamType))
		    .to_equal(static_cast<int32_t>(AutomationParamType::NOTE_VELOCITY));
		expect(getCurrentClip()->lastSelectedParamShortcutX).to_equal(int32_t{kShortcutX});
		expect(getCurrentClip()->lastSelectedParamShortcutY).to_equal(int32_t{kShortcutY});
		expect(deluge::gui::ui::note_edit::row_auditioned(kRow)).to_be_true();
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	it("refuses the note editor for a kit under affect-entire and stays on the clip view, as the shortcut pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT_AFFECT_ENTIRE};
		run.begin({Step::pad(kAudition, 1, true)});
		run.feed({Step::pad(kShortcutX, kShortcutY, true)});
		const std::string legacy = entry_state();

		run.begin({Step::pad(kAudition, 1, true)});
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::NOTE_VELOCITY,
		     .velocity_shortcut = ShortcutPad{.x = kShortcutX, .y = kShortcutY}});
		dispatched();

		expect(legacy).to_contain(std::string{"root=i"});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		expect(entry_state()).to_equal(legacy);
	});

	it("opens the automation view as CLIP does for AutomationEntry{}", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin();
		deluge::gui::shell_host::root_views().to_automation(AutomationEntry{});
		dispatched();

		expect(legacy).to_contain(std::string{"root=t"});
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	it("opens the instrument clip view from the automation view as CLIP there does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin();
		expect(ne::ui_letter(getRootUI())).to_equal('t');
		deluge::gui::shell_host::root_views().to_instrument_clip();
		dispatched();

		expect(legacy).to_contain(std::string{"root=i"});
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	it("forgets an entry asked for and not yet performed when the UIs are taken down", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		deluge::gui::shell_host::root_views().to_automation(AutomationEntry{.mode = AutomationEntry::Mode::NOTE_VELOCITY});
		deluge::gui::shell_host::forgetRootViewOpens();
		dispatched();
		expect(ne::ui_letter(getRootUI())).to_equal('i');
	});

	it("sends the param editor back to its overview on the frame another audition pad selects another drum", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		run.feed({Step::pad(kAudition, 2, true)});
		expect(editor()).to_equal('o');
		expect(reinterpret_cast<std::uintptr_t>(static_cast<const Kit*>(getCurrentClip()->output)->selected_drum()))
		    .to_equal(reinterpret_cast<std::uintptr_t>(drum_on_row(2)));
	});

	it("sends the param editor back to its overview as a drum is selected from outside, the selected row kept", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		const uint8_t selected = deluge::gui::views::clip_selected_row_y();
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('o');
		// The session's selected row is the audition's, not the drum's.
		expect(deluge::gui::views::clip_selected_row_y()).to_equal(selected);
	});

	it("keeps the param editor when the same drum is selected again, or with affect-entire on", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		select_drum_from_outside(drum_on_row(0));
		expect(editor()).to_equal('p');

		ne::TwinRun entire{ne::SongKind::KIT_AFFECT_ENTIRE};
		entire.rig.start = ne::Start::AUTOMATION;
		entire.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		              Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('p');
	});

	it("keeps the note editor when the drum is selected from outside", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 1, true), Step::pad(kShortcutX, kShortcutY, true),
		           Step::pad(kShortcutX, kShortcutY, false), Step::pad(kAudition, 1, false)});
		expect(editor()).to_equal('n');
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('n');
	});

	it("keeps the param editor for a drum selected while the clip view was the root, once CLIP comes back", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false), Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		run.feed({Step::pad(kAudition, 2, true), Step::pad(kAudition, 2, false), Step::press(ButtonId::Clip, true),
		          Step::press(ButtonId::Clip, false)});
		(void)frame_of(run);
		expect(editor()).to_equal('p');
	});

	it("records each entry's departures from CLIP's arm on the recording fake", _ {
		deluge::ui::scenes::bind::test::RecordingRootViews fake;
		fake.to_automation(AutomationEntry{});
		fake.to_automation({.from = AutomationEntry::From::ARRANGEMENT});
		fake.to_automation({.mode = AutomationEntry::Mode::OVERVIEW});
		fake.to_automation({.mode = AutomationEntry::Mode::NOTE_VELOCITY, .velocity_shortcut = ShortcutPad{.x = 15, .y = 1}});
		expect(fake.calls).to_equal(std::vector<std::string>{"automation", "automation arrangement",
		                                                     "automation overview", "automation velocity 15 1"});
	});
});
// clang-format on

DELUGE_SPEC(automation_entry_spec, automation_entry_group)
