/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief A preset save makes the values it wrote the baselines (#5425's "What moves"; its tests/unit/parameters
/// SavingPresetRebasesClipsWithoutChangingScalarOrCurve, PresetSaveRetainsSerializedValueWhileAutomationAdvances,
/// APresetSaveShiftsAnEarlierClipValueEditsRecord, SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables,
/// APresetRecordsADepthRouteOfARouteWithoutStrengthAtZero): the saved clip keeps its values, every other clip keeps its
/// offsets and moves, through the save job's own write and after-write.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/param_address_for.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/set_param_value.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/note/note_row.h"
#include "model/preset_rebase.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "ports/session_root.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/while_recording.h"
#include "storage/document_format.h"
#include "storage/save/document_jobs.h"
#include "storage/storage_manager.h"

#include "support/layered_songs.h"
#include "support/param_values.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;
namespace save = deluge::storage::save;
using namespace deluge::ui::scenes::spec::layered;

namespace {

constexpr int32_t kLength = 1536;
constexpr int32_t kTrackValue = 0x20000000;
constexpr int32_t kSavedValue = 0x10000000;
constexpr int32_t kOtherValue = 0x30000000;

template <class T>
T* first_of(Song& song, OutputType type) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == type) {
			return static_cast<T*>(output);
		}
	}
	return nullptr;
}

/// @brief A value a fixed step from @p baseline, on whichever side of it has room: a baseline at either end of the
/// int32 range has none above it (or below it), and the step must not overflow.
int32_t a_step_off(int32_t baseline) {
	constexpr int32_t kStep = 0x04000000;
	return baseline > 0 ? baseline - kStep : baseline + kStep;
}

/// Set @p clip's filter frequency of @p owner to @p value as a knob does, one undo step.
Error set_lpf(Song& song, const project::OwnerId& owner, const Clip* clip, int32_t value) {
	const project::ParamAddress address{
	    .owner = owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
	deluge::edits::SetParamValue turn{address, value, deluge::project::WhileRecording::Record,
	                                  0,       0,     deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(ctx, turn);
}

/// The value @p clip's filter frequency lane plays at @p pos, over the baseline it is played with.
int32_t played(Clip* clip, int32_t pos) {
	ParamSet& set = *clip->paramManager.getPatchedParamSet();
	return project::getValueAtPos(set.playedLane(params::LOCAL_LPF_FREQ), static_cast<uint32_t>(pos), kLength, false);
}

/// The hex value after @p attribute=" in @p text.
std::optional<int64_t> hex_after(std::string_view text, std::string_view attribute) {
	const std::size_t at = text.find(std::string{attribute} + "=\"0x");
	if (at == std::string_view::npos) {
		return std::nullopt;
	}
	return static_cast<int32_t>(std::stoul(std::string{text.substr(at + attribute.size() + 4, 8)}, nullptr, 16));
}

/// The depth id of the cable from LFO 1 to the filter frequency.
deluge::plugin::ParamId lfo_depth_id() {
	return deluge::bridge::cable_depth(PatchSource::LfoGlobal1,
	                                   deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ));
}

} // namespace

