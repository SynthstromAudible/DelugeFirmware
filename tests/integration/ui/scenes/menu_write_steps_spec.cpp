/// @file
/// @brief A write made with a menu up records an undo step of its own, as any other write does: a cable's strength
/// and polarity, a controller mapping, a param's automation deleted, velocity-to-level set everywhere.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "instruments/classic/cables.h"
#include "io/midi/device_registry.h"
#include "io/midi/learned_midi.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/clip/instrument_clip.h"
#include "model/control_write.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/write_recorder.h"
#include "model/note/note_row.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/edit_guard.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/while_recording.h"
#include "storage/storage_manager.h"
#include "support/midi_device_fixtures.h"
#include "support/pattern_card.h"
#include "support/song_fixture.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/sound_writes.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.midi.device;

namespace spec = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
using deluge::instruments::classic::Polarity;
using deluge::instruments::classic::patch::CableTarget;

namespace {

constexpr PatchSource kSource = PatchSource::Envelope1;

/// A UI over the root view, as a menu is while it is up.
class MenuStub final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

/// A synth song made current over the session view, with no history: torn down in reverse.
struct Rig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	bind::Addresses where{.slot = project::SlotAddress{project::SlotAddress::Kind::OUTPUT, *f.instrument->id()},
	                      .clip = project::ClipAddress{f.clip->id()}};
	MenuStub menu;
	Rig() {
		spec::make_current(f.song);
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
	}
	~Rig() {
		nullifyUIs();
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig(Rig&&) = delete;
	Rig& operator=(Rig&&) = delete;

	/// The menu up over the view.
	void open_menu() { (void)openUI(&menu); }
	/// The menu left: its run ends, and the view is the UI again.
	void leave_menu() {
		deluge::gui::shell_host::host_ports().writes->end_run();
		closeUI(&menu);
	}

	[[nodiscard]] project::OwnerId owner() const { return project::OwnerId::instrument(*f.instrument->id()); }
	[[nodiscard]] project::ParamAddress lpf() const {
		return {.owner = owner(),
		        .space = project::ParamSpace::ENGINE,
		        .id = deluge::plugin::ParamId{deluge::modulation::params::LOCAL_LPF_FREQ},
		        .clip_id = f.clip->id()};
	}
	[[nodiscard]] project::ParamAddress route() const {
		return {.owner = owner(),
		        .space = project::ParamSpace::ENGINE,
		        .id = deluge::bridge::cable_depth(kSource,
		                                          CableTarget::param(deluge::modulation::params::LOCAL_LPF_RESONANCE)),
		        .clip_id = f.clip->id()};
	}

	/// A knob's turn of the filter with no menu up, its step closed: the step older than a leg's write.
	void older_step(int64_t value) {
		(void)deluge::model::control_write(
		    *f.song, {.address = lpf(), .value = value, .source = deluge::model::ControlSource::Knob}, {},
		    project::WhileRecording::Record);
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	}

	/// The cable's strength menu set to @p value.
	bool cable(int32_t value, Polarity polarity = Polarity::Bipolar, bool polarity_only = false) {
		const bind::Target target{.kind = bind::Target::Kind::CABLE, .param = route().id};
		return deluge::gui::shell_host::host_ports().writes->write({.target = target,
		                                                            .where = where,
		                                                            .param_value = value,
		                                                            .polarity = polarity,
		                                                            .polarity_only = polarity_only});
	}

	/// The engine's cable of route(), or null.
	[[nodiscard]] const PatchCable* engine_cable() const {
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		const uint8_t index =
		    set.getPatchCableIndex(kSource, CableTarget::param(deluge::modulation::params::LOCAL_LPF_RESONANCE));
		return index == 255 ? nullptr : &set.patchCables[index];
	}
	/// The record's clip value of route(), if the record holds the lane.
	[[nodiscard]] std::optional<int64_t> route_value() const {
		const project::DocAutoParam* lane = f.song->project.resolve_param(route(), deluge::edits::recorder());
		return lane != nullptr
		           ? std::optional{project::clip_value(project::baseline_for(f.song->project, route()), *lane)}
				   : std::nullopt;
	}
	/// The filter's value as the record holds it.
	[[nodiscard]] std::optional<int64_t> lpf_value() const {
		const project::DocAutoParam* lane = f.song->project.resolve_param(lpf(), deluge::edits::recorder());
		return lane != nullptr
		           ? std::optional{project::clip_value(project::baseline_for(f.song->project, lpf()), *lane)}
				   : std::nullopt;
	}
};

/// The newest step closed, so the next write opens one of its own.
void close_newest() {
	if (const Action* newest = actionLogger.firstAction[BEFORE]) {
		actionLogger.closeAction(newest->type);
	}
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return The newest step's id, if there is one.
std::optional<uint32_t> newest() {
	return deluge::model::history().next_undo();
}

/// @return The param ids @p controls move, in order.
std::vector<uint32_t> targets_of(const std::vector<project::ControllerMapping>& controls) {
	std::vector<uint32_t> out;
	for (const project::ControllerMapping& mapping : controls) {
		out.push_back(mapping.target.id.value);
	}
	return out;
}

/// @return The positions of @p address's automation nodes.
std::vector<int32_t> nodes_of(Song& song, const project::ParamAddress& address) {
	std::vector<int32_t> out;
	if (const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder())) {
		for (const auto& node : lane->nodes()) {
			out.push_back(node.pos);
		}
	}
	return out;
}

/// Give @p address's lane nodes at @p positions, as a file would hold them.
void seed_nodes(Song& song, const project::ParamAddress& address, const std::vector<int32_t>& positions) {
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	const project::LaneWriteScope scope{project::LaneWrite::Load}; // the song's seed: no step holds it
	project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	if (lane == nullptr) {
		return;
	}
	int64_t offset = 10;
	for (const int32_t pos : positions) {
		if (const auto at = lane->write_nodes().insertSorted(pos)) {
			lane->write_nodes()[*at].set_offset(offset);
			offset += 20;
		}
	}
}

} // namespace

