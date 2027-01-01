// The gold knobs' focus, as addresses: every setter shape names the owner its stack names (a synth, a kit row,
// a kit's chain, an audio track, the song, a MIDI track, nothing for a CV track or a release, an arranger row's
// backup with no clip), and a setter leaves the focus's own view state (the region, the compressor view, the VU meter)
// as it was.

#include "app/hosts.h"
#include "board_controls.hpp"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_held.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/knob_target.h"
#include "ports/arranger_root.h"
#include "ports/instrument_clip_view.h"
#include "ports/keyboard_root.h"
#include "ports/knob_focus.h"
#include "ports/note_clipboard.h"
#include "ports/root_knobs.h"
#include "ports/session_root.h"
#include "ports/shell_guest_knobs.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/doc_output.h"
#include "project/edit_keep_alive.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/kit_row_address.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "storage/load/song_loader.h"
#include "support/grid_redraws.h"
#include "support/held_gestures.h"
#include "support/shell_frame.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/services/mod_knobs.h"

#include "effects/reverb_presets.h"
#include "host/chains/params.h"
#include "io/midi/learned_dispatch.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device_manager.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/set_mod_knob_cc.h"
#include "model/edits/set_mod_knob_mode.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/reverb_presets.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "support/lane_stacks.h"
#include "support/midi_live_group.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/knob_assignment.h"
#include "ui/scenes/services/effect_names.h"

#include "support/played_automation.h"
#include "support/popup_capture.h"
#include "support/printers/knob_focus_printer.h"
#include "support/printers/param_id_printer.h"
#include "support/printers/project_address_printer.h"
#include "support/root_input.h"
#include "support/song_fixture.h"
#include "support/take_instance.h"

#include "base/notify/dirty_set.h"

#include "plugin/types/param.h"
#include "ports/session_edits.h"
#include "ports/track_audition.h"
#include "project/capture_stores.h"
#include "project/mapping_table.h"
#include "project/param_automation.h"
#include "project/record_store.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <variant>

#include <vector>

#include "cppspec.hpp"
import deluge.ui.gfx.color;
import deluge.ui.l10n;
import deluge.instruments.classic.params;
import deluge.ui.widgets.core.knob_indicator;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.columns;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profiles.deluge;

using deluge::storage::load::songLoader;
using deluge::ui::gfx::Color;

using namespace deluge;

/// The host BSP's shadow of the knob indicator columns, four segment brightnesses each; declared rather than included
/// because `host_script.h` is not on this target's include path.
extern "C" const uint8_t* host_script_ring_shadow(uint8_t which);
/// The rows `uiNeedsRendering` has asked for since `clearPendingUIRendering`; `origin/main:src/deluge/gui/ui/ui.cpp`'s,
/// which no header declares.

namespace {

namespace project = deluge::project;
namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;

/// @brief The knobs' focus now.
const ui::controls::KnobFocus& focus() {
	return deluge::ports::knob_focus();
}

/// @brief Hand the shared knobs the model's facts raised since the last take, as the shell's next tick does.
void knobs_take_facts() {
	deluge::gui::ui::sharedModKnobs().on_model_changed(deluge::base::notify::dirty().drain());
}

/// @brief The owner lane of the knobs' focus: none unless the focus is on the current song.
std::optional<deluge::bridge::LaneTarget> view_knob_lane() {
	return deluge::ports::knob_owner_lane();
}

/// @brief A second synth on a second session clip of @p f's song.
spec::SongFixture add_synth_clip(const spec::SongFixture& f) {
	spec::SongFixture other{.song = f.song, .clip = spec::detail::make_session_clip(f.song)};
	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->setupAsDefaultSynth(&params);
	spec::detail::attach(f.song, other.clip, synth, params);
	other.instrument = synth;
	return other;
}

/// @brief Make @p f's clip its instrument's active clip, as a song's own load does: the learned dispatch offers a CC to
///        the outputs that have one.
void activate(const spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
}

/// @brief Learn CC 74 on channel 1 of DIN to @p f's synth's volume, and send it @p value through the learned dispatch,
///        @p f's clip active.
void learnAndSendVolume(const spec::SongFixture& f, uint8_t value) {
	auto& sound = *static_cast<SoundInstrument*>(f.instrument);
	const deluge::modulation::KnobTarget volume = deluge::modulation::knobParam(params::LOCAL_VOLUME);
	if (f.song->project.mappings.params_of({project::ControlsAddress::Kind::OUTPUT, *f.instrument->id()}).empty()) {
		(void)deluge::edits::learnKnobFor(&sound, volume, &MIDIDeviceManager::dinMIDIPorts, 74, 1);
	}
	activate(f);
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		deluge::midi::refreshMappingIndex();
	}
	deluge::midi::learnedCcToOutput(*f.instrument, deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), 1, 74,
	                                value);
}

/// @brief Is @p f's clip's synth volume automated?
bool volumeAutomated(const spec::SongFixture& f) {
	const deluge::project::DocAutoParam* param =
	    f.song->project.resolve_param({.owner = project::OwnerId::instrument(*f.instrument->id()),
		                               .space = project::ParamSpace::ENGINE,
		                               .id = deluge::instruments::classic::params::kVolume,
		                               .clip_id = f.clip->id()},
		                              deluge::edits::recorder());
	return param != nullptr && !param->nodes().empty();
}

/// @brief Knob @p knob's indicator column as the board shows it after the shell's next frame, four segment
///        brightnesses: dark if the shell never sent it, as the board starts it.
std::array<uint8_t, 4> ring(uint8_t knob) {
	deluge::ui::scenes::spec::tick_shell();
	const uint8_t* shadow = host_script_ring_shadow(knob);
	if (shadow == nullptr) {
		return {};
	}
	return {shadow[0], shadow[1], shadow[2], shadow[3]};
}

/// @brief The arrangement recording @p f's session clip at 0, for as long as it lives.
struct ArrangementRecording {
	RecordingMode mode = playbackHandler.recording;
	decltype(playbackHandler.playbackState) state = playbackHandler.playbackState;
	explicit ArrangementRecording(const spec::SongFixture& f) : fixture_(f) {
		f.clip->activeIfNoSolo = true;
		spec::begin_take(*f.song, *f.instrument, *f.clip);
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	}
	ArrangementRecording(const ArrangementRecording&) = delete;
	ArrangementRecording& operator=(const ArrangementRecording&) = delete;
	~ArrangementRecording() {
		spec::end_take(*fixture_.song, *fixture_.instrument);
		playbackHandler.recording = mode;
		playbackHandler.playbackState = state;
	}
	spec::SongFixture fixture_; ///< a copy: three pointers
};

