/// @file
/// @brief `bind::ClipCommands`: the host's port against the live instrument clip view, each command compared with the
///        same command run through the view's own buttons, pads and encoders on a copy of the song (`ne::TwinRun`);
///        and the automation view's calls, which reach the port through `shell_host/clip_commands.h`, recorded on the
///        fake.
///
/// The synth song's rows with notes are on pad rows 1, 3 and 5 (`ne::kNoteRows`). The kit song's three drums are on
/// pad rows 0 to 2.

#include "board_layout.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/clip_commands.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/ui.h"
#include "gui/ui/undo_navigation.h"
#include "gui/ui/undo_record.h"
#include "gui/views/automation_root.h"
#include "model/edits/scale_change_request.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/mapping_table.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "support/scale_presets.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/save/save_scene.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/change_scale.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "ui/scenes/services/midi_learn.h"

#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <stdio.h>
#include <string>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/mapping_table.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstdint>

#include "support/test_paths.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using deluge::ui::scenes::services::LearnKind;
using deluge::ui::scenes::services::LearnTarget;
using deluge::ui::scenes::spec::RecordingClipCommands;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The mute column.
constexpr uint8_t kMute = kDisplayWidth;
/// @brief The synth song's pad row whose row has notes at squares 2, 3 and 14.
constexpr uint8_t kRow = 1;

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @brief The current clip.
project::ClipAddress current_clip() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

/// @brief The song and the clip's vertical scroll.
std::string song_and_scroll() {
	return std::format("{} | yScroll={}", ne::model_digest(), getCurrentInstrumentClip()->yScroll);
}

/// @brief What MIDI learn holds: the kind pressed, and whether it is pad row @p y's drum's mute command.
std::string learning_mute_of(uint8_t y) {
	const NoteRow* row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	const LearnTarget& held = deluge::gui::ui::sharedMidiLearn().pressed();
	const bool mute = row != nullptr && row->drum != nullptr && row->drum->id().has_value()
	                  && held.mapping == project::MappingTarget{project::DrumMuteTarget{*row->drum->id()}};
	return std::format("thing={} mute_of_row={}", static_cast<int32_t>(held.kind), mute);
}

/// @brief What MIDI learn holds: the kind pressed, and whether it is pad row @p y's drum's input.
std::string learning_input_of(uint8_t y) {
	const NoteRow* row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	const LearnTarget& held = deluge::gui::ui::sharedMidiLearn().pressed();
	const bool input = row != nullptr && row->drum != nullptr && row->drum->id().has_value()
	                   && held.mapping == project::MappingTarget{project::LaneInputTarget{*row->drum->id()}};
	return std::format("thing={} input_of_row={}", static_cast<int32_t>(held.kind), input);
}

/// @return The kind of thing MIDI learn holds, as its number.
int32_t learning_kind() {
	return static_cast<int32_t>(deluge::gui::ui::sharedMidiLearn().pressed().kind);
}

/// @brief The scene the guest shows on top, or none when the guest is not open.
std::string guest_top() {
	if (!isUIOpen(&shellHostUI)) {
		return "closed";
	}
	const auto kind = shellHostUI.shell().stack().input_top().kind();
	return std::format("kind={} save={}", static_cast<int32_t>(kind), kind == deluge::ui::scenes::save::kSaveSceneKind);
}

/// @brief The quantize feature on for one example, put back as it was when it ends.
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

/// @brief The clip commands of the instrument clip scene (the root) and the automation scene sent to @p fake for one
///        example, the host's ports put back when it ends: both scenes hold a copy of the host's ports with the fake in
///        it.
struct Routed {
	deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	explicit Routed(RecordingClipCommands& fake) {
		ports.clip_commands = &fake;
		deluge::ui::scenes::automation::automation_scene().set_ports(&ports);
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	~Routed() {
		deluge::ui::scenes::automation::automation_scene().set_ports(&deluge::gui::shell_host::host_ports());
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::gui::shell_host::host_ports());
	}
	Routed(const Routed&) = delete;
	Routed& operator=(const Routed&) = delete;
};