// clang-format off
describe menu_write_steps("A menu's write as an undo step", ${
	it("records a cable target chosen in a menu as a step of its own", _ {
		Rig r;
		r.older_step(150);
		const std::optional<uint32_t> before = newest();
		r.open_menu();
		expect(r.cable(0x20000000)).to_be_true();
		r.leave_menu();
		expect(newest().has_value()).to_be_true();
		expect(newest()).not_().to_equal(before);
		expect(undo()).to_be_true();
		expect(r.engine_cable()).to_be_null();
		expect(newest()).to_equal(before);
	});

	it("records a cable's polarity flipped in a menu as a step of its own after a closed step", _ {
		Rig r;
		expect(r.cable(0x20000000)).to_be_true();
		close_newest();
		r.older_step(150);
		const std::optional<uint32_t> before = newest();
		r.open_menu();
		expect(r.cable(0x20000000, Polarity::Unipolar, true)).to_be_true();
		r.leave_menu();
		expect(newest()).not_().to_equal(before);
		expect(undo()).to_be_true();
		expect(r.engine_cable()).not_().to_be_null();
		if (const PatchCable* cable = r.engine_cable()) {
			expect(cable->polarity).to_equal(Polarity::Bipolar);
		}
		expect(newest()).to_equal(before);
	});

	it("joins a cable's polarity flipped in a menu to a knob's param-change step still open, as a strength turn does", _ {
		Rig r;
		expect(r.cable(0x20000000)).to_be_true();
		close_newest();
		r.older_step(150);
		(void)deluge::model::control_write(
		    *r.f.song, {.address = r.lpf(), .value = 170, .source = deluge::model::ControlSource::Knob}, {},
		    project::WhileRecording::Record); // the knob's step stays open
		const std::optional<int64_t> turned = r.lpf_value();
		const std::optional<uint32_t> knob = newest();
		r.open_menu();
		expect(r.cable(0x20000000, Polarity::Unipolar, true)).to_be_true();
		r.leave_menu();
		expect(newest()).to_equal(knob);
		expect(undo()).to_be_true();
		if (const PatchCable* cable = r.engine_cable()) {
			expect(cable->polarity).to_equal(Polarity::Bipolar);
		}
		expect(r.lpf_value()).not_().to_equal(turned);
	});

	it("folds a sound's knob page into the newest step, as a chain's page: a page is selection", _ {
		Rig r;
		const std::optional<project::ControlsAddress> at = deluge::bridge::controlsAddressOf(*static_cast<SoundInstrument*>(r.f.instrument));
		expect(at.has_value()).to_be_true();
		if (!at) {
			return;
		}
		std::vector<project::ControllerMapping> controls = deluge::bridge::controlsOf(*static_cast<SoundInstrument*>(r.f.instrument));
		expect(controls.empty()).to_be_false();
		if (controls.empty()) {
			return;
		}
		r.older_step(150);
		const std::vector<project::ControllerMapping>* held = r.f.song->project.controls(*at);
		const std::vector<project::ControllerMapping> saved = held != nullptr ? *held : controls;
		const std::optional<uint32_t> before = newest();
		controls[0].target = controls[1].target;
		expect(deluge::gui::shell_host::host_ports().controls_sink->write_controls(*at, controls)).to_be_true();
		expect(newest()).to_equal(before);
		expect(undo()).to_be_true();
		held = r.f.song->project.controls(*at);
		expect(targets_of(held != nullptr ? *held : saved)).to_equal(targets_of(saved));
		expect(newest()).not_().to_equal(before);
	});

	it("records a param's automation deleted from a menu as a step of its own", _ {
		Rig r;
		seed_nodes(*r.f.song, r.lpf(), {0, 48});
		const std::vector<int32_t> seeded = nodes_of(*r.f.song, r.lpf());
		expect(seeded.size()).to_equal(std::size_t{2});
		r.older_step(150);
		const std::optional<uint32_t> before = newest();
		r.open_menu();
		expect(deluge::gui::shell_host::host_ports().writes->delete_automation(r.lpf())).to_be_true();
		r.leave_menu();
		expect(nodes_of(*r.f.song, r.lpf()).empty()).to_be_true();
		expect(newest()).not_().to_equal(before);
		expect(undo()).to_be_true();
		expect(nodes_of(*r.f.song, r.lpf())).to_equal(seeded);
		expect(newest()).to_equal(before);
	});

	it("records velocity-to-level set everywhere as a step of its own", _ {
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		changeRootUI(&sessionView);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		spec::mididev::SpecCable cable{"CABLE V"};
		cable.settings().velocity_to_level = 0x20000000;
		drum->midiInput.cable = &cable;
		drum->midiInput.channelOrZone = 0;
		actionLogger.deleteAllLogs();
		const deluge::plugin::ParamId depth =
		    deluge::bridge::cable_depth(PatchSource::Velocity, CableTarget::param(deluge::modulation::params::LOCAL_VOLUME));
		const project::ParamAddress velocity{
		    .owner = project::OwnerId::drum(*drum->id()), .space = project::ParamSpace::ENGINE, .id = depth, .clip_id = f.clip->id()};
		const auto holds = [&] { return f.song->project.resolve_param(velocity, deluge::edits::recorder()) != nullptr; };
		const bool held_before = holds();
		MenuStub menu;
		(void)openUI(&menu);
		expect(deluge::gui::shell_host::host_ports().sound_writes->velocity_to_level_everywhere(deluge::midi::id_of(cable))).to_be_true();
		closeUI(&menu);
		expect(holds()).to_be_true();
		expect(newest().has_value()).to_be_true();
		expect(undo()).to_be_true();
		expect(holds()).to_equal(held_before);
		drum->midiInput.cable = nullptr;
		nullifyUIs();
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("undoes a menu's cable target from the menu", _ {
		Rig r;
		r.older_step(150);
		const std::optional<int64_t> turned = r.lpf_value();
		r.open_menu();
		expect(r.cable(0x20000000)).to_be_true();
		expect(undo()).to_be_true();
		expect(r.engine_cable()).to_be_null();
		expect(r.lpf_value()).to_equal(turned);
		r.leave_menu();
	});

	it("keeps the redo list for a cable target chosen again", _ {
		Rig r;
		expect(r.cable(0x20000000)).to_be_true();
		close_newest();
		r.older_step(150);
		expect(undo()).to_be_true();
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		const std::optional<uint32_t> before = newest();
		r.open_menu();
		expect(r.cable(0x20000000)).to_be_true();
		r.leave_menu();
		expect(newest()).to_equal(before);
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		expect(redo()).to_be_true();
	});

	it("makes a scroll through cable targets one step", _ {
		Rig r;
		r.older_step(150);
		const std::optional<uint32_t> before = newest();
		r.open_menu();
		expect(r.cable(0x10000000)).to_be_true();
		expect(r.cable(0x18000000)).to_be_true();
		expect(r.cable(0x20000000)).to_be_true();
		r.leave_menu();
		expect(undo()).to_be_true();
		expect(r.engine_cable()).to_be_null();
		expect(newest()).to_equal(before);
	});
	context("a write under an overlay", _ {
		it("records a tempo turn under a menu as a step of its own", _ {
			Rig r;
			r.older_step(150);
			const std::optional<uint32_t> before = newest();
			const float bpm = r.f.song->calculateBPM();
			r.open_menu();
			expect(deluge::edits::set_tempo_bpm(*r.f.song, bpm + 20.0f,
			                                    {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED}))
			    .to_equal(Error::NONE);
			r.leave_menu();
			expect(newest()).not_().to_equal(before);
			expect(undo()).to_be_true();
			expect(static_cast<int32_t>(r.f.song->calculateBPM() + 0.5f)).to_equal(static_cast<int32_t>(bpm + 0.5f));
			expect(newest()).to_equal(before);
		});

		it("records a kit row's mute under a menu as a step of its own", _ {
			spec::SongFixture f = spec::make_kit_song();
			Song* const saved = currentSong;
			spec::make_current(f.song);
			changeRootUI(&sessionView);
			SoundDrum* drum = spec::add_drum<SoundDrum>(f);
			NoteRow* row = f.clip->getNoteRowForDrum(drum);
			expect(row).not_().to_be_null();
			actionLogger.deleteAllLogs();
			if (row != nullptr) {
				MenuStub menu;
				(void)openUI(&menu);
				deluge::edits::toggle_row_mute(*f.clip, *row, *f.song);
				closeUI(&menu);
				expect(row->muted()).to_be_true();
				expect(newest().has_value()).to_be_true();
				expect(undo()).to_be_true();
				expect(row->muted()).to_be_false();
			}
			nullifyUIs();
			actionLogger.deleteAllLogs();
			spec::make_current(saved);
		});

		it("records a scale change under a menu as a step of its own", _ {
			Rig r;
			r.f.clip->set_in_scale_mode(true);
			spec::add_note(r.f.clip, 65, 0, 12);
			spec::add_note(r.f.clip, 66, 24, 12);
			r.older_step(150);
			const std::optional<uint32_t> before = newest();
			r.open_menu();
			// MIDI transpose's opening (kTransposeStep), as a transpose note received under the menu makes it
			expect(deluge::edits::change_scale(*r.f.song,
			                                   deluge::edits::scale::ChangeDegree{.y_visual_within_octave = 3, .by = 1},
			                                   deluge::edits::StepOpening{.type = ActionType::MIDI_TRANSPOSE,
			                                                              .addition = ActionAddition::ALLOWED}))
			    .to_equal(Error::NONE);
			r.leave_menu();
			expect(actionLogger.history_broken()).to_equal(false);
			expect(newest()).not_().to_equal(before);
			expect(undo()).to_be_true();
			expect(newest()).to_equal(before);
		});

		it("records an automation pad's write under the sound editor as a step of its own", _ {
			Rig r;
			r.older_step(150);
			const std::optional<uint32_t> before = newest();
			r.open_menu();
			deluge::edits::Context ctx{*r.f.song, r.f.song->project};
			deluge::edits::SetParamValue edit{r.lpf(), 0x30000000, project::WhileRecording::Record, 0, 96,
			                                  deluge::edits::SetParamValue::Resolve::EXACT};
			expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
			r.leave_menu();
			expect(nodes_of(*r.f.song, r.lpf()).empty()).to_be_false();
			expect(newest()).not_().to_equal(before);
			expect(undo()).to_be_true();
			expect(nodes_of(*r.f.song, r.lpf()).empty()).to_be_true();
			expect(newest()).to_equal(before);
		});

		it("folds a knob turn under a preview into it", _ {
			Rig r;
			r.older_step(150);
			const std::optional<int64_t> turned = r.lpf_value();
			r.open_menu(); // the browser
			deluge::edits::PreviewScope scope;
			scope.open(ActionType::TRACK_EDIT);
			deluge::edits::Context ctx{*r.f.song, r.f.song->project};
			deluge::edits::SetPatchCable land{r.route(), 0x20000000, Polarity::Bipolar, project::WhileRecording::Record};
			expect(deluge::edits::apply(ctx, land, scope.step())).to_equal(Error::NONE);
			const std::optional<uint32_t> preview = newest();
			r.older_step(170); // a knob turned under it
			expect(newest()).to_equal(preview);
			expect(scope.cancel()).to_equal(deluge::edits::PreviewCancel::Restored);
			expect(r.engine_cable()).to_be_null();
			expect(r.lpf_value()).to_equal(turned);
			r.leave_menu();
		});

		it("opens no step for a menu write while the arrangement records", _ {
			Rig r;
			r.older_step(150);
			const std::optional<uint32_t> before = newest();
			playbackHandler.recording = RecordingMode::ARRANGEMENT;
			r.open_menu();
			expect(r.cable(0x20000000)).to_be_true();
			r.leave_menu();
			playbackHandler.recording = RecordingMode::OFF;
			expect(r.engine_cable()).not_().to_be_null();
			expect(newest()).to_equal(before);
		});
	});
});
// clang-format on

DELUGE_SPEC(menu_write_steps_spec, menu_write_steps)