/// @brief @p f's synth's pan on @p clip (none: its backed-up params), the param mode 0's lower knob turns.
std::optional<int32_t> panOn(const spec::SongFixture& f, std::optional<uint32_t> clip) {
	return deluge::bridge::paramValueAt(*f.song,
	                                    {.owner = project::OwnerId::instrument(*f.instrument->id()),
	                                     .space = project::ParamSpace::ENGINE,
	                                     .id = deluge::instruments::classic::params::kPan,
	                                     .clip_id = clip},
	                                    0xFFFFFFFF);
}

/// @brief A few of the shell's frames, so a frame-driven root view samples what it follows and draws again.
void run_frames() {
	for (int32_t i = 0; i < 4; i++) {
		AudioEngine::audioSampleTimer += deluge::ui::shell::kGraphicsRoutineMs * 44;
		deluge::ui::scenes::spec::tick_shell();
	}
}

/// @brief The sidebar as the board shows it, bottom row first: per row, `L` or `.` for the first column lit or dark,
///        and `R` or `.` for the second.
std::string sidebar_text() {
	std::array<std::array<Color, kDisplayWidth + kSideBarWidth>, kDisplayHeight> pads{};
	deluge::ui::scenes::spec::shell_pads(pads);
	const auto lit = [](Color c) { return c.r != 0 || c.g != 0 || c.b != 0; };
	std::string shown;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		shown += lit(pads[y][kDisplayWidth]) ? 'L' : '.';
		shown += lit(pads[y][kDisplayWidth + 1]) ? 'R' : '.';
	}
	return shown;
}

} // namespace