/// @brief The horizontal encoder pressed and let go until the clip is longer than @p length, at most three times: the
///        first press zooms to the whole clip when it is not shown whole; the next doubles it.
void press_until_doubled(ne::TwinRun& run, int32_t length) {
	for (int32_t i = 0; i < 3 && getCurrentInstrumentClip()->loopLength() == length; ++i) {
		run.feed({Step::press(ButtonId::XEnc, true), Step::press(ButtonId::XEnc, false)});
	}
}

/// @brief The kit's rows' colour offsets, bottom to top, then the song.
std::string row_colours_and_song() {
	std::string out = "colours=";
	for (const NoteRow& row : getCurrentInstrumentClip()->noteRows) {
		out += std::format("{} ", row.colourOffset());
	}
	return out + "| " + ne::model_digest();
}

/// @brief What the quantize release leaves: quantize's bit, the held auditions and the song.
std::string quantize_and_song() {
	return std::format("quantize={} held={} | {}", (currentUIMode & UI_MODE_QUANTIZE) != 0,
	                   deluge::gui::ui::note_edit::auditioned_count(), ne::model_digest());
}

/// @return The newest undo step's type, none with an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief The automation overview's pad for the low-pass filter's frequency, a synth's param.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;

} // namespace

// clang-format off
describe clip_commands_group("scenes::bind ClipCommands, the host's port over the clip screen's commands", $ {
	it("transposes the key by an octave in one scale-change step, the clip's scroll kept on the notes", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		expect(ne::model_digest()).to_contain(std::string{"[r1 y=1 p62 "});
		expect(getCurrentInstrumentClip()->yScroll).to_equal(35);

		expect(deluge::gui::shell_host::clip_commands().transpose_key(current_clip(), 1)).to_be_true();

		const std::string digest = ne::model_digest();
		expect(digest).to_contain(std::string{"[r1 y=1 p74 "});
		expect(digest).to_contain(std::string{"[r2 y=3 p77 "});
		expect(digest).to_contain(std::string{"[r3 y=5 p81 "});
		expect(getCurrentInstrumentClip()->yScroll).to_equal(42);
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::SCALE_CHANGE)});
	});

	// The nudge's step restores the scroll with the rows both ways: undone, the rows and the scroll as before; redone,
	// the rows and the scroll as the nudge left them, so the notes stay on pad rows 1, 3 and 5.
	it("keeps the notes on screen when a key nudge is undone and redone", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		expect(getCurrentInstrumentClip()->yScroll).to_equal(35);
		const std::string before = ne::model_digest();
		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Vertical, 1),
		          Step::press(ButtonId::YEnc, false)});
		const std::string nudged = ne::model_digest();
		expect(nudged).to_contain(std::string{"[r1 y=1 p74 "});
		expect(getCurrentInstrumentClip()->yScroll).to_equal(42);

		run.feed({Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false)});
		expect(ne::model_digest()).to_equal(before);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(35);

		run.feed({Step::press(ButtonId::Shift, true), Step::press(ButtonId::Back, true),
		          Step::press(ButtonId::Back, false), Step::press(ButtonId::Shift, false)});
		expect(ne::model_digest()).to_equal(nudged);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(42);
	});

	// A run of whole-clip shifts that comes back to its start keeps its step, as main's shift adds each turn to the
	// open step and never drops it.
	it("keeps the step of a whole-clip shift run back at its start", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());

		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Horizontal, 1)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).not_().to_equal(before);
		run.feed({Step::turn(EncoderRole::Horizontal, -1), Step::press(ButtonId::YEnc, false)});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::CLIP_HORIZONTAL_SHIFT)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
	});

	// Every scale change's step puts back, on redo, the key and the scroll the change left, so the rows show where they
	// did after the change.
	it("redoes a root change with the rows where the change left them", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{
		                                                     .root = 2, .clip_keeping_scroll = current_clip()}))
		    .to_equal(Error::NONE);
		const std::string changed = ne::model_digest();
		expect(changed).to_contain(std::string{"[r1 y=2 p62 "});
		expect(changed).to_contain(std::string{"[r2 y=4 p65 "});
		expect(changed).to_contain(std::string{"[r3 y=6 p69 "});

		actionLogger.revert(BEFORE);
		expect(ne::model_digest()).to_contain(std::string{"[r2 y=3 p65 "});
		actionLogger.revert(AFTER);

		expect(ne::model_digest()).to_equal(changed);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(35);
	});

	it("redoes a scale change with the rows and the scroll where the change left them", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		expect(deluge::edits::change_scale(*currentSong,
		                                   deluge::edits::scale::SetPresetScale{.scale = deluge::test::preset("pentatonicMinor")}))
		    .to_equal(Error::NONE);
		const std::string changed = ne::model_digest();
		expect(changed).to_contain(std::string{"[r1 y=0 p62 "});
		expect(changed).to_contain(std::string{"[r3 y=3 p69 "});
		expect(getCurrentInstrumentClip()->yScroll).to_equal(25);

		actionLogger.revert(BEFORE);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(35);
		actionLogger.revert(AFTER);

		expect(ne::model_digest()).to_equal(changed);
		expect(getCurrentInstrumentClip()->yScroll).to_equal(25);
	});

	// A held run sums its shifts into one step: +2 then −1 leaves the clip a square on, and one undo takes it back;
	// +2, −1, −1 comes back to the start and keeps the step.
	it("sums a multi-detent whole-clip shift run into one step, kept at its start", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = ne::clip_digest(*getCurrentInstrumentClip());
		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Horizontal, 1),
		          Step::press(ButtonId::YEnc, false)});
		const std::string one_on = ne::clip_digest(*getCurrentInstrumentClip());
		actionLogger.revert(BEFORE);
		actionLogger.deleteAllLogs();

		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Horizontal, 2),
		          Step::turn(EncoderRole::Horizontal, -1)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(one_on);
		expect(ne::undo_steps()).to_equal(1);
		run.feed({Step::turn(EncoderRole::Horizontal, -1), Step::press(ButtonId::YEnc, false)});

		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::CLIP_HORIZONTAL_SHIFT)});
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);

		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Horizontal, 2),
		          Step::turn(EncoderRole::Horizontal, -1), Step::press(ButtonId::YEnc, false)});
		actionLogger.revert(BEFORE);
		expect(ne::clip_digest(*getCurrentInstrumentClip())).to_equal(before);
	});

	it("leaves another clip's key alone", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string before = song_and_scroll();
		expect(deluge::gui::shell_host::clip_commands().transpose_key({.clip_id = current_clip().clip_id + 1000}, 1))
		    .to_be_false();
		expect(song_and_scroll()).to_equal(before);
	});

	it("opens the kit-row save browser for a kit row, SAVE's hold ended", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::press(ButtonId::Save, true)});
		expect(guest_top()).to_equal(std::string{"closed"});

		expect(deluge::gui::shell_host::clip_commands().save_kit_row(address_at(1))).to_be_true();

		expect(guest_top()).to_equal(std::format("kind={} save=true",
		                                         static_cast<int32_t>(deluge::ui::scenes::save::kSaveSceneKind)));
		expect(static_cast<uint32_t>(currentUIMode)).to_equal(static_cast<uint32_t>(UI_MODE_NONE));
	});

	it("saves no row of a melodic clip", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Save, true)});
		expect(deluge::gui::shell_host::clip_commands().save_kit_row(address_at(kRow))).to_be_false();
		expect(guest_top()).to_equal(std::string{"closed"});
	});

	it("arms a kit row's mute command in MIDI learn, and lets it go", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::press(ButtonId::Learn, true)});
		const std::string before = learning_mute_of(2);
		const project::NoteRowAddress row = address_at(2);

		deluge::gui::shell_host::clip_commands().learn_mute_pad(row, true);
		expect(learning_mute_of(2))
		    .to_equal(std::format("thing={} mute_of_row=true", static_cast<int32_t>(LearnKind::NOTEROW_MUTE)));
		deluge::gui::shell_host::clip_commands().learn_mute_pad(row, false);

		expect(before).to_equal(std::format("thing={} mute_of_row=false", static_cast<int32_t>(LearnKind::NONE)));
		expect(learning_mute_of(2)).to_equal(before);
	});

	it("arms no mute command for a melodic clip's row", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Learn, true)});
		deluge::gui::shell_host::clip_commands().learn_mute_pad(address_at(kRow), true);
		expect(learning_kind()).to_equal(static_cast<int32_t>(LearnKind::NONE));
	});

	it("arms a kit row's input in MIDI learn", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::press(ButtonId::Learn, true)});
		deluge::gui::shell_host::clip_commands().learn_audition_pad(address_at(1), true);
		expect(learning_input_of(1))
		    .to_equal(std::format("thing={} input_of_row=true", static_cast<int32_t>(LearnKind::DRUM_INPUT)));
	});

	it("arms a melodic clip's instrument input in MIDI learn whatever its row", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Learn, true)});
		deluge::gui::shell_host::clip_commands().learn_audition_pad(
		    project::PitchRow{.clip = project::ClipId{current_clip().clip_id}, .pitch = 60}, true);
		expect(learning_kind()).to_equal(static_cast<int32_t>(LearnKind::INSTRUMENT_INPUT));
	});

	it("doubles the clip, its notes repeated, in one clip-multiply step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t length = clip->loopLength();
		expect(ne::model_digest()).to_contain(std::string{"[r2 y=3 p65 prob=20 it=0 fill=0 dir=3 len=0 mute=0: "
		                                                  "120/24/80/20/0/0 288/24/80/20/0/0]"});
		const uint32_t zoom_before = currentSong->persistentView.xZoom[NAVIGATION_CLIP];

		expect(deluge::gui::shell_host::clip_commands().double_length(current_clip())).to_have_value();
		// The step's view after is the zoom the doubled clip is shown at, which a redo returns to
		const uint32_t zoom_after = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		expect(zoom_after).not_().to_equal(zoom_before);
		const deluge::gui::ui::UndoView* const view = deluge::gui::ui::undo_view(*actionLogger.firstAction[BEFORE]);
		expect(view).not_().to_be_null();
		if (view != nullptr) {
			expect(view->clip_x_zoom[AFTER]).to_equal(static_cast<int32_t>(zoom_after));
		}

		expect(clip->loopLength()).to_equal(length * 2);
		expect(ne::model_digest())
		    .to_contain(std::format("[r2 y=3 p65 prob=20 it=0 fill=0 dir=3 len=0 mute=0: 120/24/80/20/0/0 "
		                            "288/24/80/20/0/0 {}/24/80/20/0/0 {}/24/80/20/0/0]",
		                            120 + length, 288 + length));
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(std::optional{static_cast<int32_t>(ActionType::CLIP_MULTIPLY)});
	});

	it("ends quantize once no audition is held", _ {
		const QuantizeOn quantize;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1)});
		expect(currentUIMode & UI_MODE_QUANTIZE).not_().to_equal(0u);

		// the audition's own release is the caller's
		exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
		(void)deluge::gui::shell_host::auditions().press(
		    {.clip = deluge::gui::shell_host::current_audition_clip(), .y = kRow, .on = false, .silent = true});
		expect(deluge::gui::shell_host::clip_commands().stop_quantize(current_clip())).to_be_true();

		expect(currentUIMode & UI_MODE_QUANTIZE).to_equal(0u);
	});

	it("leaves quantize and the audition held while an audition is held", _ {
		const QuantizeOn quantize;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1)});
		const std::string before = ne::ui_digest();

		expect(deluge::gui::shell_host::clip_commands().stop_quantize(current_clip())).to_be_false();

		expect(currentUIMode & UI_MODE_QUANTIZE).not_().to_equal(0u);
		expect(deluge::gui::ui::note_edit::row_auditioned(kRow)).to_be_true();
		expect(ne::ui_digest()).to_equal(before);
	});

	it("receives the automation view's key transpose: SHIFT and the vertical encoder pressed and turned", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin();
		const Routed routed{fake};
		const std::string before = ne::model_digest();
		run.feed({Step::press(ButtonId::Shift, true), Step::press(ButtonId::YEnc, true),
		          Step::turn(EncoderRole::Vertical, -1)});

		expect(fake.calls).to_equal(
		    std::vector<std::string>{std::format("transpose_key {} -1", current_clip().clip_id)});
		expect(ne::model_digest()).to_equal(before);
	});

	it("receives the automation view's kit-row save: SAVE with an audition pad", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin();
		const Routed routed{fake};
		const project::NoteRowAddress row = address_at(1);
		run.feed({Step::press(ButtonId::Save, true), Step::pad(kAudition, 1, true)});

		expect(fake.calls).to_equal(std::vector<std::string>{
		    "save_kit_row " + deluge::ui::scenes::spec::describe(project::RowAddress{row})});
		expect(guest_top()).to_equal(std::string{"closed"});
	});

	it("shifts a held kit row's colour from the automation view as the clip view's SHIFT turn does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		const std::initializer_list<Step> gesture{Step::pad(kAudition, 1, true), Step::press(ButtonId::Shift, true),
		                                          Step::turn(EncoderRole::Vertical, 5)};
		run.begin();
		const std::string before = row_colours_and_song();
		run.feed(gesture);
		const std::string legacy = row_colours_and_song();

		run.rig.start = ne::Start::AUTOMATION;
		run.begin(gesture);

		expect(legacy).not_().to_equal(before);
		expect(row_colours_and_song()).to_equal(legacy);
	});

	it("arms and lets go a kit row's mute learn from the automation view as the clip view's mute pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::press(ButtonId::Learn, true), Step::pad(kMute, 2, true)});
		const std::string legacy_on = learning_mute_of(2);
		run.feed({Step::pad(kMute, 2, false)});
		const std::string legacy_off = learning_mute_of(2);

		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::press(ButtonId::Learn, true), Step::pad(kMute, 2, true)});
		const std::string automation_on = learning_mute_of(2);
		run.feed({Step::pad(kMute, 2, false)});

		expect(legacy_on).to_contain(std::string{"mute_of_row=true"});
		expect(automation_on).to_equal(legacy_on);
		expect(learning_mute_of(2)).to_equal(legacy_off);
	});

	it("arms and lets go a kit row's input learn from the automation view as the clip view's audition pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::press(ButtonId::Learn, true), Step::pad(kAudition, 1, true)});
		const std::string legacy_on = learning_input_of(1);
		run.feed({Step::pad(kAudition, 1, false)});
		const std::string legacy_off = learning_input_of(1);

		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::press(ButtonId::Learn, true), Step::pad(kAudition, 1, true)});
		const std::string automation_on = learning_input_of(1);
		run.feed({Step::pad(kAudition, 1, false)});

		expect(legacy_on).to_contain(std::string{"input_of_row=true"});
		expect(automation_on).to_equal(legacy_on);
		expect(learning_input_of(1)).to_equal(legacy_off);
	});

	it("ends quantize when the audition is let go in the automation note editor as in the clip view", _ {
		const QuantizeOn quantize;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1)});
		run.feed({Step::pad(kAudition, kRow, false)});
		const std::string legacy = quantize_and_song();

		// the velocity shortcut takes the held audition into the automation view's note editor
		run.begin({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1),
		           Step::pad(kShortcutX, kShortcutY, true), Step::pad(kShortcutX, kShortcutY, false)});
		expect(ne::ui_letter(getRootUI())).to_equal('t');
		expect(automation_in_note_editor()).to_be_true();
		expect(currentUIMode & UI_MODE_QUANTIZE).not_().to_equal(0u);
		run.feed({Step::pad(kAudition, kRow, false)});

		expect(legacy).to_contain(std::string{"quantize=false held=0"});
		expect(quantize_and_song()).to_equal(legacy);
	});

	it("doubles the clip from the automation param editor as the clip view's SHIFT with the encoder's press does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Shift, true)});
		const int32_t length = getCurrentInstrumentClip()->loopLength();
		press_until_doubled(run, length);
		const std::string legacy = ne::model_digest();

		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kLpfX, kLpfY, true), Step::pad(kLpfX, kLpfY, false)});
		expect(automation_in_automation_editor()).to_be_true();
		run.feed({Step::press(ButtonId::Shift, true)});
		press_until_doubled(run, length);

		expect(getCurrentInstrumentClip()->loopLength()).to_equal(length * 2);
		expect(ne::model_digest()).to_equal(legacy);
	});

	// The instrument clip scene (the root) reaches the port, so each command has the host's one body.
	it("receives the clip view's key transpose: the vertical encoder pressed and turned", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const Routed routed{fake};
		const std::string before = ne::model_digest();
		run.feed({Step::press(ButtonId::YEnc, true), Step::turn(EncoderRole::Vertical, 1)});

		expect(fake.calls).to_equal(std::vector<std::string>{std::format("transpose_key {} +1", current_clip().clip_id)});
		expect(ne::model_digest()).to_equal(before);
	});

	it("receives the clip view's kit-row save: SAVE with an audition pad", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};
		run.feed({Step::press(ButtonId::Save, true), Step::pad(kAudition, 1, true)});

		expect(fake.calls).to_equal(std::vector<std::string>{
		    "save_kit_row " + deluge::ui::scenes::spec::describe(project::RowAddress{address_at(1)})});
	});

	it("receives the clip view's MIDI learns: LEARN with a mute pad, then an audition pad", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		const Routed routed{fake};
		const std::string audition_row = deluge::ui::scenes::spec::describe(project::RowAddress{address_at(1)});
		const std::string mute_row = deluge::ui::scenes::spec::describe(project::RowAddress{address_at(2)});
		run.feed({Step::press(ButtonId::Learn, true), Step::pad(kMute, 2, true), Step::pad(kMute, 2, false),
		          Step::pad(kAudition, 1, true), Step::pad(kAudition, 1, false)});

		expect(fake.calls).to_equal(std::vector<std::string>{
		    "learn_mute_pad " + mute_row + " on", "learn_mute_pad " + mute_row + " off",
		    "learn_audition_pad " + audition_row + " on", "learn_audition_pad " + audition_row + " off"});
	});

	it("receives the clip view's clip double: SHIFT with the horizontal encoder's press", _ {
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Shift, true)});
		// the first press zooms to the whole clip when it is not shown whole; the next doubles it
		run.feed({Step::press(ButtonId::XEnc, true), Step::press(ButtonId::XEnc, false)});
		const Routed routed{fake};
		run.feed({Step::press(ButtonId::XEnc, true), Step::press(ButtonId::XEnc, false)});

		expect(fake.calls).to_equal(std::vector<std::string>{std::format("double_length {}", current_clip().clip_id)});
	});

	it("receives the clip view's quantize end: the audition let go while quantizing", _ {
		const QuantizeOn quantize;
		RecordingClipCommands fake;
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1)});
		const Routed routed{fake};
		run.feed({Step::pad(kAudition, kRow, false)});

		expect(fake.calls).to_equal(std::vector<std::string>{std::format("stop_quantize {}", current_clip().clip_id)});
		expect(deluge::gui::ui::note_edit::row_auditioned(kRow)).to_be_false();
	});

	// The host builds each command from its address, so its object names no instrument clip view member: the clip
	// screen's colours and zoom it shows are the screen's shims.
	it("links against no instrument clip view member", _ {
		const std::string object = deluge::test::app_object_dir().string() + "/gui/ui/shell_host/clip_commands.cpp.o";
		expect(std::filesystem::exists(object)).to_be_true(object + " is built");
		std::vector<std::string> members;
		if (FILE* nm = popen(("nm -C '" + object + "'").c_str(), "r"); nm != nullptr) {
			std::array<char, 1024> line{};
			while (fgets(line.data(), static_cast<int>(line.size()), nm) != nullptr) {
				const std::string text{line.data()};
				if (const size_t at = text.find("InstrumentClipView::"); at != std::string::npos) {
					members.push_back(text.substr(at, text.find('(', at) - at));
				}
			}
			pclose(nm);
		}
		expect(members).to_equal(std::vector<std::string>{});
	});

	it("records each call as a line on the recording fake", _ {
		RecordingClipCommands fake;
		fake.done = false;
		const project::NoteRowAddress row{.clip = project::ClipId{3}, .row = project::NoteRowId{4}};
		expect(fake.transpose_key({.clip_id = 3}, 2)).to_be_false();
		expect(fake.save_kit_row(row)).to_be_false();
		fake.learn_mute_pad(row, true);
		fake.learn_audition_pad(project::PitchRow{.clip = project::ClipId{3}, .pitch = 60}, false);
		(void)fake.stop_quantize({.clip_id = 3});
		expect(fake.double_length({.clip_id = 3})).not_().to_have_value();
		expect(fake.calls).to_equal(std::vector<std::string>{"transpose_key 3 +2", "save_kit_row 3.4",
		                                                     "learn_mute_pad 3.4 on", "learn_audition_pad 3:p60 off",
		                                                     "stop_quantize 3", "double_length 3"});
	});
});
// clang-format on

DELUGE_SPEC(clip_commands_spec, clip_commands_group)