// clang-format off
describe preset_rebase("a preset save moving the baselines", ${
	it("the saved clip keeps its values, the others move", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		Clip* other_synth_clip = clips_of(song, first_of<SoundInstrument>(song, OutputType::SYNTH)->next).at(0);
		const project::OwnerId other = project::OwnerId::instrument(*other_synth_clip->output->id());
		const int64_t unrelated = value_of(song, other, other_synth_clip, ip::kLpfFrequency);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kTrackValue);
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kSavedValue);
		expect(std::pair{value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency),
		                 value_of(song, loaded.owner, loaded.clips[1], ip::kLpfFrequency)})
		    .to_equal(std::pair{int64_t{kSavedValue}, int64_t{kSavedValue} + (kOtherValue - kTrackValue)});
		expect(value_of(song, other, other_synth_clip, ip::kLpfFrequency)).to_equal(unrelated);
		expect(played(loaded.clips[0], 0)).to_equal(kSavedValue);
	});

	it("takes the values the file holds, though automation moved on", _ {
		// The saved clip's filter frequency ramps from its value to the top over the clip
		Loaded loaded = load({R"(lpfFrequency="0x10000000100000000000000007FFFFFF80000300")"});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.empty()) {
			return;
		}
		save::DocumentJob job{.kind = save::DocumentKind::InstrumentPreset,
		                      .output_type = OutputType::SYNTH,
		                      .instrument = loaded.synth,
		                      .clip = loaded.clips[0]};
		const std::string text = write(job);
		// The playhead moves on before the save finishes
		ParamSet& set = *loaded.clips[0]->paramManager.getPatchedParamSet();
		set.notePositioned(kLength / 2, kLength, false);
		written(job);
		const std::optional<int64_t> in_file = hex_after(text, "lpfFrequency");
		expect(in_file).not_().to_equal(std::optional<int64_t>{});
		expect(int64_t{loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)})
		    .to_equal(in_file.value_or(-1));
	});

	it("an earlier edit's undo lands on the new baseline", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		expect(set_lpf(song, loaded.owner, loaded.clips[1], kOtherValue + 0x08000000)).to_equal(Error::NONE);
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		const int64_t moved = int64_t{kSavedValue} - kTrackValue;
		expect(value_of(song, loaded.owner, loaded.clips[1], ip::kLpfFrequency))
		    .to_equal(int64_t{kOtherValue} + 0x08000000 + moved);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(value_of(song, loaded.owner, loaded.clips[1], ip::kLpfFrequency)).to_equal(int64_t{kOtherValue} + moved);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoing the saved clip's earlier edit gives back the value it had", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		expect(set_lpf(song, loaded.owner, loaded.clips[0], kSavedValue + 0x08000000)).to_equal(Error::NONE);
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kSavedValue + 0x08000000);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(int64_t{kSavedValue});
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoing the saved clip's earlier reset gives back the value it had", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{song, song.project};
		const project::OwnerKey key{.owner = loaded.owner, .clip_id = loaded.clips[0]->id()};
		expect(deluge::edits::reset_param_values(ctx, key)).to_equal(Error::NONE);
		const int64_t reset_to = value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency);
		expect(set_lpf(song, loaded.owner, loaded.clips[0], static_cast<int32_t>(reset_to) + 0x08000000))
		    .to_equal(Error::NONE);
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(reset_to);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(int64_t{kSavedValue});
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("a route a full clip lacks refuses with nothing changed, the file saved", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		// The saved clip patches a route no clip had at the load: the save would give it to every clip
		expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::LfoGlobal1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ), 0x10000000))
		    .to_equal(true);
		project::DocParamManager* full = song.project.backed_params.writable(loaded.owner, loaded.clips[1]->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(song.project));
		expect(full).not_().to_be_null();
		if (full == nullptr) {
			return;
		}
		// A clip whose every cable slot is used: it has no slot for the LFO's route
		const std::vector<project::DocCable> held = full->cables;
		for (uint32_t c = 0; full->cables.size() < project::kMaxRoutesPerSet; c++) {
			full->cables.push_back({.depth = deluge::plugin::ParamId{0x7F000000u + c}, .polarity = 1});
		}
		save::DocumentJob job{.kind = save::DocumentKind::InstrumentPreset,
		                      .output_type = OutputType::SYNTH,
		                      .instrument = loaded.synth,
		                      .clip = loaded.clips[0]};
		(void)write(job);
		expect(job.written ? deluge::model::rebase_to_preset(song, *job.written) : Error::NONE)
		    .to_equal(Error::TooManyPatchCables);
		written(job);
		expect(std::pair{song.project.baselines.param(loaded.owner, ip::kLpfFrequency),
		                 song.project.baselines.route(loaded.owner, lfo_depth_id()).amount})
		    .to_equal(std::pair{kTrackValue, 0});
		expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(int64_t{kSavedValue});
		expect(loaded.synth->name).to_equal(std::string{"SAVED"});
		song.project.backed_params.writable(loaded.owner, loaded.clips[1]->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(song.project))->cables = held;
	});

	it("records a depth route of a route without strength at 0", _ {
		Loaded loaded = load({lpf(kSavedValue)});
		if (loaded.clips.empty()) {
			return;
		}
		// LFO 1 to the filter at no strength, and envelope 2 (the file's name) to that route's depth
		const deluge::instruments::classic::patch::CableTarget filter = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
		expect(patch(*loaded.song, loaded.owner, loaded.clips[0], PatchSource::LfoGlobal1, filter, 0)).to_equal(true);
		expect(patch(*loaded.song, loaded.owner, loaded.clips[0], PatchSource::Envelope1,
		             deluge::instruments::classic::patch::CableTarget::depth_of(params::LOCAL_LPF_FREQ, PatchSource::LfoGlobal1), 0x10000000))
		    .to_equal(true);
		save::DocumentJob job{.kind = save::DocumentKind::InstrumentPreset,
		                      .output_type = OutputType::SYNTH,
		                      .instrument = loaded.synth,
		                      .clip = loaded.clips[0]};
		const std::string text = write(job);
		expect(text).to_contain(std::string{R"(source="envelope2")"});
		const deluge::plugin::ParamId depth = deluge::bridge::cable_depth(
		    PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::depth_of(params::LOCAL_LPF_FREQ, PatchSource::LfoGlobal1));
		const auto& routes = job.written->values.owners[loaded.owner].routes;
		const auto found = routes.find(depth);
		expect(found != routes.end() ? found->second.amount : -1).to_equal(0);
	});

	it("saves and records a route's strength as heard, past which its layers reach", _ {
		Loaded loaded = load({lpf(kSavedValue)});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		const deluge::instruments::classic::patch::CableTarget filter = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
		expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::LfoGlobal2, filter, 0x30000000)).to_equal(true);
		// The route's baseline rises under the clip's strength: its layers reach 0x60000000, past the 2^30 it plays
		const deluge::plugin::ParamId depth = deluge::bridge::cable_depth(PatchSource::LfoGlobal2, filter);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			project::set_route_baseline(song.project, loaded.owner, depth, {.amount = 0x30000000, .polarity = 1}, deluge::edits::recorder());
		}
		deluge::model::follow_baselines(song, loaded.owner);
		save::DocumentJob job{.kind = save::DocumentKind::InstrumentPreset,
		                      .output_type = OutputType::SYNTH,
		                      .instrument = loaded.synth,
		                      .clip = loaded.clips[0]};
		const std::string text = write(job);
		expect(text).to_contain(std::string{"0x40000000"});
		expect(text).not_().to_contain(std::string{"0x60000000"});
		const auto& routes = job.written->values.owners[loaded.owner].routes;
		const auto found = routes.find(depth);
		expect(found != routes.end() ? found->second.amount : -1).to_equal(0x40000000);
		written(job);
		expect(song.project.baselines.route(loaded.owner, depth).amount).to_equal(0x40000000);
	});

	it("a reset clip plays a route with the polarity the preset saved", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		const deluge::instruments::classic::patch::CableTarget filter = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
		// Clip A patches LFO 2 unipolar, against the bipolar default; clip B lacks the route
		expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::LfoGlobal2, filter, 0x10000000,
		             deluge::instruments::classic::patch::CablePolarity::Unipolar))
		    .to_equal(true);
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		deluge::edits::Context ctx{song, song.project};
		expect(deluge::edits::reset_param_values(ctx, {.owner = loaded.owner, .clip_id = loaded.clips[1]->id()}))
		    .to_equal(Error::NONE);
		PatchCableSet& cables = *loaded.clips[1]->paramManager.getPatchCableSet();
		const uint8_t index = cables.getPatchCableIndex(PatchSource::LfoGlobal2, filter);
		expect(index).not_().to_equal(uint8_t{255});
		if (index != 255) {
			expect(std::pair{cables.patchCables[index].polarity, cableValueForTest(cables, cables.patchCables[index])})
			    .to_equal(std::pair{Polarity::Unipolar, int32_t{0x10000000}});
		}
	});

	it("a song save moves no baseline", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		(void)spec::saved_json(*loaded.song);
		expect(loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kTrackValue);
	});

	it("saves and reloads the moved baselines", _ {
		Loaded loaded = load({lpf(kSavedValue), lpf(kOtherValue)});
		if (loaded.clips.size() != 2) {
			return;
		}
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		const std::string json = spec::saved_json(*loaded.song);
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		SoundInstrument* synth = spec::first_synth(*again);
		const std::vector<Clip*> clips = clips_of(*again, synth);
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2 || synth == nullptr || !synth->id()) {
			return;
		}
		const project::OwnerId owner = project::OwnerId::instrument(*synth->id());
		expect(again->project.baselines.param(owner, ip::kLpfFrequency)).to_equal(kSavedValue);
		expect(std::pair{value_of(*again, owner, clips[0], ip::kLpfFrequency),
		                 value_of(*again, owner, clips[1], ip::kLpfFrequency)})
		    .to_equal(std::pair{value_of(*loaded.song, loaded.owner, loaded.clips[0], ip::kLpfFrequency),
		                        value_of(*loaded.song, loaded.owner, loaded.clips[1], ip::kLpfFrequency)});
		spec::make_current(again);
		expect(played(clips[0], 0)).to_equal(kSavedValue);
		spec::make_current(loaded.song);
	});

	it("a kit save moves each drum with a row, in any clip", _ {
		Song* song = spec::load_song(split_kit_song());
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		Kit* kit = first_of<Kit>(*song, OutputType::KIT);
		const std::vector<Clip*> clips = kit != nullptr ? clips_of(*song, kit) : std::vector<Clip*>{};
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2) {
			return;
		}
		std::vector<std::pair<project::OwnerId, Clip*>> rows;
		for (Drum* drum : kit->drums()) {
			for (Clip* clip : clips) {
				if (drum->id() && static_cast<InstrumentClip*>(clip)->getNoteRowForDrum(drum) != nullptr) {
					rows.emplace_back(project::OwnerId::drum(*drum->id()), clip);
				}
			}
		}
		expect(rows.size()).to_equal(std::size_t{2});
		// Each drum's row moves off its baseline, so the save has something to move
		std::vector<int64_t> values;
		for (const auto& [drum, clip] : rows) {
			const int32_t value = a_step_off(song->project.baselines.param(drum, ip::kLpfFrequency));
			expect(set_lpf(*song, drum, clip, value)).to_equal(Error::NONE);
			values.push_back(value);
		}
		(void)save_preset(*kit, *clips[0], OutputType::KIT);
		std::vector<int64_t> baselines;
		std::vector<int64_t> kept;
		for (const auto& [drum, clip] : rows) {
			baselines.push_back(song->project.baselines.param(drum, ip::kLpfFrequency));
			kept.push_back(value_of(*song, drum, clip, ip::kLpfFrequency));
		}
		expect(baselines).to_equal(values);
		expect(kept).to_equal(values);
	});

	it("a kit row save moves that drum", _ {
		Song* song = spec::load_song(split_kit_song());
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		Kit* kit = first_of<Kit>(*song, OutputType::KIT);
		const std::vector<Clip*> clips = kit != nullptr ? clips_of(*song, kit) : std::vector<Clip*>{};
		if (clips.size() != 2) {
			return;
		}
		auto* clip = static_cast<InstrumentClip*>(clips[0]);
		SoundDrum* saved = nullptr;
		SoundDrum* other = nullptr;
		for (Drum* drum : kit->drums()) {
			auto* sound = static_cast<SoundDrum*>(drum);
			(clip->getNoteRowForDrum(drum) != nullptr ? saved : other) = sound;
		}
		expect(saved).not_().to_be_null();
		expect(other).not_().to_be_null();
		if (saved == nullptr || other == nullptr) {
			return;
		}
		const project::OwnerId drum = project::OwnerId::drum(*saved->id());
		const project::OwnerId untouched = project::OwnerId::drum(*other->id());
		const int32_t value = a_step_off(song->project.baselines.param(drum, ip::kLpfFrequency));
		const int32_t other_baseline = song->project.baselines.param(untouched, ip::kLpfFrequency);
		expect(set_lpf(*song, drum, clip, value)).to_equal(Error::NONE);
		save::DocumentJob job{.kind = save::DocumentKind::KitRow,
		                      .output_type = OutputType::SYNTH,
		                      .drum = saved,
		                      .params = &clip->getNoteRowForDrum(saved)->paramManager};
		(void)write(job);
		written(job);
		expect(std::pair{song->project.baselines.param(drum, ip::kLpfFrequency),
		                 song->project.baselines.param(untouched, ip::kLpfFrequency)})
		    .to_equal(std::pair{value, other_baseline});
	});

	it("a MIDI preset's CCs become the track's, and a clip lacking one gains it", _ {
		std::string xml = fixture("MIDI_LAYERED.XML");
		// The second clip alone holds CC 7
		const std::size_t second = xml.find("<midiParams>", xml.find("<midiParams>") + 1);
		xml.insert(second + std::string_view{"<midiParams>"}.size(), R"(<param cc="7" valueLayered="1:40000000" />)");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		auto* midi = first_of<MIDIInstrument>(*song, OutputType::MIDI_OUT);
		const std::vector<Clip*> clips = midi != nullptr ? clips_of(*song, midi) : std::vector<Clip*>{};
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2) {
			return;
		}
		const project::OwnerId owner = project::OwnerId::instrument(*midi->id());
		expect(song->project.baselines.cc(owner, 7)).to_equal(0);
		const std::string text = save_preset(*midi, *clips[1], OutputType::MIDI_OUT);
		expect(text).to_contain(std::string{R"(p7="1073741824")"});
		expect(song->project.baselines.cc(owner, 7)).to_equal(0x40000000);
		MIDIParamCollection* ccs = clips[0]->paramManager.getMIDIParamCollection();
		expect(ccs).not_().to_be_null();
		const std::optional<int32_t> gained = ccs != nullptr && ccs->params.getParamFromCC(7) != nullptr
		                                          ? std::optional{project::getValueAtPos(ccs->playedLane(7), 0, kLength, false)}
		                                          : std::nullopt;
		expect(gained).to_equal(std::optional<int32_t>{0x40000000});
	});
});
// clang-format on

CPPSPEC_SPEC(preset_rebase)