// clang-format off
describe knob_focus("the gold knobs' focus, as addresses", ${
	it("names a synth on its clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		const ui::controls::KnobFocus want{.owner = ui::controls::SoundFocus{
		    .slot = {project::SlotAddress::Kind::OUTPUT, *f.instrument->id()}, .clip = project::ClipAddress{f.clip->id()}}};
		expect(focus().owner).to_equal(want.owner);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("names a kit row with its note row and kit, or the kit's chain with affect-entire", _ {
		spec::SongFixture f = spec::make_kit_song();
		deluge::ui::scenes::spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		kit->select_drum(drum);
		f.clip->affectEntire = false;
		deluge::ports::focus_knobs_on(f.clip, false);
		const ui::controls::KnobFocus row{.owner = ui::controls::SoundFocus{
		    .slot = {project::SlotAddress::Kind::DRUM, *drum->id()},
		    .clip = project::ClipAddress{f.clip->id()},
		    .row = *deluge::bridge::address_of(*f.clip, *f.clip->getNoteRowForDrum(drum)),
		    .kit = *kit->id()}};
		expect(focus().owner).to_equal(row.owner);

		f.clip->affectEntire = true;
		deluge::ports::focus_knobs_on(f.clip, false);
		const ui::controls::KnobFocus chain{.owner = ui::controls::ChainFocus{
		    .chain = {project::ChainAddress::Kind::OUTPUT, *kit->id()},
		    .owner = ui::controls::ChainOwner::Kit,
		    .clip = project::ClipAddress{f.clip->id()}}};
		expect(focus().owner).to_equal(chain.owner);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("names an audio track's chain on its clip", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		const ui::controls::KnobFocus want{.owner = ui::controls::ChainFocus{
		    .chain = {project::ChainAddress::Kind::OUTPUT, *f.output->id()},
		    .owner = ui::controls::ChainOwner::AudioTrack,
		    .clip = project::ClipAddress{f.clip->id()}}};
		expect(focus().owner).to_equal(want.owner);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("names the song, a MIDI track on its clip, an empty layout for a CV track, and nothing for a release", _ {
		spec::SongFixture song = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(song.song);
		song.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(song.song, false);
		expect(std::holds_alternative<ui::controls::SongFocus>(focus().owner)).to_be_true();
		deluge::ports::release_knobs();
		expect(std::holds_alternative<std::monostate>(focus().owner)).to_be_true();

		spec::SongFixture midi = spec::make_midi_song();
		deluge::ui::scenes::spec::make_current(midi.song);
		deluge::ports::focus_knobs_on(midi.clip, false);
		const ui::controls::KnobFocus want{.owner = ui::controls::MidiFocus{
		    .track = project::TrackAddress{*midi.instrument->id()}, .clip = project::ClipAddress{midi.clip->id()}}};
		expect(focus().owner).to_equal(want.owner);

		spec::SongFixture cv = spec::make_cv_song();
		deluge::ui::scenes::spec::make_current(cv.song);
		deluge::ports::focus_knobs_on(cv.clip, false);
		const ui::controls::KnobFocus empty{.owner = ui::controls::NoControlsFocus{
		    .kind = ui::controls::NoControlsFocus::Kind::CvTrack,
		    .track = project::TrackAddress{*cv.instrument->id()},
		    .clip_id = cv.clip->id()}};
		expect(focus().owner).to_equal(empty.owner);
		expect(ui::controls::has_no_knobs(focus())).to_be_true();
		expect(ui::controls::knob_owner(focus()).has_value()).to_be_false();
		expect(ui::controls::knob_mode_owner(focus()).has_value()).to_be_false();
		deluge::ports::release_knobs();
		expect(std::holds_alternative<std::monostate>(focus().owner)).to_be_true();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("names an empty layout, with its kit and drum, for a MIDI drum and a gate drum named as the owner", _ {
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* midi = spec::add_drum<MIDIDrum>(f);
		GateDrum* gate = spec::add_drum<GateDrum>(f);
		const uint32_t kit = *f.instrument->id();
		// The clip view names no owner for these drums, so the owner is named by hand.
		const auto focus_on = [&](Drum& drum, bool in_clip) {
			return deluge::ports::knob_focus_from(*f.song, in_clip ? static_cast<TimelineCounter*>(f.clip) : nullptr,
			                                  deluge::model::owner_of(drum));
		};
		const ui::controls::KnobFocus midi_in_clip = focus_on(*midi, true);
		const ui::controls::KnobFocus want_midi{.owner = ui::controls::NoControlsFocus{
		    .kind = ui::controls::NoControlsFocus::Kind::MidiDrum,
		    .track = project::TrackAddress{kit},
		    .drum = project::KitRowAddress{kit, *midi->id()},
		    .clip_id = f.clip->id()}};
		expect(midi_in_clip.owner).to_equal(want_midi.owner);
		const ui::controls::KnobFocus want_gate{.owner = ui::controls::NoControlsFocus{
		    .kind = ui::controls::NoControlsFocus::Kind::GateDrum,
		    .track = project::TrackAddress{kit},
		    .drum = project::KitRowAddress{kit, *gate->id()}}};
		const ui::controls::KnobFocus gate_no_clip = focus_on(*gate, false);
		expect(gate_no_clip.owner).to_equal(want_gate.owner);
		for (const ui::controls::KnobFocus& found : {midi_in_clip, gate_no_clip}) {
			expect(ui::controls::has_no_knobs(found)).to_be_true();
			expect(ui::controls::knob_owner(found).has_value()).to_be_false();
			expect(ui::controls::knob_mode_owner(found).has_value()).to_be_false();
		}
	});

	it("names an arranger row's backup with no clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		ParamManagerForTimeline params;
		auto* row = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		row->setupAsDefaultSynth(&params);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::hold_params(*row, nullptr, &params, true);
		}
		f.song->addOutput(row);
		deluge::ports::focus_knobs_on(row);
		const ui::controls::KnobFocus want{.owner = ui::controls::SoundFocus{.slot = {project::SlotAddress::Kind::OUTPUT, *row->id()}}};
		expect(focus().owner).to_equal(want.owner);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("keeps its own view state -- the region, the compressor view, the VU meter -- across a setter", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::set_mod_region(96, 48);
		deluge::gui::ui::sharedModKnobs().set_comp(ui::controls::CompView{.editing = true, .param = 2});
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		f.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(f.song, false);
		expect(focus().region).to_equal(ui::controls::ModRegion{.pos = 96, .length = 48});
		expect(focus().comp).to_equal(ui::controls::CompView{.editing = true, .param = 2});
		expect(focus().vu_meter).to_be_true();
		deluge::gui::ui::sharedModKnobs().set_comp({});
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		deluge::ports::set_mod_region();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("answers which clip and kit row the knobs are on, by id, and publishes them for the reclaim", _ {
		spec::SongFixture f = spec::make_kit_song();
		deluge::ui::scenes::spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		SoundDrum* other = spec::add_drum<SoundDrum>(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		kit->select_drum(drum);
		f.clip->affectEntire = false;
		deluge::ports::focus_knobs_on(f.clip, false);
		const auto& knobs = deluge::gui::ui::sharedModKnobs();
		expect(knobs.knobs_on_clip(f.clip->id())).to_equal(true);
		expect(knobs.knobs_on_drum(*drum->id())).to_equal(true);
		expect(knobs.knobs_on_drum(*other->id())).to_equal(false);
		expect(project::edit_keep_alive().keeps_clip(f.clip->id())).to_equal(true);
		expect(project::edit_keep_alive().keeps_drum(*drum->id())).to_equal(true);
		expect(deluge::ports::knobs_on_clip_context()).to_be_true();

		f.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(f.song, false);
		expect(knobs.knobs_on_clip(f.clip->id())).to_equal(false);
		expect(knobs.knobs_on_drum(*drum->id())).to_equal(false);
		expect(project::edit_keep_alive().keeps_clip(f.clip->id())).to_equal(false);
		expect(deluge::ports::knobs_on_clip_context()).to_be_false();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("keeps a CV track in the clip context though its knobs move nothing", _ {
		spec::SongFixture cv = spec::make_cv_song();
		deluge::ui::scenes::spec::make_current(cv.song);
		deluge::ports::focus_knobs_on(cv.clip, false);
		expect(deluge::ports::knobs_on_clip_context()).to_be_true();
		deluge::ports::release_knobs();
		expect(deluge::ports::knobs_on_clip_context()).to_be_false();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("holds a step-edit region on the clip and row the pad names, and nowhere else", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture b = add_synth_clip(f);
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		alignas(ModelStackWithAutoParam) char rows_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* rows = setupModelStackWithTimelineCounter(rows_memory, f.song, f.clip);
		NoteRow* held = f.clip->getOrCreateNoteRowForYNote(60, rows)->getNoteRow();
		NoteRow* other = f.clip->getOrCreateNoteRowForYNote(61, rows)->getNoteRow();
		held = f.clip->getNoteRowForYNote(60); // the second row may have moved the first
		deluge::ports::set_mod_region(96, 48, deluge::bridge::address_of(*f.clip, *held));
		expect(deluge::ports::mod_pos()).to_equal(96u);
		expect(deluge::ports::mod_length()).to_equal(48u);
		expect(deluge::ports::knob_focus().region.row).to_equal(deluge::bridge::address_of(*f.clip, *held));
		expect(deluge::ports::step_edit_region_holds(*f.clip)).to_be_true();
		expect(deluge::ports::step_edit_region_holds(*f.clip, *held)).to_be_true();
		expect(deluge::ports::step_edit_region_holds(*f.clip, *f.clip->getNoteRowForYNote(61))).to_be_false();
		(void)other;
		expect(deluge::ports::step_edit_region_holds(*b.clip)).to_be_false();
		deluge::ports::set_mod_region();
		expect(deluge::ports::step_edit_region_holds(*f.clip)).to_be_false();
		expect(deluge::ports::mod_pos()).to_equal(0xFFFFFFFFu);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("writes a learned knob's region only on the clip whose note is held", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture b = add_synth_clip(f);
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::set_mod_region(96, 48);
		learnAndSendVolume(b, 100);
		expect(volumeAutomated(b)).to_be_false();
		learnAndSendVolume(f, 100);
		expect(volumeAutomated(f)).to_be_true();
		deluge::ports::set_mod_region();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("lets go of the knobs when the model forgets their clip or the song, and only then", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture b = add_synth_clip(f);
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		(void)deluge::base::notify::dirty().drain();
		expect(project::edit_keep_alive().forget_clip(b.clip->id())).to_equal(false);
		knobs_take_facts();
		expect(std::holds_alternative<ui::controls::SoundFocus>(focus().owner)).to_be_true();
		expect(project::edit_keep_alive().forget_clip(f.clip->id())).to_equal(true);
		deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
		// The knobs hold on until the shell hands them the fact: nothing reads the forgotten owner meanwhile.
		expect(view_knob_lane().has_value()).to_be_false();
		knobs_take_facts();
		expect(std::holds_alternative<std::monostate>(focus().owner)).to_be_true();

		deluge::ports::focus_knobs_on(f.clip, false);
		project::edit_keep_alive().forget_all();
		deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
		knobs_take_facts();
		expect(std::holds_alternative<std::monostate>(focus().owner)).to_be_true();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("clones once when a root turn moves a knob while the arrangement records, and leaves the session clip", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(f.clip, false);
		const std::optional<int32_t> session_before = panOn(f, f.clip->id());
		const size_t arranged = f.song->live.clips.arrangement_only_clips.size();
		Clip* recorded = nullptr;
		{
			ArrangementRecording recording{f};
			deluge::gui::ui::root_knobs::turn(0, 5);
			deluge::gui::ui::root_knobs::turn(0, 5);
			recorded = f.instrument->getActiveClip();
		}
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(arranged + 1);
		expect(recorded).not_().to_be_null();
		if (recorded != nullptr) {
			expect(recorded).not_().to_equal(f.clip);
			expect(recorded->beingRecordedFromClip).to_equal(f.clip);
		}
		expect(panOn(f, f.clip->id())).to_equal(session_before);
		if (recorded != nullptr && recorded != f.clip) {
			expect(panOn(f, recorded->id())).not_().to_equal(session_before);
		}
		expect(deluge::ports::knobs_clip_id()).to_equal(std::optional<uint32_t>{f.clip->id()});
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("makes no take for a mod-button press while the arrangement records", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(f.clip, false);
		const size_t arranged = f.song->live.clips.arrangement_only_clips.size();
		{
			ArrangementRecording recording{f};
			deluge::gui::ui::root_knobs::mod_button(2, true);
			deluge::gui::ui::root_knobs::mod_button(2, false);
		}
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(arranged);
		expect(f.instrument->getActiveClip()).to_satisfy([&](auto* clip) { return clip == f.clip || clip == nullptr; });
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("turns the newly focused owner's lane after the focus moves from a clipless row to a clip", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		ParamManagerForTimeline params;
		auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		synth->setupAsDefaultSynth(&params);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::hold_params(*synth, nullptr, &params, true);
		}
		f.song->addOutput(synth);
		const spec::SongFixture row{.song = f.song, .clip = nullptr, .instrument = synth};
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*synth->id()}, 0);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(synth);
		deluge::ports::focus_knobs_on(f.clip, false);
		const std::optional<int32_t> rowBefore = panOn(row, std::nullopt);
		const std::optional<int32_t> clipBefore = panOn(f, f.clip->id());
		deluge::gui::ui::root_knobs::turn(0, 7);
		expect(clipBefore.has_value()).to_be_true();
		expect(panOn(f, f.clip->id())).not_().to_equal(clipBefore);
		expect(panOn(row, std::nullopt)).to_equal(rowBefore);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("writes an arranger row's backed-up params when a root turn moves a knob on a row with no clip", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		ParamManagerForTimeline params;
		auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		synth->setupAsDefaultSynth(&params);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::hold_params(*synth, nullptr, &params, true);
		}
		f.song->addOutput(synth);
		const spec::SongFixture row{.song = f.song, .clip = nullptr, .instrument = synth};
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*synth->id()}, 0);
		deluge::ports::focus_knobs_on(synth);
		const std::optional<int32_t> before = panOn(row, std::nullopt);
		deluge::gui::ui::root_knobs::turn(0, 7);
		expect(before.has_value()).to_be_true();
		expect(panOn(row, std::nullopt)).not_().to_equal(before);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("stays on the session clip after the arrangement stops recording", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(f.clip, false);
		{
			ArrangementRecording recording{f};
			deluge::gui::ui::root_knobs::turn(0, 3);
		}
		expect(deluge::ports::knobs_clip_id()).to_equal(std::optional<uint32_t>{f.clip->id()});
		const std::optional<int32_t> session_before = panOn(f, f.clip->id());
		deluge::gui::ui::root_knobs::turn(0, 3);
		expect(panOn(f, f.clip->id())).not_().to_equal(session_before);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("reads the knobs' mode from the records: the song's, a track's, a kit row's kit's, none for a CV track", _ {
		spec::SongFixture f = spec::make_kit_song();
		deluge::ui::scenes::spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		static_cast<Kit*>(f.instrument)->select_drum(drum);
		f.clip->affectEntire = false;
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			deluge::project::SongSettings written = f.song->settings();
			written.mod_knob_mode = 3;
			f.song->writeSettings(written);
		}
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.song->project.output_structure.write(*f.instrument->id(), deluge::edits::sink<deluge::project::OutputRecords>(f.song->project))->mod_knob_mode = 5;
		}
		deluge::ports::focus_knobs_on(f.clip, false);
		expect(deluge::ports::knob_mode()).to_equal(5);
		f.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(f.song, false);
		expect(deluge::ports::knob_mode()).to_equal(3);
		deluge::ports::release_knobs();
		expect(deluge::ports::knob_mode()).to_equal(-1);

		spec::SongFixture cv = spec::make_cv_song();
		deluge::ui::scenes::spec::make_current(cv.song);
		deluge::ports::focus_knobs_on(cv.clip, false);
		expect(deluge::ports::knob_mode()).to_equal(-1);
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("ends the knobs' stutter when a clip press ends on the session, and when the arranger ends a hold", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		const project::ParamAddress owner = *ui::controls::knob_owner(deluge::ports::knob_focus());

		// The session's held clip let go: the scene sends the knobs back to the song, which ends the stutter.
		deluge::ports::session_edits().focus_clip(project::ClipAddress{.clip_id = f.clip->id()});
		(void)deluge::bridge::stutterAt(*f.song, owner, true);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		deluge::ports::session_edits().focus_clip(std::nullopt);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_false();

		// The knobs on the clip again, as a held instance points them, and its stutter ended with the arranger's
		// hold.
		deluge::ports::focus_knobs_on(f.clip, false);
		(void)deluge::bridge::stutterAt(*f.song, owner, true);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		deluge::ports::track_audition().end_knobs_stutter();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_false();
		deluge::ui::scenes::spec::stage({});
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("follows a held arranger row with no clip to its backed-up params", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		ParamManagerForTimeline params;
		auto* row = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		row->setupAsDefaultSynth(&params);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::hold_params(*row, nullptr, &params, true);
		}
		f.song->addOutput(row);
		// The held row's track again, as the arranger's knobs follow it.
		deluge::ports::point_knobs_at_track(project::TrackId{*row->id()});
		const ui::controls::KnobFocus want{.owner = ui::controls::SoundFocus{.slot = {project::SlotAddress::Kind::OUTPUT, *row->id()}}};
		expect(deluge::ports::knob_focus().owner).to_equal(want.owner);
		const std::optional<deluge::bridge::LaneTarget> owner = view_knob_lane();
		expect(owner.has_value()).to_be_true();
		if (owner) {
			expect(std::get<Sound*>(owner->owner)).to_equal(std::get<Sound*>(deluge::model::owner_of(*row)));
		}
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("keeps the compressor view in the focus: pushed into, cycled, kept across a re-point, fresh for a new song", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		f.song->persistentView.affectEntire = true;
		(void)deluge::edits::modKnobModeFor(project::SongAddress{}, 4);
		deluge::ports::focus_knobs_on(f.song, false);
		deluge::gui::ui::sharedModKnobs().set_comp({});
		deluge::gui::ui::root_knobs::push(1, true);
		deluge::gui::ui::root_knobs::push(1, false);
		expect(deluge::ports::knob_focus().comp.editing).to_be_true();
		deluge::gui::ui::root_knobs::push(0, true);
		deluge::gui::ui::root_knobs::push(0, false);
		deluge::gui::ui::root_knobs::push(0, true);
		deluge::gui::ui::root_knobs::push(0, false);
		expect(static_cast<int>(deluge::ports::knob_focus().comp.param)).to_equal(2);

		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::focus_knobs_on(f.song, false);
		expect(deluge::ports::knob_focus().comp).to_equal(ui::controls::CompView{.editing = true, .param = 2});
		expect(deluge::ports::knob_mode()).to_equal(4);
		expect(deluge::ports::knob_focus().comp.editing).to_be_true(); // the gain-reduction meter's ask

		spec::SongFixture next = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(next.song);
		next.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(next.song, false);
		expect(deluge::ports::knob_focus().comp).to_equal(ui::controls::CompView{});
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("copies a knob's automation and pastes it into another clip's knob by address, as one undo step", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = add_synth_clip(a);
		deluge::ui::scenes::spec::make_current(a.song);
		// Through the record, which the knobs read the mode from.
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*a.instrument->id()}, 0);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*b.instrument->id()}, 0);
		const auto pan_of = [](const spec::SongFixture& f) {
			return project::ParamAddress{.owner = project::OwnerId::instrument(*f.instrument->id()),
			                             .space = project::ParamSpace::ENGINE, .id = deluge::instruments::classic::params::kPan,
			                             .clip_id = f.clip->id()};
		};
		const auto names = [](const std::optional<project::ParamAddress>& got, const project::ParamAddress& want) {
			return got && got->owner.kind == want.owner.kind && got->owner.id == want.owner.id
			       && got->space == want.space && got->id == want.id && got->clip_id == want.clip_id;
		};
		const auto automated = [&](const spec::SongFixture& f) {
			const deluge::project::DocAutoParam* param = a.song->project.resolve_param(pan_of(f), deluge::edits::recorder());
			return param != nullptr && !param->nodes().empty();
		};
		deluge::edits::Context ctx{*a.song, a.song->project};
		deluge::edits::SetParamValue seed{pan_of(a), 1 << 28, deluge::project::WhileRecording::Record, 0, 48};
		expect(deluge::edits::apply(ctx, seed)).to_equal(Error::NONE);
		expect(automated(a)).to_be_true();
		expect(automated(b)).to_be_false();

		deluge::ports::focus_knobs_on(a.clip, false);
		expect(names(deluge::gui::ui::root_knobs::knob_address(0), pan_of(a))).to_be_true();
		(void)deluge::ports::note_clipboard().copy_automation(deluge::ports::shown_clip_window(), 0);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		deluge::ports::focus_knobs_on(b.clip, false);
		expect(names(deluge::gui::ui::root_knobs::knob_address(0), pan_of(b))).to_be_true();
		actionLogger.deleteAllLogs();
		(void)deluge::ports::note_clipboard().paste_automation(deluge::ports::shown_clip_window(), 0);
		expect(automated(b)).to_be_true();
		Action* action = actionLogger.firstAction[BEFORE];
		expect(action).not_().to_be_null();
		if (action != nullptr) {
			expect(action->nextAction).to_be_null();
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(automated(b)).to_be_false();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("arms no automation display for a setup write or an automation delete on the knobs' owner", _ {
		// A lane's own operations tell the view nothing, as the engine members they replace did: an Edit's caller
		// does that where it should (`commonEffects` tells the view only of a lane named by its address).
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		const project::ParamAddress pan{.owner = project::OwnerId::instrument(*f.instrument->id()),
		                                .space = project::ParamSpace::ENGINE,
		                                .id = deluge::instruments::classic::params::kPan,
		                                .clip_id = f.clip->id()};
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetParamValue seed{pan, 1 << 28, deluge::project::WhileRecording::Record, 0, 48};
		expect(deluge::edits::apply(ctx, seed)).to_equal(Error::NONE);
		actionLogger.deleteAllLogs();
		deluge::ui::scenes::spec::forget_played_automation();

		deluge::edits::SetParamValue setup{pan,
		                                   -(1 << 28),
		                                   deluge::project::WhileRecording::Record, 0,
		                                   0,
		                                   deluge::edits::SetParamValue::Resolve::EXACT,
		                                   true,
		                                   deluge::edits::SetParamValue::Write::SETUP};
		expect(deluge::edits::apply(ctx, setup)).to_equal(Error::NONE);
		expect(deluge::ui::scenes::spec::played_automation_arms_show()).to_be_false();

		deluge::edits::DeleteParamAutomation erase{pan};
		expect(deluge::edits::apply(ctx, erase)).to_equal(Error::NONE);
		expect(deluge::ui::scenes::spec::played_automation_arms_show()).to_be_false();

		actionLogger.deleteAllLogs();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("names no address for a MIDI CC lane not made yet, where an engine param always has one", _ {
		// The root views' copy and paste of a knob's automation reads `root_knobs::knob_address`: no address is a paste
		// the view refuses with CANT_PASTE. A param an owner holds is always addressed; a MIDI lane only once made.
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture synth = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(synth.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*synth.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(synth.clip, false);
		expect(panOn(synth, synth.clip->id()).has_value()).to_be_true(); // pan has no automation: still a param
		const std::optional<project::ParamAddress> engine = deluge::gui::ui::root_knobs::knob_address(0);
		expect(engine.has_value()).to_be_true("the lower knob's address");
		if (engine.has_value()) {
			expect(engine->space).to_equal(project::ParamSpace::ENGINE);
			expect(engine->id).to_equal(deluge::instruments::classic::params::kPan);
		}
		deluge::ports::release_knobs();

		spec::SongFixture midi = spec::make_midi_song();
		deluge::ui::scenes::spec::make_current(midi.song);
		const project::TrackAddress track{*midi.instrument->id()};
		(void)deluge::edits::modKnobModeFor(track, 0);
		(void)deluge::edits::modKnobCCFor(track, 0, {.kind = project::ModKnobCc::Kind::NUMBER, .number = 74});
		deluge::ports::focus_knobs_on(midi.clip, false);
		const project::ParamAddress cc74{.owner = project::OwnerId::clip(midi.clip->id()),
		                                 .space = project::ParamSpace::MIDI_CC,
		                                 .id = deluge::plugin::ParamId{74}};
		expect(deluge::bridge::paramValueAt(*midi.song, cc74, 0xFFFFFFFF).has_value()).to_be_false();
		expect(deluge::gui::ui::root_knobs::knob_address(0).has_value()).to_be_false();

		// A turn makes the lane, and the knob then names it.
		deluge::gui::ui::root_knobs::turn(0, 5);
		expect(deluge::bridge::paramValueAt(*midi.song, cc74, 0xFFFFFFFF).has_value()).to_be_true();
		const std::optional<project::ParamAddress> made = deluge::gui::ui::root_knobs::knob_address(0);
		expect(made.has_value()).to_be_true("the lower knob's address");
		if (made.has_value()) {
			expect(made->space).to_equal(project::ParamSpace::MIDI_CC);
			expect(made->id.value).to_equal(74u);
		}
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("shows knobs a song swap forgot as pointing at nothing: indicators clear, a turn writes nothing", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture elsewhere = spec::make_synth_song();
		for (const spec::SongFixture* side : {&f, &elsewhere}) {
			deluge::ui::scenes::spec::make_current(side->song);
			(void)deluge::edits::modKnobModeFor(project::TrackAddress{*side->instrument->id()}, 0);
		}
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(f.clip, false);
		expect(deluge::ports::knobs_on_current_song()).to_be_true();

		// The knobs' levels under a root view, which a clear would take away; then the current song changes under the
		// knobs.
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession); // the indicators are a root view's
		deluge::gui::ui::root_knobs::refresh_indicators();
		std::array<uint8_t, 8> levels{};
		std::ranges::copy(ring(0), levels.begin());
		std::ranges::copy(ring(1), levels.begin() + 4);
		expect(levels).not_().to_equal(std::array<uint8_t, 8>{});
		const std::optional<int32_t> pan_before = panOn(f, f.clip->id());
		const std::optional<int32_t> other_before = panOn(elsewhere, elsewhere.clip->id());
		// The swap forgets what the knobs were on, before the next drain lets go of them.
		deluge::ui::scenes::spec::make_current(elsewhere.song);
		deluge::project::edit_keep_alive().forget_all();
		expect(deluge::ports::knobs_on_current_song()).to_be_false();

		deluge::gui::ui::root_knobs::refresh_indicators();
		for (const uint8_t knob : {0, 1}) {
			expect(ring(knob)).to_equal(std::array<uint8_t, 4>{});
		}
		deluge::gui::ui::root_knobs::turn(0, 5);
		expect(panOn(elsewhere, elsewhere.clip->id())).to_equal(other_before);
		deluge::ui::scenes::spec::make_current(f.song);
		expect(panOn(f, f.clip->id())).to_equal(pan_before);
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	// `indicator_leds::blinkKnobIndicator` (`origin/main:src/deluge/hid/led/indicator_leds.h`): a turn landing on the
	// middle flashes that knob's column, dark and lit by turns, for as long as its flash lasts, whichever view the turn
	// reaches.
	it("flashes a knob's indicator on the board as a root view's turn lands it on the middle", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		deluge::gui::ui::root_knobs::turn(0, 1);
		deluge::gui::ui::root_knobs::turn(0, -1); // pan back on the middle
		bool dark = false;
		bool lit = false;
		for (uint32_t ms = 0; ms < deluge::ui::widgets::core::kKnobIndicatorBlinkMs / 2; ms += 10) {
			AudioEngine::audioSampleTimer += 10 * 44;
			const std::array<uint8_t, 4> column = ring(0);
			dark = dark || column == std::array<uint8_t, 4>{};
			lit = lit || column != std::array<uint8_t, 4>{};
		}
		expect(dark).to_be_true("dark at some frame of the flash");
		expect(lit).to_be_true("lit at some frame of the flash");
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	// `SessionView::renderSidebar` and `View::potentiallyRenderVUMeter`: while the meter shows it takes the sidebar,
	// the left level in the first column and the right in the second, each lit from the bottom row up to its level.
	it("draws the VU meter in the song view's sidebar in place of its pads, at the song's levels", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		f.song->persistentView.affectEntire = true;
		(void)deluge::edits::modKnobModeFor(project::SongAddress{}, 0);
		deluge::ports::focus_knobs_on(f.song, false);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		const auto levels_before = AudioEngine::approxRMSLevel;
		AudioEngine::approxRMSLevel.l = 14.5f;
		AudioEngine::approxRMSLevel.r = 0.0f; // silent
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		run_frames();
		const std::string shown = sidebar_text();
		const int32_t top = deluge::ui::widgets::grid::vu_max_row(14.5f);
		std::string expected;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			expected += y <= top ? 'L' : '.';
			expected += '.';
		}
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		AudioEngine::approxRMSLevel = levels_before;
		expect(shown).to_equal(expected);
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("cycles the song's reverb preset and names it, from the song's reverb", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		const auto set = [&](size_t preset) {
			deluge::edits::songSettingFromMenu("reverb/roomSize", deluge::effects::kReverbPresets[preset].room_size);
			deluge::edits::songSettingFromMenu("reverb/dampening", deluge::effects::kReverbPresets[preset].damping);
		};
		for (size_t preset = 0; preset < deluge::effects::kReverbPresets.size(); preset++) {
			set(preset);
			expect(deluge::model::reverbPresetOf(f.song->project)).to_equal(preset);
			deluge::model::cycleReverbPreset(*f.song);
			expect(deluge::model::reverbPresetOf(f.song->project)).to_equal((preset + 1) % deluge::effects::kReverbPresets.size());
		}
		expect(std::string{deluge::ui::l10n::text(deluge::ui::scenes::services::reverb_preset_name(0))}).to_equal(std::string{deluge::ui::l10n::text(deluge::ui::l10n::TextId::SmallRoomReverb)});
		expect(std::string{deluge::ui::l10n::text(deluge::ui::scenes::services::reverb_preset_name(2))}).to_equal(std::string{deluge::ui::l10n::text(deluge::ui::l10n::TextId::LargeRoomReverb)});
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("keeps the compressor view the song's: a kit's knobs in mode 4 edit its reverb send, as the port's do", _ {
		spec::SongFixture f = spec::make_kit_song();
		deluge::ui::scenes::spec::make_current(f.song);
		auto* kit = static_cast<Kit*>(f.instrument);
		f.song->persistentView.affectEntire = true;
		deluge::ports::focus_knobs_on(f.song, false);
		deluge::gui::ui::sharedModKnobs().set_comp(ui::controls::CompView{.editing = true, .param = 1});
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*kit->id()}, 4);
		f.clip->affectEntire = true;
		deluge::ports::focus_knobs_on(f.clip, false);
		expect(deluge::ports::knob_focus().comp.editing).to_be_true(); // the song's view, kept for the song
		const std::optional<project::ParamAddress> lower = deluge::gui::ui::root_knobs::knob_address(0);
		expect(lower.has_value()).to_be_true();
		if (lower.has_value()) {
			expect(lower->id).to_equal(deluge::host::chains::param::kReverbAmount);
		}
		const deluge::ui::scenes::bind::KnobAssignment port =
		    deluge::ui::scenes::bind::knob_assignment(f.song->project, deluge::ports::knob_focus(), 0, kDelugeControls);
		const auto* address = std::get_if<project::ParamAddress>(&port.target);
		expect(address).not_().to_be_null();
		if (address != nullptr) {
			expect(address->id).to_equal(deluge::host::chains::param::kReverbAmount);
		}
		deluge::gui::ui::sharedModKnobs().set_comp({});
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("a retired clip the knobs are on is forgotten at once, and the knobs let go on the next fact drain", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture b = add_synth_clip(f);
		deluge::ui::scenes::spec::make_current(f.song);
		deluge::ports::focus_knobs_on(b.clip, false);
		(void)deluge::base::notify::dirty().drain();
		expect(project::edit_keep_alive().owner().has_value()).to_be_true();
		const auto& clips = f.song->live.clips.session_clips;
		const auto at = std::ranges::find(clips, b.clip);
		f.song->removeSessionClip(b.clip, static_cast<int32_t>(at - clips.begin()), false, false);
		// The retire forgets it at once, for the reclaim and the render, and the knobs answer as on no clip and no mode;
		// they let go of their focus when the shell next drains.
		expect(project::edit_keep_alive().owner().has_value()).to_be_false();
		expect(std::holds_alternative<ui::controls::SoundFocus>(focus().owner)).to_be_true();
		expect(deluge::ports::knobs_clip_id().has_value()).to_be_false();
		expect(deluge::ports::knob_mode()).to_equal(-1);
		knobs_take_facts();
		expect(std::holds_alternative<std::monostate>(focus().owner)).to_be_true();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("holds a step-edit region on the take the arrangement records the knobs' clip into", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		InstrumentClip* take = spec::detail::make_session_clip(f.song);
		take->beingRecordedFromClip = f.clip;
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::set_mod_region(96, 48);
		expect(deluge::ports::step_edit_region_holds(*take)).to_be_true();
		take->beingRecordedFromClip = nullptr;
		expect(deluge::ports::step_edit_region_holds(*take)).to_be_false();
		deluge::ports::set_mod_region();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("writes a learned kit-row knob's region on the held clip", _ {
		spec::SongFixture f = spec::make_kit_song();
		deluge::ui::scenes::spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		static_cast<Kit*>(f.instrument)->select_drum(drum);
		f.clip->affectEntire = false;
		const deluge::modulation::KnobTarget volume = deluge::modulation::knobParam(params::LOCAL_VOLUME);
		(void)deluge::edits::learnKnobFor(drum, volume, &MIDIDeviceManager::dinMIDIPorts, 75, 1);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::set_mod_region(96, 48, deluge::bridge::address_of(*f.clip, *f.clip->getNoteRowForDrum(drum)));
		activate(f);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::midi::refreshMappingIndex();
		}
		deluge::midi::learnedCcToOutput(*f.instrument, deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), 1, 75, 100);
		const deluge::project::DocAutoParam* param = f.song->project.resolve_param(
		    {.owner = project::OwnerId::drum(*drum->id()), .space = project::ParamSpace::ENGINE,
		     .id = deluge::instruments::classic::params::kVolume, .clip_id = f.clip->id()}, deluge::edits::recorder());
		expect(param).not_().to_be_null();
		if (param != nullptr) {
			expect(param->nodes().empty()).to_be_false();
		}
		deluge::ports::set_mod_region();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("writes a MIDI track's input-channel CC as a region only while the knobs hold one on its clip", _ {
		spec::SongFixture f = spec::make_midi_song();
		deluge::ui::scenes::spec::make_current(f.song);
		auto* midi = static_cast<MIDIInstrument*>(f.instrument);
		const auto cc_automated = [&](int32_t cc) {
			const deluge::project::DocAutoParam* param = f.song->project.resolve_param(
			    {.owner = project::OwnerId::clip(f.clip->id()), .space = project::ParamSpace::MIDI_CC,
			     .id = deluge::plugin::ParamId{static_cast<uint32_t>(cc)}}, deluge::edits::recorder());
			return param != nullptr && !param->nodes().empty();
		};
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		midi->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::ports::set_mod_region(96, 48);
		midi->ccReceivedFromInputMIDIChannel(20, 100, setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		expect(cc_automated(20)).to_be_true();
		deluge::ports::set_mod_region();
		midi->ccReceivedFromInputMIDIChannel(21, 100, setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		expect(cc_automated(21)).to_be_false();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("takes an MPE value as the held note's edit on its row only", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		// Rows made as the app makes them, each with its id.
		alignas(ModelStackWithAutoParam) char rows_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* rows = setupModelStackWithTimelineCounter(rows_memory, f.song, f.clip);
		NoteRow* held = f.clip->getOrCreateNoteRowForYNote(60, rows)->getNoteRowAllowNull();
		NoteRow* other = f.clip->getOrCreateNoteRowForYNote(61, rows)->getNoteRowAllowNull();
		expect(held).not_().to_be_null();
		expect(other).not_().to_be_null();
		if (held != nullptr && other != nullptr) {
			deluge::ports::focus_knobs_on(f.clip, false);
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			// The note editor holds the region on the row's address.
			deluge::ports::set_mod_region(96, 48, deluge::bridge::address_of(*f.clip, *f.clip->getNoteRowForYNote(60)));
			// The held note's pressure (dimension 2) is written over its region, ticks 96 to 144; another row's is
			// recorded as the song plays, which while stopped writes nothing at the region.
			const auto pressure_at = [&](int32_t note, int32_t pos) {
				alignas(ModelStackWithAutoParam) char lane_memory[MODEL_STACK_MAX_SIZE];
				int32_t at = 0;
				NoteRow* lane_row = f.clip->getNoteRowForYNote(note, &at);
				ParamCollectionSummary* summary = lane_row->params().getExpressionParamSetSummary();
				auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
				if (params == nullptr) {
					return 0;
				}
				ModelStackWithAutoParam* lane = setupModelStackWithTimelineCounter(lane_memory, f.song, f.clip)
				                                    ->addNoteRow(at, lane_row)
				                                    ->addOtherTwoThingsAutomaticallyGivenNoteRow()
				                                    ->addParam(params, summary, 2, &params->params[2]);
				return deluge::players::valuePossiblyAtPos(*lane, pos);
			};
			int32_t index = 0;
			NoteRow* row = f.clip->getNoteRowForYNote(61, &index);
			(void)row->recordPolyphonicExpressionEvent(
			    setupModelStackWithTimelineCounter(memory, f.song, f.clip)->addNoteRow(index, row), 1 << 28, 2, false, deluge::project::WhileRecording::Record);
			expect(pressure_at(61, 96)).to_equal(0);
			row = f.clip->getNoteRowForYNote(60, &index);
			(void)row->recordPolyphonicExpressionEvent(
			    setupModelStackWithTimelineCounter(memory, f.song, f.clip)->addNoteRow(index, row), 1 << 28, 2, false, deluge::project::WhileRecording::Record);
			expect(pressure_at(60, 96)).to_equal(1 << 28);
			expect(pressure_at(60, 0)).to_equal(0);
			expect(pressure_at(60, 144)).to_equal(0);
			deluge::ports::set_mod_region();
			deluge::ports::release_knobs();
		}
		deluge::ui::scenes::spec::make_current(nullptr);
	});
	it("shows no value popup for a root turn while a song loads, and still writes the turn", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 0);
		deluge::ports::focus_knobs_on(f.clip, false);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		auto& popup = deluge::ui::scenes::overlay::param_popup_scene();
		popup.tick(0); // the tick after a show takes nothing off its lifetime
		popup.tick(100'000); // whatever an earlier example left has run out
		deluge::gui::ui::root_knobs::turn(0, 5);
		expect(popup.remaining_ms()).not_().to_equal(uint32_t(0));
		popup.tick(0);
		popup.tick(100'000);

		songLoader.setBrowserUp([] { return true; }); // the song load browser is up: `isLoadingSong`
		const std::optional<int32_t> before = panOn(f, f.clip->id());
		deluge::gui::ui::root_knobs::turn(0, 5);
		expect(popup.remaining_ms()).to_equal(uint32_t(0));
		expect(panOn(f, f.clip->id())).not_().to_equal(before);
		songLoader.setBrowserUp(nullptr);
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("shows the song compressor knob at the top of its travel as 128 on a root turn", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		f.song->persistentView.affectEntire = true;
		(void)deluge::edits::modKnobModeFor(project::SongAddress{}, 4);
		deluge::ports::focus_knobs_on(f.song, false);
		deluge::gui::ui::sharedModKnobs().set_comp({});
		deluge::gui::ui::root_knobs::push(1, true); // into the compressor view: the upper knob is the threshold
		deluge::gui::ui::root_knobs::push(1, false);
		expect(deluge::ports::knob_focus().comp.editing).to_be_true();
		for (int32_t i = 0; i < 4; i++) {
			deluge::gui::ui::root_knobs::turn(1, 40);
		}
		const auto shows = [](uint8_t level) {
			const deluge::ui::widgets::core::KnobIndicator drawn =
			    deluge::ui::widgets::core::knob_indicator_levels(level, false);
			return std::to_array(drawn.levels);
		};
		expect(shows(127)).not_().to_equal(shows(128)); // the two levels draw apart
		expect(ring(1)).to_equal(shows(128));
		deluge::gui::ui::sharedModKnobs().set_comp({});
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	// `View::modButtonAction`: the sidebar is drawn again when a mod button takes the knobs off level and pan, which
	// ends the meter's showing on the song's knobs.
	it("gives the song view's sidebar back as a mod button takes the knobs off level and pan", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		f.song->persistentView.affectEntire = true;
		(void)deluge::edits::modKnobModeFor(project::SongAddress{}, 0);
		deluge::ports::focus_knobs_on(f.song, false);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		run_frames();
		const std::string own = sidebar_text();
		const auto levels_before = AudioEngine::approxRMSLevel;
		AudioEngine::approxRMSLevel.l = 0.0f; // silent: the meter lights nothing
		AudioEngine::approxRMSLevel.r = 0.0f;
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		run_frames();
		const std::string metered = sidebar_text();

		deluge::gui::ui::root_knobs::mod_button(1, true);
		deluge::gui::ui::root_knobs::mod_button(1, false);
		deluge::ui::scenes::spec::tick_shell();
		const std::string after = sidebar_text();
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		AudioEngine::approxRMSLevel = levels_before;
		expect(own).not_().to_equal(std::string(2 * kDisplayHeight, '.'));
		expect(metered).to_equal(std::string(2 * kDisplayHeight, '.'));
		expect(after).to_equal(own);
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});

	it("repaints a timeline root's pads when a root turn changes a synth's note tails, and no other root's", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		spec::SongFixture f = spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		// The third mod button's lower knob is envelope 1's release; with no sustain, tails hold only while the decay
		// is above the release.
		(void)deluge::edits::modKnobModeFor(project::TrackAddress{*f.instrument->id()}, 2);
		deluge::ports::focus_knobs_on(f.clip, false);
		const auto set_value = [&](int32_t id, int32_t value) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* stack = deluge::test::param_stack_at(
			    *f.song,
			    {.owner = project::OwnerId::instrument(*f.instrument->id()),
			     .space = project::ParamSpace::ENGINE,
			     .id = deluge::bridge::paramIdOf(params::Kind::Patched, id),
			     .clip_id = f.clip->id()},
			    memory);
			expect(stack).not_().to_be_null("the param's stack");
			if (stack != nullptr) {
				deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*stack, std::nullopt), value);
			}
		};
		// Turns the release up until it passes the decay, and answers how many turns asked for every main pad.
		const auto turn_past_decay = [&] {
			set_value(params::LOCAL_ENV_0_SUSTAIN, std::numeric_limits<int32_t>::min());
			set_value(params::LOCAL_ENV_0_DECAY, -(1 << 29));
			set_value(params::LOCAL_ENV_0_RELEASE, std::numeric_limits<int32_t>::min());
			int32_t repaints = 0;
			for (int32_t i = 0; i < 60; i++) {
				(void)deluge::ui::scenes::spec::take_grid_redraws();
				deluge::gui::ui::root_knobs::turn(0, 1);
				repaints += deluge::ui::scenes::spec::take_grid_redraws().main_pads ? 1 : 0;
			}
			return repaints;
		};
		// The session asks for its pads through the shell's dirty set, which the guest's next tick repaints.
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		(void)deluge::base::notify::dirty().drain();
		(void)turn_past_decay();
		expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::GridMain)).to_be_true();
		deluge::ui::test::root_input::open();
		expect(turn_past_decay()).to_equal(1);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		expect(turn_past_decay()).to_equal(0);
		deluge::app::take_down_uis();
		deluge::ports::release_knobs();
		deluge::ui::scenes::spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(knob_focus)
