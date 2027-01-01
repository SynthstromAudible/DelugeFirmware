/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "model/song/song.h"
#include "base/notify/dirty_set.h"
#include "base/notify/message.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "effects/master_chain.h"
#include "instruments/classic/deluge_synth.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_engine.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_view.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/new_colour.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/lane_capture.h"
#include "model/edits/lane_changes.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/param_address_for.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_codec.h"
#include "model/fx/chain_inputs.h"
#include "model/fx/chain_params.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/lane_access.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_reads.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/row_access.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/project_bridge/song_settings_projection.h"
#include "model/sample/sample_recorder.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/clip_iterators.h"
#include "model/song/note_spelling.h"
#include "model/song/settings_publication.h"
#include "model/song/track_reconciler.h"
#include "model/song/track_state.h"
#include "model/timeline_counter.h"
#include "model/topology/render_instances.h"
#include "model/topology/track_plays.h"
#include "model/voice/voice_sample.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/sidechain/sidechain.h"
#include "modulation/sync.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "plugin/types/param.h"
#include "ports/arranger_root.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/arrangement.h"
#include "project/arrangement_codec.h"
#include "project/backed_params.h"
#include "project/codec.h"
#include "project/controller_mapping.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/edit_keep_alive.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/launch_style.h"
#include "project/main_keys.h"
#include "project/mapping_table.h"
#include "project/metadata.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_codec.h"
#include "project/reverb_settings.h"
#include "project/scale_settings.h"
#include "project/sequence_direction.h"
#include "project/shared.h"
#include "project/song_codec.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/while_recording.h"
#include "serialization/release_version.h"
#include "serialization/tree.h"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/blocking_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/document_format.h"
#include "storage/flash_storage.h"
#include "storage/load/song_loader.h"
#include "storage/save/view_record.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/audio_format_helpers.h"
#include "util/colour_seed.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/outcome.h"
#include "util/render_model_writes.h"

#include <cstring>
#include <etl/string.h>
#include <stdint.h>

import std;
import deluge.base.text.number_format;
import deluge.base.text.hex;
import deluge.base.text.ascii;
import deluge.dsp.core;
import deluge.serialization.value;

extern "C" {}

extern "C" void deluge_seed_colours(uint32_t seed) {
	deluge::pin_colour_seed(seed);
	if (currentSong != nullptr) {
		currentSong->set_colour_seed(seed);
	}
}

namespace params = deluge::modulation::params;

/// Do not call in static/global constructors, song won't exist yet.
/// Tolerates a null currentSong: during deleteOldSongBeforeLoadingNew() the global is
/// nulled before ~Song() tears down its clips, and ~Clip() calls back in here. On the
/// MCU the null deref read mapped-but-garbage memory (branch harmlessly not taken); on
/// the host 0x0 is unmapped and faults, so return nullptr for the same observable result.
Clip* getCurrentClip() {
	return currentSong ? currentSong->getCurrentClip() : nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
InstrumentClip* getCurrentInstrumentClip() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->type == ClipType::INSTRUMENT) {
		return (InstrumentClip*)currentClip;
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
AudioClip* getCurrentAudioClip() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->type == ClipType::AUDIO) {
		return (AudioClip*)currentClip;
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
Output* getCurrentOutput() {
	return currentSong->getCurrentClip()->output;
}

/// Do not call in static/global constructors, song won't exist yet
Kit* getCurrentKit() {
	Clip* currentClip = currentSong->getCurrentClip();
	if (currentClip->output->type == OutputType::KIT) {
		return static_cast<Kit*>(currentClip->output);
	}
	return nullptr;
}

/// Do not call in static/global constructors, song won't exist yet
Instrument* getCurrentInstrument() {
	auto currentClip = currentSong->getCurrentClip();
	if (currentClip == nullptr) {
		return nullptr;
	}
	auto output = currentClip->output;
	if (output == nullptr) {
		return nullptr;
	}
	auto outputType = output->type;
	if (outputType == OutputType::AUDIO || outputType == OutputType::NONE) {
		return nullptr;
	}

	return static_cast<Instrument*>(output);
}

/// Do not call in static/global constructors, song won't exist yet
OutputType getCurrentOutputType() {
	return currentSong->getCurrentClip()->output->type;
}

using namespace deluge;
using deluge::project::SessionMacroKind;

namespace {
/// AudioEngine::retiredPending() when the last Song was constructed. Relaxed, because it is evidence, not
/// synchronisation (see Song::retiredPendingAtLastConstruction()).
std::atomic<int32_t> g_retiredPendingAtLastConstruction{-1};
} // namespace

namespace {

/// @brief The engine takes what a write left in drum @p id's record: the drum store's written callback, with the
/// song as @p context.
void drumRecordWritten(const uint32_t& id, void* context) {
	deluge::model::note_plays_written(); // what the render plays from the row: the next pass builds the table
	auto& song = *static_cast<Song*>(context);
	for (Output* const first : {song.live.media.first_output.head(), song.live.parked.parked().head()}) {
		for (Output* output = first; output != nullptr; output = output->next) {
			if (output->type != OutputType::KIT) {
				continue;
			}
			if (Drum* drum = static_cast<Kit*>(output)->drum(deluge::project::KitRowId{id}); drum != nullptr) {
				if (drum->model() == &song.project) {
					drum->projectRecord();
				}
				return;
			}
		}
	}
}

/// @brief A write left in an output's record: the output store's written callback. What the render plays from the
///        output, and from any output its monitoring names, may have changed: the next pass builds the table.
void outputRecordWritten(const uint32_t& /*id*/, void* /*context*/) {
	deluge::model::note_plays_written();
}

} // namespace

Song::Song() {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Fresh}; // a new song: its records are built here, nothing holds them
	project.drum_structure.by_id.on_written(&drumRecordWritten, this);
	project.output_structure.by_id.on_written(&outputRecordWritten, this);
	live.followers.follow_on(*this, live.feed);
	live.drum_hibernation.follow_retains(*this);
	live.parked.follow_retains(*this);
	deluge::bridge::install_lane_access(*this);
	deluge::bridge::install_row_access(*this);
	deluge::model::install_row_publishing(*this);
	g_retiredPendingAtLastConstruction.store(static_cast<int32_t>(AudioEngine::retiredPending()),
	                                         std::memory_order_relaxed);
	arrangementClipsMayLackInstances = false;
	colourSeed_ = deluge::initial_colour_seed();
	{
		const deluge::project::RecordWriter<deluge::project::SongSettings> settings =
		    project.settings.write(deluge::edits::sink<deluge::project::SongSettingsRecord>(project));
		settings->clock_scale = FlashStorage::defaultMagnitude;
		settings->sync_scaling = {};
		settings->disabled_scales = FlashStorage::defaultDisabledScales;
		settings->groove.swing_amount = 0;
		settings->groove.swing_interval = static_cast<SyncLevel>(FlashStorage::defaultSwingInterval);
		deluge::project::ReverbSettings& reverb = settings->reverb;
		reverb.room_size = (float)30 / 50;
		reverb.damping = (float)36 / 50;
		reverb.hpf = 0;
		reverb.lpf = (float)50 / 50;
		reverb.width = 1;
		reverb.pan = 0;
		reverb.sidechain_volume = deluge::modulation::sidechain_volume_from_preset(-1);
		reverb.sidechain_shape = -601295438;
		reverb.sidechain_sync = SYNC_LEVEL_8TH;
		reverb.model = deluge::project::ReverbModel::MUTABLE;
	}
	live.sync_scaling_clip = nullptr;
	runtimeView.currentClip = nullptr;
	project.metadata.slot = deluge::project::kNoSlot;
	project.metadata.sub_slot = -1;

	persistentView.xScroll[NAVIGATION_CLIP] = 0;
	persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 0;
	persistentView.xScrollForReturnToSongView = 0;

	persistentView.xZoom[NAVIGATION_CLIP] =
	    increaseMagnitude(kDefaultClipLength, settings().clock_scale - kDisplayWidthMagnitude);
	persistentView.xZoom[NAVIGATION_ARRANGEMENT] = kDefaultArrangerZoom << settings().clock_scale;
	persistentView.xZoomForReturnToSongView = persistentView.xZoom[NAVIGATION_CLIP];

	persistentView.tripletsOn = false;

	persistentView.affectEntire = false;

	runtimeView.fillModeActive = false;

	project.scale.key = deluge::project::new_song_key();

	persistentView.songViewYScroll = 1 - kDisplayHeight;
	persistentView.arrangementYScroll = -kDisplayHeight;

	anyClipsSoloing = false;
	anyOutputsSoloingInArrangement = false;

	live.media.first_output = nullptr;

	persistentView.lastClipInstanceEnteredStartPos = -1;
	persistentView.arrangerAutoScrollModeActive = false;

	runtimeView.paramsInAutomationMode = false;

	// setup base compressor gain to match 1.0
	live.master_channel.core().compressor().dsp().set_base_gain(0.85f);

	// initialize automation arranger view variables
	lastSelectedParamShortcutX = kNoSelection;
	lastSelectedParamShortcutY = kNoSelection;
	lastSelectedParamArrayPosition = 0;
	// end initialize of automation arranger view variables

	masterTransposeInterval = 0;

	project.metadata.dir_path = "SONGS";
	project.metadata.file_extension = deluge::storage::extensionOf(deluge::storage::kSongSaveFormat);

	thresholdRecordingMode = FlashStorage::defaultThresholdRecordingMode;
	// The master plays its chain record from the start: a read of its effects lands in the record.
	deluge::bridge::adoptChainState(*live.master_channel.effectsOwner(), project,
	                                deluge::project::ChainAddress{.kind = deluge::project::ChainAddress::Kind::SONG},
	                                deluge::project::ChainHome::MASTER);
}

namespace {
/// Songs destroyed while the render could still reach them. Always on; relaxed, because it is evidence, not
/// synchronisation: a Song may be destroyed on one tier while the count is read on another.
std::atomic<int32_t> g_songsDestroyedWhileReachable{0};

/// Whether @p sound is still in the Sound registry the render walks.
bool soundRegistered(Sound const* sound) {
	return AudioEngine::sounds.walk([sound](const auto& all) { return std::ranges::find(all, sound) != all.end(); });
}

/// Whether any Sound of an output in the list starting at @p first is still in the Sound registry.
bool anySoundRegistered(Output const* first) {
	for (Output const* output = first; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			if (soundRegistered(static_cast<SoundInstrument const*>(output))) {
				return true;
			}
		}
		else if (output->type == OutputType::KIT) {
			for (Drum const* d : static_cast<Kit const*>(output)->drums()) {
				if (d->type == DrumType::SOUND && soundRegistered(static_cast<SoundDrum const*>(d))) {
					return true;
				}
			}
		}
	}
	return false;
}
} // namespace

int32_t Song::songsDestroyedWhileReachable() {
	return g_songsDestroyedWhileReachable.load(std::memory_order_relaxed);
}

int32_t Song::retiredPendingAtLastConstruction() {
	return g_retiredPendingAtLastConstruction.load(std::memory_order_relaxed);
}

Song::~Song() {
	deluge::modulation::forgetRecordEvents(*this);
	live.drum_hibernation.let_go_all(*this);             // nothing can re-add their rows now
	live.unlisted_clips.let_go_all(*this);               // nor any clip under its id
	deluge::channel::free_pending_made_clips(*this);     // nor a take's clip the render made since the last commit
	deluge::channel::forget_recording_starts();          // nor a recording begun whose undo it will not hold
	deluge::channel::forget_recording_changes_of(*this); // nor what a take of it changed
	deluge::channel::forget_dropped_clips();             // nor a discard of a clip it frees with itself
	if (currentSong == this || anySoundRegistered(live.media.first_output)
	    || anySoundRegistered(live.parked.parked().head())) {
		g_songsDestroyedWhileReachable.fetch_add(1, std::memory_order_relaxed);
	}

	// Delete existing Clips, if any
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];
		deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}

	for (int32_t c = 0; c < std::ssize(live.clips.arrangement_only_clips); c++) {
		Clip* clip = live.clips.arrangement_only_clips[c];
		deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}

	// Free all ParamManagers which are backed up
	deleteAllBackedUpParamManagers();

	deleteAllOutputs(live.media.first_output.link());
	live.parked.let_go_all(*this);
}

#include "host/chains/params.h"
#include "libdeluge/system.h"
#include "model/model_log.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_serialization.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_walk.h"
#include "model/topology/track_table.h"
#include "modulation/params/lane_publication.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/param_layers.h"
#include "project/param_notices.h"
#include "util/sound_menu_open.h"
#include "util/structural_edit_probe.h"

import deluge.music.key_change;
import deluge.music.western;
import deluge.base.contract;
import deluge.base.numeric.int_limits;
import deluge.base.profile;

using namespace deluge::site::literals;

using deluge::model::model_log;

using deluge::storage::load::songLoader;

namespace {
// Relocate a ParamSet's read-populated own DOM store into the project tree `dest`, then re-bind the engine set to the
// tree copy. initParams and the DOM-first read already put the authoritative scalar and nodes in the own store, so
// this moves them into the tree with no engine-to-store copy (unlike toDocParamSet, which reads what plays for
// base): the engine is never the source of the persisted scalar. The set's kind picks its store in `mgr`.
void relocateParamStoreToTree(ParamSet* set, deluge::project::DocParamManager& mgr,
                              const deluge::bridge::ParamStoreHandle& handle) {
	std::optional<deluge::project::DocParamSet>& dest = *deluge::bridge::storeFor(mgr, set->getParamKind());
	set->bindDomStore(); // ensure the own store exists (the read normally created it) before relocating
	dest = std::move(*set->domStore());
	set->bindTreeStore(handle);
}
} // namespace

Clip* Song::getCurrentClip() {
	return runtimeView.currentClip;
}

// It's not super clear to me why this isn't done as part of the constructor.
void Song::bindSongParamStore() {
	UnpatchedParamSet* unpatchedEngine = paramManager.getUnpatchedParamSet();
	std::optional<deluge::project::DocParamSet>& songSlot =
	    deluge::bridge::globalEffectableStoreOf(project.master_params);
	if (!songSlot) {
		songSlot = deluge::bridge::toDocParamSet(*unpatchedEngine);
	}
	deluge::project::DocParamSet& store = *songSlot;
#if ALPHA_OR_BETA_VERSION
	// DOM/engine song-global param-count mismatch
	deluge::contract::check(static_cast<int32_t>(store.params.size()) == unpatchedEngine->getNumParams(), "E4B0"_f);
#endif
	// idempotent if the <songParams> path already bound it
	unpatchedEngine->bindTreeStore({.model = &project, .owner = deluge::bridge::SongMaster{}});
}

void Song::takeSongBaselines() {
	bindSongParamStore();
	deluge::project::take_song_baselines(project, deluge::edits::recorder());
	UnpatchedParamSet& set = *paramManager.getUnpatchedParamSet();
	set.setBaselineOwner(&project, deluge::project::OwnerId::song());
	deluge::modulation::markLanesChanged(set);
}

void Song::setupDefault() {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Fresh}; // a new song's defaults: nothing holds its records yet
	runtimeView.inClipMinderViewOnLoad = true;

	seedRandom();
	colourSeed_ = deluge::initial_colour_seed();

	setBPM(FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_TEMPO));
	deluge::project::SongSettings defaults = settings();
	defaults.groove.swing_amount =
	    static_cast<int8_t>(FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_SWING_AMOUNT) - 50);
	project.scale.key.root = FlashStorage::drawDefaultRange(FlashStorage::DEFAULT_RANGE_KEY);

	// Do scale
	const deluge::music::ScaleRegistry& scales = deluge::music::built_in_scales();
	defaults.disabled_scales = deluge::music::with_one_enabled(scales, FlashStorage::defaultDisabledScales);
	const deluge::music::DefaultScale defaultScale =
	    deluge::music::default_scale_from_flash_code(FlashStorage::defaultScale);
	deluge::music::ScaleId whichScale = scales.first();
	if (const auto* preset = std::get_if<deluge::music::ScaleId>(&defaultScale)) {
		whichScale = *preset;
	}
	else if (std::holds_alternative<deluge::music::RandomScale>(defaultScale)) {
		do {
			whichScale = *scales.at(static_cast<std::size_t>(random(static_cast<int32_t>(scales.size()) - 1)));
		} while (defaults.disabled_scales.contains(whichScale));
	}
	// The user scale and no scale start at the first preset: the user scale isn't stored with the default, and with
	// no scale mode the *song* still needs a scale.

	// Whichever scale we ended up with, make sure it's enabled.
	defaults.disabled_scales.remove(whichScale);
	writeSettings(defaults);

	project.scale.key.mode = scales.get(whichScale).steps;

	thresholdRecordingMode = FlashStorage::defaultThresholdRecordingMode;
	takeSongBaselines();
}

void noteOutputListEdit(const Song* song) {
	if (song == currentSong) {
		deluge::noteStructuralEdit(deluge::StructuralContainer::OUTPUT_LIST);
		deluge::markMappingIndexStale();
		deluge::bridge::mark_topology_dirty();
	}
}

void ClipArray::note_storage_edit() const {
	deluge::noteStructuralEdit(deluge::StructuralContainer::CLIP_ARRAY);
}

void ClipArray::noteEdit() const {
	note_storage_edit();
	if (currentSong != nullptr
	    && (this == &currentSong->live.clips.session_clips
	        || this == &currentSong->live.clips.arrangement_only_clips)) {
		deluge::markMappingIndexStale();
		deluge::bridge::mark_topology_dirty();
	}
}

void Song::deleteAllOutputs(Output** prevPointer) {

	while (*prevPointer) {
		Output* toDelete = *prevPointer;
		{
			AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
			noteOutputListEdit(this);
			*prevPointer = toDelete->next;
		}

		// toDelete is already unlinked, so this only visits outputs that are still alive
		clearRecordingFromReferencesTo(toDelete);

		void* toDealloc = dynamic_cast<void*>(toDelete);
		toDelete->~Output();
		delugeDealloc(toDealloc);
	}
}

void Song::deleteAllBackedUpParamManagers() {
	// The song is going: its clips may be gone already and its model goes whole, so only the sets owners hold for
	// clips are let go here (the clipless sets go with their owners)
	std::vector<deluge::bridge::ParamHolder> owners;
	deluge::bridge::for_each_held(
	    *this, [&](deluge::bridge::ParamHolder owner, uint32_t, ParamManager&) { owners.push_back(owner); });
	for (deluge::bridge::ParamHolder owner : owners) {
		deluge::bridge::held_of(owner)->clear();
	}
}

void Song::deleteAllBackedUpParamManagersWithClips() {
	deluge::bridge::drop_clip_keyed_params(*this);
}

bool Song::completeBlankPreset(const deluge::storage::AcquireResult& acquired) {
	if (acquired.instrument == nullptr || blankPresetClip == nullptr || blankPresetInstrument == nullptr) {
		// Nothing on the card to take: the default synth stays, and the walk's error is not shown.
		return false;
	}
	if (acquired.alreadyInSong || acquired.instrument == blankPresetInstrument) {
		// The walk landed on an Instrument the song already holds: there is nothing to swap, and replaceInstrument()
		// freezes (i009) on an Instrument already in its output list.
		return false;
	}
	if (blankPresetClip->output != blankPresetInstrument || blankPresetInstrument->editedByUser
	    || live.clips.session_clips.getIndexForClip(blankPresetClip) < 0) {
		// The user got to the clip first. The delivery's cleanup deletes the preset, which was never added here.
		return false;
	}
	// replaceInstrument() hands the replaced Instrument's MIDI input to its replacement, which keeps a clip's input
	// when the user changes its preset. The default synth has an input only if the user learned one before the preset
	// arrived; otherwise the preset keeps the input it was saved with.
	const bool defaultSynthHasInput = blankPresetInstrument->midiInput.containsSomething();
	const LearnedMIDI presetInput = acquired.instrument->midiInput;
	replaceInstrument(blankPresetInstrument, acquired.instrument);
	if (!defaultSynthHasInput) {
		if (acquired.instrument->id()) {
			(void)deluge::edits::learnedMappingIn(*this, deluge::project::TrackInputTarget{*acquired.instrument->id()},
			                                      presetInput);
		}
		else { // not one of the song's bindings yet: the instrument keeps its input, and joins the table with it
			acquired.instrument->midiInput = presetInput;
		}
	}
	blankPresetInstrument = nullptr;
	blankPresetClip = nullptr;
	return true;
}

bool Song::mayDoubleTempo() {
	return ((timing().samples_per_timer_tick_big >> 33) > kMinTimePerTimerTick);
}

// Returns true if a Clip created
bool Song::ensureAtLeastOneSessionClip() {
	// If no Clips added, make just one blank one - we can't have none!
	if (!live.clips.session_clips.empty()) {
		return false;
	}

	// A Song must have a Clip and an Instrument, and there's no recovering from running out of RAM this early
	const auto outOfRam = [] [[noreturn]] {
		// NOTIFY-DEFERRED: fatal path, never returns to the tick
		deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
		while (1) {}
	};

	void* memory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (!memory) {
		outOfRam();
	}
	InstrumentClip* firstClip = new (memory) InstrumentClip(*this);

	if (!live.clips.session_clips.insertClipAt(firstClip, 0)) {
		firstClip->~InstrumentClip();
		delugeDealloc(memory);
		outOfRam();
	}

	firstClip->setLoopLength(kDefaultClipLength << settings().clock_scale);

	ParamManager newParamManager; // Deliberate don't set up.

	// The built-in default synth, with no card read at all. The first SYNTHS preset replaces it once the interaction
	// tier is running: this runs before that tier exists (boot), and in clear-song on a Song that is not yet current,
	// so blankPresetPending is how it asks. See InstrumentLoad::routine() and completeBlankPreset().
	Instrument* newInstrument = StorageManager::createNewInstrument(OutputType::SYNTH, &newParamManager);

	// TODO: Clean this up and get rid of infinite loop traps (proper error recovery)

	// If that failed (really unlikely) we're really screwed
	if (!newInstrument) {
		outOfRam();
	}

	newInstrument->setDirPath("SYNTHS");
	newInstrument->setName("0");

	((SoundInstrument*)newInstrument)->setupAsDefaultSynth(&newParamManager);

	newInstrument->loadAllAudioFiles(true);

	firstClip->setAudioInstrument(newInstrument, this, true, &newParamManager);
	// TODO: error checking?
	addOutput(newInstrument);

	runtimeView.currentClip = firstClip;

	blankPresetPending = true;
	blankPresetInstrument = newInstrument;
	blankPresetClip = firstClip;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(firstClip);

	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session) {
		session.reSyncClip(modelStackWithTimelineCounter, true);
	}

	newInstrument->setActiveClip(modelStackWithTimelineCounter);
	deluge::model::clip_writes::adopt(*this, *firstClip);

	return true;
}

/* Chromatic or in-key transposition.
   If chromatic == true, offset is measured in semitones.
   if not, offset is measured in steps in the current modeNotes array.
   */
void Song::transposeAllScaleModeClips(int32_t offset, bool chromatic, DetachedRowsSink* sink) {
	int32_t semitones;
	int32_t yNoteOnBottomRow;

	if (!chromatic) {
		const deluge::music::Key oldKey = project.scale.key;
		// The mode is rotated, then every note and the root shifted, so that accidentals keep their place beside their
		// anchors; their markers are chosen against the key as it will be once shifted.
		const deluge::music::InKeyTranspose inKey = deluge::music::in_key_transpose(oldKey.mode, offset);
		semitones = inKey.semitones;
		(void)replaceMusicalMode(inKey.change, false, deluge::music::AccidentalHandling::FollowAnchor, semitones, sink);

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

		deluge::music::Key newKey = project.scale.key;
		newKey.root += semitones;

		ClipArray* clipArray = &live.clips.session_clips;
		for (uint8_t iClipTypes = 0; iClipTypes < 2; iClipTypes++) {
			if (iClipTypes == 1) {
				clipArray = &live.clips.arrangement_only_clips;
			}
			for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
				Clip* clip = (*clipArray)[c];
				if (clip->type != ClipType::INSTRUMENT) {
					continue;
				}
				if (clip->output->type == OutputType::KIT) {
					continue;
				}

				InstrumentClip* instrumentClip = (InstrumentClip*)clip;
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
				    modelStack->addTimelineCounter(instrumentClip);
				if (instrumentClip->isScaleModeClip()) {
					if (clip->output->type == OutputType::MIDI_OUT
					    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
						// Must not transpose MIDI clips that are routed to transpose, ie note rows
						// stay exactly the same.
						// Just have to scroll the clip so that the change in song root note
						// does not visually move the notes on the grid.
						yNoteOnBottomRow = oldKey.note_at(instrumentClip->yScroll);
						instrumentClip->yScroll = newKey.scale_position(yNoteOnBottomRow);
					}
					else {
						instrumentClip->transpose(semitones, modelStackWithTimelineCounter);
					}
				}
			}
		}
		project.scale.key = newKey;
	}
	else {
		semitones = offset;
		transposeAllScaleModeClips(semitones);
	}
}

void Song::transposeAllScaleModeClips(int32_t interval) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->output->type == OutputType::KIT) {
			continue;
		}

		if (instrumentClip->isScaleModeClip()) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(instrumentClip);
			instrumentClip->transpose(interval, modelStackWithTimelineCounter);
		}
	}

	project.scale.key.root += interval;
}

bool Song::anyScaleModeClips() {
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->isScaleModeClip()) {
			return true;
		}
	}
	return false;
}

deluge::music::PitchClassSet Song::notesInScaleModeClips() {
	deluge::music::PitchClassSet notes;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip->isScaleModeClip()) {
			instrumentClip->seeWhatNotesWithinOctaveArePresent(notes, project.scale.key);
		}
	}
	return notes;
}

deluge::music::PitchClassSet Song::anchorsInScaleModeClips(const deluge::music::Key& lineageKey,
                                                           InstrumentClip* clipToSkip) {
	deluge::music::PitchClassSet notes;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip != clipToSkip && instrumentClip->isScaleModeClip()) {
			instrumentClip->seeWhatAnchorsWithinOctaveArePresent(notes, project.scale.key, lineageKey);
		}
	}
	return notes;
}

void Song::setRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor) {
	changeRootNote(newRootNote, clipToAvoidAdjustingScrollFor, nullptr);
}

void Song::setRootNoteForClipEnteringScaleMode(int32_t newRootNote, InstrumentClip& clip) {
	changeRootNote(newRootNote, &clip, &clip);
}

void Song::changeRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor,
                          InstrumentClip* clipEnteringScaleMode) {
	// Setting the new root affects how anchorsInScaleModeClips() reads the notes, so it comes first. Accidentals
	// (notes outside the old key) must not influence the new scale: they count as the old key's notes they hang off.
	int32_t oldRootNote = project.scale.key.root;
	const deluge::music::Key oldKey = project.scale.key;
	project.scale.key.root = newRootNote;

	int32_t oldNumModeNotes = project.scale.key.mode.count();
	deluge::music::PitchClassSet notesWithinOctavePresent = anchorsInScaleModeClips(oldKey, clipEnteringScaleMode);
	if (clipEnteringScaleMode != nullptr) {
		// A clip entering scale mode takes on the key: its notes outside it become accidentals rather than changing
		// the scale. They are judged against the new root, the key the clip is entering.
		clipEnteringScaleMode->seeWhatAnchorsWithinOctaveArePresent(notesWithinOctavePresent, project.scale.key,
		                                                            project.scale.key);
	}

	// We don't want to reuse "OTHER SCALE", we want the Deluge to guess a new scale. If the previous scale fits the
	// notes present in the clips, go back to it. Entering scale mode keeps a user scale too.
	bool previousScaleFits = (std::holds_alternative<deluge::music::ScaleId>(project.scale.key.scale_choice())
	                          || clipEnteringScaleMode != nullptr)
	                         && notesWithinOctavePresent.is_subset_of(project.scale.key.mode);
	if (!previousScaleFits) {
		project.scale.key.mode = notesWithinOctavePresent.implied_scale();
		// If this is not a preset, save as the current user scale.
		if (!deluge::music::built_in_scales().match(project.scale.key.mode)) {
			project.scale.user_scale_notes = project.scale.key.mode;
		}
	}

	// Adjust scroll for Clips with the scale. Crudely - not as high quality as happens for the Clip being processed
	// in enterScaleMode();
	int32_t numMoreNotes = (int32_t)project.scale.key.mode.count() - oldNumModeNotes;

	// Compensation for the change in root note itself
	int32_t rootNoteChange = project.scale.key.root - oldRootNote;
	int32_t rootNoteChangeEffect = rootNoteChange * (deluge::music::kStepsPerOctave - project.scale.key.mode.count())
	                               / deluge::music::kStepsPerOctave; // I wasn't quite sure whether this should use
	                                                                 // key.mode.count() or oldNumModeNotes

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (instrumentClip != clipToAvoidAdjustingScrollFor && instrumentClip->isScaleModeClip()) {
			// Compensation for the change in number of mode notes
			int32_t oldScrollRelativeToRootNote = instrumentClip->yScroll - oldRootNote;
			int32_t numOctaves = oldScrollRelativeToRootNote / oldNumModeNotes;

			instrumentClip->yScroll += numMoreNotes * numOctaves + rootNoteChangeEffect;
		}
	}
}

/* Moves the intervals in the current modeNotes by some number of steps
    in a circular way. For example, starting in major
    and going up one step (change == 1) results in Dorian:
    major =             [0,2,4,5,7,9,11](12)
    intervals            [2 2 1 2 2 2  1]
    intervals rotated    [2 1 2 2 2 1  2]
    new mode (Dorian)=  [0,2,3,5,7,9,10](12)
    */
void Song::rotateMusicalMode(int8_t change, int32_t pendingTranspose, DetachedRowsSink* sink) {
	(void)replaceMusicalMode(deluge::music::mode_rotation(project.scale.key.mode, change), false,
	                         deluge::music::AccidentalHandling::FollowAnchor, pendingTranspose, sink);
}

/* Changes the musical mode of all scale mode clips, by
   supplying an array of deltas in semitones */
Error Song::replaceMusicalMode(const deluge::music::KeyChange& changes, bool affectMIDITranspose,
                               deluge::music::AccidentalHandling accidentalHandling, int32_t pendingTranspose,
                               DetachedRowsSink* sink) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	Error error = Error::NONE;
	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (!affectMIDITranspose && instrumentClip->output->type == OutputType::MIDI_OUT
		    && ((NonAudioInstrument*)instrumentClip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
			// Must not transpose MIDI clips that are routed to transpose.
			continue;
		}
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);
		std::vector<DetachedRow>* detached = sink != nullptr ? sink->rows_for(*instrumentClip) : nullptr;
		const std::expected<bool, Error> done = instrumentClip->replaceMusicalMode(
		    changes, modelStackWithTimelineCounter, accidentalHandling, pendingTranspose, detached);
		if (!done && error == Error::NONE) {
			error = done.error(); // that clip's notes stay where they were: in the new key they are accidentals
		}
	}

	project.scale.key.mode = deluge::music::target_scale(changes);
	if (error != Error::NONE) {
		deluge::base::notify::notice(error); // a clip whose notes could not move: in the new key they are accidentals
	}
	return error;
}

// Flattens or sharpens a given note-within-octave in the current scale. Accidentals keep their pitch.
void Song::changeMusicalMode(uint8_t yVisualWithinOctave, int8_t change, DetachedRowsSink* sink) {
	(void)replaceMusicalMode(deluge::music::degree_change(project.scale.key.mode, yVisualWithinOctave, change), true,
	                         deluge::music::AccidentalHandling::KeepPitch, 0, sink);
}

bool Song::areAllClipsInSectionPlaying(int32_t section) {
	if (getAnyClipsSoloing()) {
		return false;
	}

	for (int32_t l = 0; l < std::ssize(live.clips.session_clips); l++) {
		Clip* clip = live.clips.session_clips[l];
		if (clip->section() == section && !isClipActive(clip)) {
			return false;
		}
	}

	return true;
}

const deluge::project::SongSettings& Song::settings() const {
	if (deluge::note_settings_record_read()) [[unlikely]] {
		return deluge::model::played_settings_record(*this);
	}
	return *project.settings.get();
}

const deluge::project::SongSettings& Song::settings_as_played() const {
	return deluge::memory::onRenderTier() ? deluge::model::played_settings_record(*this) : *project.settings.get();
}

uint32_t Song::getInputTickScale() {
	if (deluge::memory::onRenderTier()) {
		if (const deluge::model::SettingsPart* part = deluge::model::played_settings(*this); part != nullptr) {
			return part->input_tick_scale;
		}
	}
	if (!live.sync_scaling_clip) {
		return 3;
	}
	uint32_t inputTickScale = live.sync_scaling_clip->loopLength();
	while (!(inputTickScale & 1)) {
		inputTickScale >>= 1;
	}
	return inputTickScale;
}

std::optional<uint32_t> Song::sync_scaling_clip_id() const {
	if (deluge::memory::onRenderTier()) {
		if (const deluge::model::SettingsPart* part = deluge::model::played_settings(*this); part != nullptr) {
			return part->sync_clip_id;
		}
	}
	return live.sync_scaling_clip != nullptr ? std::optional<uint32_t>{live.sync_scaling_clip->id()} : std::nullopt;
}

Clip* Song::getSyncScalingClip() {
	return live.sync_scaling_clip;
}

void Song::seedBendRangesFromEngine(Clip& clip) {
	// A clip or row the file gave no ranges plays its expression set's (the device default, when the set was made at
	// load); the clip's values and the rows' records hold those, so they read what plays.
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	auto& instrumentClip = static_cast<InstrumentClip&>(clip);
	if (const ExpressionParamSet* expression = instrumentClip.paramManager.getExpressionParamSet()) {
		// A load's seed: no step holds it (as the rows' seed below)
		auto& values = instrumentClip.docClip_->fields.values;
		values.bend_range = values.bend_range.value_or(expression->bendRange(BEND_RANGE_MAIN));
		values.bend_range_mpe = values.bend_range_mpe.value_or(expression->bendRange(BEND_RANGE_FINGER_LEVEL));
	}
	for (int32_t i = 0; NoteRow* row = instrumentClip.noteRows.tryGet(i); i++) {
		const ExpressionParamSet* expression = row->params().getExpressionParamSet();
		if (expression != nullptr && row->docNoteRow_ != nullptr && !row->docNoteRow_->bend_range) {
			row->docNoteRow_->bend_range = expression->bendRange(BEND_RANGE_FINGER_LEVEL);
		}
	}
}

namespace {

/// @brief @p settings' clock scale and sync offset follow the input tick scale going from @p old_scale to
///        @p new_scale: the clock scale keeps the input clock's ticks about the same length, the offset keeps, say,
///        8th-notes looking about the same length on the displayed tempo.
void rescale_for_input_ticks(deluge::project::SongSettings& settings, uint32_t old_scale, uint32_t new_scale) {
	uint32_t scaled = new_scale;
	if ((float)scaled * 1.41 < old_scale) {
		do {
			scaled *= 2;
			settings.clock_scale++;
		} while ((float)scaled * 1.41 < old_scale);
	}
	else {
		while ((float)old_scale * 1.41 < scaled) {
			old_scale *= 2;
			settings.clock_scale--;
		}
	}

	uint32_t from_three = 3;
	scaled = new_scale;
	settings.sync_scaling.offset_from_bpm = 0;
	if ((float)scaled * 1.41 < from_three) {
		do {
			scaled *= 2;
			settings.sync_scaling.offset_from_bpm--;
		} while ((float)scaled * 1.41 < from_three);
	}
	else {
		while ((float)from_three * 1.41 < scaled) {
			from_three *= 2;
			settings.sync_scaling.offset_from_bpm++;
		}
	}
}

/// @return The record's sync-scaling clip for @p clip.
std::optional<uint32_t> sync_clip_id(const Clip* clip) {
	return clip != nullptr ? std::optional<uint32_t>{clip->id()} : std::nullopt;
}

} // namespace

void Song::setSyncScalingClipRaw(Clip* clip) {
	live.sync_scaling_clip = clip;
	deluge::project::SongSettings after = settings();
	after.sync_scaling.clip_id = sync_clip_id(clip);
	writeSettings(after);
}

void Song::setInputTickScaleClip(Clip* clip) {
	const uint32_t oldScale = getInputTickScale();
	live.sync_scaling_clip = clip;
	deluge::project::SongSettings after = settings();
	after.sync_scaling.clip_id = sync_clip_id(clip);
	rescale_for_input_ticks(after, oldScale, getInputTickScale());
	writeSettings(after);
}

void Song::inputTickScalePotentiallyJustChanged(uint32_t oldScale) {
	deluge::project::SongSettings after = settings();
	rescale_for_input_ticks(after, oldScale, getInputTickScale());
	writeSettings(after);
}

deluge::playback::ClockTiming Song::timing() const {
	if (currentSong == this) {
		return playbackHandler.clock();
	}
	return deluge::playback::ClockTiming::of(settings());
}

void Song::writeSettings(const deluge::project::SongSettings& after) {
	if (after == settings()) {
		return;
	}
	deluge::playback::noteInteractionOwnedWrite(deluge::playback::InteractionOwned::SongSettingsRecord);
	const deluge::project::Shared<deluge::project::SongSettings> before = project.settings.version();
	*project.settings.write(deluge::edits::sink<deluge::project::SongSettingsRecord>(project)) = after;
	deluge::bridge::project_song_settings(*this, *before);
}

// This is a little bit of an ugly hack - normally this is true, but we'll briefly set it to false while doing that
// "revert" that we do when (re)lengthening a Clip
bool allowResyncingDuringClipLengthChange = true;

void Song::changeFillMode(bool on) {
	runtimeView.fillModeActive = on;

	// A clip view peeks fill notes while fill is held: its rows draw again, and the global controls' SYNC_SCALING LED
	// shows it when that button is the fill action.
	deluge::base::notify::raise(deluge::base::notify::Dirty::FillMode);
}

void Song::loadNextSong() {
	songLoader.queueLoadNextSongIfAvailable(1);
}

// The data part records into no undo step (a shortening's trims included); the runtime follows, resyncing the clip
// unless mayReSyncClip is false.
void Song::setClipLength(Clip* clip, uint32_t newLength, bool mayReSyncClip) {
	const uint32_t oldLength = clip->loopLength();
	set_clip_length_data(clip, newLength);
	deluge::edits::runtime::clip_length_changed(*this, *clip, oldLength, mayReSyncClip);
}

void Song::set_clip_length_data(Clip* clip, uint32_t new_length) {
	const uint32_t old_length = clip->loopLength();
	if (clip == live.sync_scaling_clip) {
		const uint32_t old_scale = getInputTickScale();
		clip->setLoopLength(new_length);
		inputTickScalePotentiallyJustChanged(old_scale);
	}
	else {
		clip->setLoopLength(new_length);
	}
	if (new_length < old_length) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, this)->addTimelineCounter(clip);
		clip->lengthChanged(stack, static_cast<int32_t>(old_length));
	}
}

void Song::doubleClipLength(InstrumentClip* clip) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, this)->addTimelineCounter(clip);

	int32_t oldLength = clip->loopLength();

	uint32_t oldScale = getInputTickScale();

	clip->increaseLengthWithRepeats(modelStack, oldLength << 1, IndependentNoteRowLengthIncrease::DOUBLE, false,
	                                /*repeatLanes=*/false);

	if (clip == live.sync_scaling_clip) {
		inputTickScalePotentiallyJustChanged(oldScale);
	}

	clip->output->clipLengthChanged(*this, clip, oldLength);

	if (playbackHandler.isEitherClockActive() && isClipActive(clip)) {
		currentPlaybackMode->reSyncClip(modelStack);
	}
}

Clip* Song::getClipWithOutput(Output* output, bool mustBeActive, Clip* excludeClip) {

	// For each clip in session and arranger for specific Output
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: This should be rewritten with AllClips as well, but it's less obvious
	// so leaving or later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != output) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *output)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (clip == excludeClip) {
			continue;
		}

		if (mustBeActive && !isClipActive(clip)) {
			continue;
		}
		return clip;
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *output).size();
		goto traverseClips;
	}

	return nullptr;
}

Clip* Song::getSessionClipWithOutput(Output* output, int32_t requireSection, Clip* excludeClip, int32_t* clipIndex,
                                     bool excludePendingOverdubs) {

	// For each clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->output == output) {
			if (clip == excludeClip) {
				continue;
			}
			if (requireSection != -1 && clip->section() != requireSection) {
				continue;
			}
			if (excludePendingOverdubs && clip->isPendingOverdub) {
				continue;
			}

			if (clipIndex) {
				*clipIndex = c;
			}
			return clip;
		}
	}

	return nullptr;
}

Clip* Song::getNextSessionClipWithOutput(int32_t offset, Output* output, Clip* prevClip) {

	int32_t oldIndex = -1;
	if (prevClip) {
		// retrieve clip index
		oldIndex = live.clips.session_clips.getIndexForClip(prevClip);
	}
	// if we didn't retrieve a clip index, this is an arranger-only clip
	if (oldIndex == -1) {
		// turning select knob left
		if (offset < 0) {
			// use the highest available index
			// NOTE: resulting index is one-based
			oldIndex = std::ssize(live.clips.session_clips);
		}
	}

	int32_t newIndex = oldIndex;
	while (true) {
		// iterate index according to select knob direction
		newIndex += offset;
		// index out of bounds on either side returns NULL (a turn of several detents can step past either end)
		if (newIndex < 0 || newIndex >= std::ssize(live.clips.session_clips)) {
			return nullptr;
		}
		// retrieve clip and return
		Clip* clip = live.clips.session_clips[newIndex];
		if (clip->output == output) {
			return clip;
		}
	}
}

void Song::writeToFile(Serializer& writer) {

	// The model's parts are written only as their codecs encode them, which only a JSON writer takes.
	deluge::contract::check(writer.format() == deluge::storage::DocumentFormat::JSON, "SW01"_f);
	setupClipIndexesForSaving();
	writer.reset();
	writer.writeOpeningTagBeginning("song", true, false);

	writer.writeFirmwareVersion();
	// A layered save's lanes are offsets an older build would read as defaults: only this build or a later one reads it
	writer.writeEarliestCompatibleFirmwareVersion(
	    writer.writesLayers() ? deluge::serialization::kReleaseShortString.data() : "4.1.0-alpha");
	if (writer.writesLayers()) {
		// The song's lanes are offsets from its tracks' baselines, which a load reads as such (bridge::loadSong)
		writer.writeAttribute("paramLayers", 2);
	}

	writer.writeAttribute("previewNumPads", 144);
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();

	writer.writeTagNameAndSeperator("preview");
	writer.write("\"");

	deluge::storage::save::SavedView view = deluge::storage::save::saved_view();
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			for (int32_t colour = 0; colour < 3; colour++) {
				std::array<char, 3> buffer{};
				writer.write(deluge::base::text::format_hex(buffer, view.preview[y][x][colour]).data());
			}
		}
	}
	writer.write("\"");

	if (view.in_arrangement_view) {
		writer.writeAttribute("inArrangementView", 1);
		goto weAreInArrangementEditorOrInClipInstance;
	}

	if (persistentView.lastClipInstanceEnteredStartPos != -1) {
		writer.writeAttribute("currentTrackInstanceArrangementPos", persistentView.lastClipInstanceEnteredStartPos);

weAreInArrangementEditorOrInClipInstance:
		writer.writeAttribute("xScrollSongView", persistentView.xScrollForReturnToSongView);
		writer.writeAttribute("xZoomSongView", persistentView.xZoomForReturnToSongView);
	}

	writer.writeAttribute("arrangementAutoScrollOn", persistentView.arrangerAutoScrollModeActive);

	writer.writeAttribute("xScroll", persistentView.xScroll[NAVIGATION_CLIP]);
	writer.writeAttribute("xZoom", persistentView.xZoom[NAVIGATION_CLIP]);
	writer.writeAttribute("yScrollSongView", persistentView.songViewYScroll);
	writer.writeAttribute("yScrollArrangementView", persistentView.arrangementYScroll);
	writer.writeAttribute("xScrollArrangementView", persistentView.xScroll[NAVIGATION_ARRANGEMENT]);
	writer.writeAttribute("xZoomArrangementView", persistentView.xZoom[NAVIGATION_ARRANGEMENT]);
	// The settings as set: tempo automation and an external clock's match are not saved
	const deluge::project::SongSettings& saved = settings();
	writer.writeValue(deluge::project::encode(deluge::project::transport_of(saved)));
	writer.writeValue(deluge::project::encode(saved.groove, saved.input_tick_magnitude()));

	if (persistentView.tripletsOn) {
		writer.writeAttribute("tripletsLevel", persistentView.tripletsLevel);
	}

	writer.writeAttribute("affectEntire", persistentView.affectEntire);
	writer.writeAttribute("activeModFunction", saved.mod_knob_mode);

	if (const std::optional<deluge::bridge::RuntimeParam> selected = deluge::bridge::selectionPairOf(selectedParam)) {
		writer.writeAttribute(deluge::bridge::kSelectionIdAttribute, selected->index);
		writer.writeAttribute(deluge::bridge::kSelectionKindAttribute, util::to_underlying(selected->kind));
		writer.writeAttribute("lastSelectedParamShortcutX", lastSelectedParamShortcutX);
		writer.writeAttribute("lastSelectedParamShortcutY", lastSelectedParamShortcutY);
		writer.writeAttribute("lastSelectedParamArrayPosition", lastSelectedParamArrayPosition);
	}

	deluge::model::writeChainAttributes(writer, *live.master_channel.effectsOwner());

	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("songGridScrollX", persistentView.songGridScrollX);
	writer.writeAttribute("songGridScrollY", persistentView.songGridScrollY);
	writer.writeAttribute("sessionLayout", persistentView.sessionLayout);

	writer.writeOpeningTagEnd();
	// Attributes end

	deluge::project::ScaleSettings scale = project.scale;
	scale.disabled_scales = saved.disabled_scales;
	writer.writeValue(deluge::project::encode(scale, deluge::music::built_in_scales()));
	auto members = deluge::serialization::Value::make_map();
	members.set("reverb", deluge::project::encode(saved.reverb, saved.input_tick_magnitude()));
	writer.writeValue(members);

	deluge::model::writeEffectTags(writer, *live.master_channel.effectsOwner(), nullptr, false, this,
	                               deluge::project::ControlsAddress{deluge::project::ControlsAddress::Kind::SONG, 0});

	int32_t* valuesForOverride = runtimeView.paramsInAutomationMode ? live.unautomated_param_values.data() : nullptr;

	// Serialize the song-global param block directly from the DOM store (the singleton project.master_params'
	// global-effectable block), independent of the engine paramManager. The store holds the authoritative nodes (the
	// engine set resolves to them via docForParam), its base tracks user edits, and load seeds it from the
	// file. valuesForOverride still applies (writeDocAutoParam checks the store's nodes for automated-ness). A
	// never-loaded song whose store is still empty falls back to projecting the engine (first save).
	writer.writeOpeningTagBeginning("songParams");
	deluge::model::writeMainKeys(writer, live.master_channel.effectsOwner()->binding->main_keys,
	                             deluge::project::MainKeyHome::Params, "songParams");
	if (const std::optional<deluge::project::DocParamSet>& songStore =
	        deluge::bridge::globalEffectableStoreOf(project.master_params)) {
		// The song's baselines are not saved (a load takes them again): each lane is written as its value
		deluge::project::DocParamSet values = *songStore;
		for (std::size_t i = 0; i < values.params.size(); i++) {
			const deluge::plugin::ParamId id{values.first.value + static_cast<uint32_t>(i)};
			values.params[i].clip_offset = deluge::project::add_saturating(
			    values.params[i].clip_offset, int64_t{project.baselines.param(deluge::project::OwnerId::song(), id)});
		}
		deluge::bridge::serializeGlobalEffectableParamAttributes(values, writer, true, valuesForOverride);
		writer.writeOpeningTagEnd();
		deluge::bridge::serializeGlobalEffectableParamTags(values, writer, true, valuesForOverride);
	}
	else {
		deluge::model::writeGlobalParamAttributes(writer, &paramManager, true, valuesForOverride);
		writer.writeOpeningTagEnd();
		deluge::model::writeGlobalParamTags(writer, &paramManager, true, valuesForOverride);
	}
	writer.writeClosingTag("songParams");

	writer.writeArrayStart("instruments");
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->writeToFile(nullptr, this);
	}
	writer.writeArrayEnding("instruments");
	{
		auto members = deluge::serialization::Value::make_map();
		members.set("sections", deluge::project::encode_sections(project.arrangement, project.mappings));
		writer.writeValue(members);
	}

	writer.writeArrayStart("sessionClips");
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];
		clip->writeToFile(writer, this);
	}
	writer.writeArrayEnding("sessionClips");

	if (!live.clips.arrangement_only_clips.empty()) {

		writer.writeArrayStart("arrangementOnlyTracks");
		for (int32_t c = 0; c < std::ssize(live.clips.arrangement_only_clips); c++) {
			Clip* clip = live.clips.arrangement_only_clips[c];
			if (!clip->output->clipHasInstance(*this, clip)) {
				continue; // Get rid of any redundant Clips. There shouldn't be any, but occasionally they somehow
				          // get left over.
			}
			clip->writeToFile(writer, this);
		}
		writer.writeArrayEnding("arrangementOnlyTracks");
	}

	// Chord mem

	int maxChordPosToSave = 0;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (chordMemNoteCount[y] > 0) {
			maxChordPosToSave = y + 1;
		}
	}
	if (maxChordPosToSave > 0) {
		// some chords to save
		writer.writeArrayStart("chordMem");
		for (int32_t y = 0; y < maxChordPosToSave; y++) {
			writer.writeArrayStart("chord", true, true);
			for (int i = 0; i < chordMemNoteCount[y]; i++) {
				writer.writeOpeningTagBeginning("note", true);
				writer.writeAttribute("code", chordMem[y][i]);
				writer.closeTag(true);
			}
			writer.writeArrayEnding("chord", true, true);
		}
		writer.writeArrayEnding("chordMem");
	}

	{
		deluge::serialization::Value macros = deluge::project::encode_macros(project.arrangement);
		if (!macros.items().empty()) {
			auto members = deluge::serialization::Value::make_map();
			members.set("sessionMacros", std::move(macros));
			writer.writeValue(members);
		}
	}

	writer.writeClosingTag("song", true, true);
}

void Song::assignMissingIds() {
	// Give every song-member output/drum a durable id if it lacks one (a runtime owner never saved/loaded). Loaded
	// owners already have file ids, so this is a no-op for them. Clips always have an id from their ctor. This
	// guarantees param addressing (OwnerId) can always resolve by durable id.
	for (Output* o = live.media.first_output; o != nullptr; o = o->next) {
		if (!o->id()) {
			o->setId(generateNewOutputId());
		}
		// The output already has its id (file-restored or just minted above), so adoptOutput binds without minting
		// again.
		adoptOutput(o);
		if (o->type == OutputType::KIT) {
			// Each drum has its id (a kit holds only drums with ids), so adoptDrum binds without minting
			for (Drum* d : static_cast<Kit*>(o)->pool().unordered()) {
				adoptDrum(d);
			}
			// Its selection reaches its record once every drum has its id
			auto* kit = static_cast<Kit*>(o);
			kit->select_drum(kit->selected_drum());
		}
	}
}

// Bind a drum to its DOM-owned DocDrum in project.drum_structure (mint an id only if it lacks one, as
// assignMissingIds does via generateNewDrumId), seed the record from the engine drum, and bind it to the song's model.
// Idempotent: a drum already bound returns immediately, so the assignMissingIds and Kit::addDrum call sites compose
// without double-binding or double-minting.
void Song::adoptDrum(Drum* drum, bool arrive) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a drum joining the song: its records take what it holds
	if (drum->doc() != nullptr) {
		drum->projectRecord(); // its record may have been written while no kit of the song's lists held it
		if (this == currentSong) {
			drum->seedPlayed(); // and the render may reach it before a table names it
		}
		return;
	}
	deluge::players::AddressIndex::instance().mark_stale(); // a drum with its id now: an address may name it
	// Outside this song's own read, an id another drum's record already holds (a preset that carries drum ids) is not
	// this drum's: it gets one of its own, so two drums never share a record. The song's read keeps its file's ids,
	// except a second drum the file names with one id (a song saved while two drums shared a record).
	const bool takenInRead =
	    readingFromFile_ && drum->id() && std::ranges::find(drumIdsRead_, *drum->id()) != drumIdsRead_.end();
	if (!drum->id().has_value() || takenInRead
	    || (!readingFromFile_ && project.drum_structure.find(*drum->id()) != nullptr)) {
		drum->setId(generateNewDrumId());
	}
	if (readingFromFile_) {
		drumIdsRead_.push_back(*drum->id());
	}
	drum->bindModel(project);
	{
		// The DocDrum is the authoritative store for name/channel/note: bound before the drum's tags are read
		// (Kit::readDrumFromFile adopts first), so the name/channel/note tag reads write straight in. DrumIdentity's
		// member initializers supply the MIDI/Sound defaults (channel 0, note 0); a gate drum's default of channel 2 is
		// set here (the file's channel tag overwrites it for loaded gate drums; a runtime-created gate drum keeps 2).
		auto d = drum->writeDoc();
		deluge::project::DrumIdentity& identity = d->identity.write();
		identity.drum_type = drum->type;
		if (drum->type == DrumType::GATE) {
			identity.channel = 2;
		}
	}
	drum->take_unbound_name(); // a preset read before the song held it
	if (drum->type == DrumType::SOUND) {
		static_cast<SoundDrum*>(drum)->take_unbound_path(); // a preset read before the song held it
	}
	if (!drum->doc()->arp) {
		auto arp = deluge::bridge::arpRecordOf(drum->arpSettings, drum->type != DrumType::SOUND);
		drum->writeDoc()->arp.write() = std::move(arp);
	}
	// A sound drum binds its own state once it is part of the song. The double static_cast lands on the Sound base
	// subobject of the SoundDrum.
	if (drum->type == DrumType::SOUND) {
		Sound* sound = static_cast<Sound*>(static_cast<SoundDrum*>(drum));
		// A drum read from a file is adopted before its element is read, and adopts what that read settles then.
		deluge::bridge::adoptSoundState(
		    *sound, deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *drum->id()}, *this);
		// What a load made of its ranges before the song held it (a synth preset read into a kit row: an end clamped to
		// its sample's length, a file found in another folder) is what it plays, and its record takes that before the
		// drum plays the record back below, which would build the ranges again without the files they hold.
		for (int32_t s = 0; s < kNumSources; s++) {
			sound->recordHeldRanges(s);
		}
		auto controls = deluge::bridge::controlsOf(*sound);
		drum->writeDoc()->controls.write() = std::move(controls); // its knobs are its record's from now on
	}
	drum->projectRecord();
	// The render may reach a drum of the current song before a table names it; another song's (a load's) plays the
	// table its incoming publish applies
	if (this == currentSong) {
		drum->seedPlayed();
	}
	if (arrive) {
		drum_arrived(*drum);
	}
	deluge::bridge::bind_clipless(*this, drum); // its clipless set reads its (drum, none) lanes from here
}

bool Song::bind_drum_record(Drum& drum) {
	if (!drum.id() || project.drum_structure.find(*drum.id()) == nullptr) {
		return false;
	}
	drum.bindModel(project);
	if (!drum.doc()->arp) {
		auto arp = deluge::bridge::arpRecordOf(drum.arpSettings, drum.type != DrumType::SOUND); // as adoptDrum
		drum.writeDoc()->arp.write() = std::move(arp);
	}
	if (drum.type == DrumType::SOUND && drum.doc()->instrument
	    && drum.doc()->instrument->state.as<deluge::instruments::classic::DelugeSynth>() != nullptr) {
		static_cast<Sound&>(static_cast<SoundDrum&>(drum))
		    .bindSlot(project, deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *drum.id()});
	}
	drum.projectRecord();
	if (this == currentSong) {
		drum.seedPlayed(); // a rebuilt drum the render may reach before a table names it
	}
	return true;
}

void Song::drum_arrived(Drum& drum) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // an arriving drum's records take what it read
	if (readingFromFile_) {
		return; // a song's own read records its rows, and its bindings wait for the sweep once every id is final
	}
	// A row added to a running song (a kit row's preset) brings the files it loaded: what loading made of them reaches
	// its record, as a song's load records its rows; and the bindings its preset read
	if (drum.type == DrumType::SOUND) {
		deluge::bridge::recordLoadedSound(*static_cast<Sound*>(static_cast<SoundDrum*>(&drum)), *this);
	}
	deluge::bridge::recordArrivingDrum(drum, *this);
}

// Drop a drum's structural record on genuine destruction. Callers guard on currentSong && drum->doc()
// (as removeDocClip does): during whole-song teardown currentSong is nulled first and the whole project — the
// drum_structure with it — is destroyed wholesale, so no per-drum removal is needed then.
void Song::removeDocDrum(Drum* drum) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow a drum leaving the song
	// Only the drum's own record: a drum of another song (the outgoing one, torn down after a swap while this song is
	// current) may share its id.
	if (drum->id() && drum->model() == &project && project.drum_structure.find(*drum->id()) != nullptr) {
		if (drum->type == DrumType::SOUND) {
			static_cast<SoundDrum*>(drum)->unbindSlot(); // it plays its record's state, which this removes
		}
		project.drum_structure.remove(*drum->id(), deluge::edits::sink<deluge::project::DrumRecords>(project));
		deluge::bridge::forgetDrumMappings(*this, *drum->id());
	}
}

// A sound's bound state points at its own member, so a copy would point at the original's.
static_assert(!std::is_copy_constructible_v<SoundInstrument> && !std::is_copy_assignable_v<SoundInstrument>);
static_assert(!std::is_copy_constructible_v<SoundDrum> && !std::is_copy_assignable_v<SoundDrum>);
// A host owner's bound effects point at its own member too; a song's master points into the song's own record.
static_assert(!std::is_copy_constructible_v<Song> && !std::is_copy_assignable_v<Song>);
static_assert(!std::is_copy_constructible_v<Kit> && !std::is_copy_assignable_v<Kit>);
static_assert(!std::is_copy_constructible_v<AudioOutput> && !std::is_copy_assignable_v<AudioOutput>);

void Song::claimOutputId(Output& output) {
	if (!output.id().has_value()
	    || (!readingFromFile_ && output.doc() == nullptr && project.output_structure.find(*output.id()) != nullptr)) {
		output.setId(generateNewOutputId());
	}
}

// Bind an output to its DOM-owned DocOutput in project.output_structure (mint an id only if it lacks one, as
// assignMissingIds does via generateNewOutputId), seed the record from the engine output via
// seedDocOutputIdentity(), and bind it to the song's model. Idempotent: an output already bound returns immediately, so
// the assignMissingIds call site composes without double-binding or double-minting.
void Song::adoptOutput(Output* output) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // an output joining the song: its records take what it holds
	// Every way an output joins the current song (a new track, a replaced instrument, an undone deletion): the render
	// may reach it before a table names it, so it plays its records from the end of its adoption. Another song's (a
	// load's) plays the table its incoming publish applies
	struct SeedAtEnd {
		Song& song;
		Output& output;
		~SeedAtEnd() {
			if (&song == currentSong && output.doc() != nullptr) {
				output.seedPlayed(song);
			}
		}
	} seed{*this, *output};
	if (output->doc() != nullptr) {
		return;
	}
	deluge::players::AddressIndex::instance().mark_stale(); // an output with its id now: an address may name it
	// The song's read keeps its file's ids, except a second output the file names with one id (a song saved while two
	// outputs shared a record).
	const bool takenInRead =
	    readingFromFile_ && output->id() && std::ranges::find(outputIdsRead_, *output->id()) != outputIdsRead_.end();
	if (takenInRead) {
		output->setId(generateNewOutputId());
	}
	else {
		claimOutputId(*output);
	}
	if (readingFromFile_) {
		outputIdsRead_.push_back(*output->id());
	}
	output->bindModel(project);
	{
		auto d = output->writeDoc();
		if (std::exchange(output->trackLinkPending, false)) {
			d->track_link = true;
		}
	}
	output->recordUnboundSettings(); // its record made above: it takes what the output held without one
	// All 15 Output-hierarchy identity fields are DOM-owned, seeded here so the record is correct at save for a
	// freshly-loaded, never-edited output.
	output->seedDocOutputIdentity();
	// A synth track's sound binds its own state once it is part of the song. The double static_cast lands on the
	// Sound base subobject.
	if (output->type == OutputType::SYNTH) {
		Sound* sound = static_cast<Sound*>(static_cast<SoundInstrument*>(output));
		deluge::bridge::adoptSoundState(
		    *sound, deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::OUTPUT, *output->id()}, *this);
		// The track's own arp, which a new clip on it starts from, is its record's when its element held one.
		if (sound->arpRead()) {
			output->writeDoc()->arp.write() =
			    deluge::bridge::arpRecordOf(static_cast<SoundInstrument*>(output)->defaultArpSettings, false);
		}
	}
	if (output->type == OutputType::KIT) {
		auto* kit = static_cast<Kit*>(output);
		kit->select_drum(kit->selected_drum()); // its selection is its record's
	}
	// A preset's samples load before it is added, and a kit's drums were bound while it was read: the record and the
	// slot take what the runtime holds.
	deluge::bridge::recordLoadedOutput(*output, *this);
	// The output's knobs are its record's, and the bindings it brings the song's table's. A song's own read leaves
	// those to the sweep once every id is final.
	deluge::bridge::recordOutputControls(*output, *this);
	if (!readingFromFile_) {
		deluge::bridge::recordArrivingOutput(*output, *this);
	}
	deluge::bridge::recordOutputChain(*output, *this); // a kit's or an audio track's effects are its record's too
	deluge::bridge::bind_clipless(*this, output);      // its clipless set reads its (output, none) lanes from here
	if (output->type == OutputType::KIT && !readingFromFile_) {
		// A preset kit's sound drums were adopted before their params were read, so their clipless sets bind now; a
		// song's read binds every clipless set once its ids are final
		for (Drum* drum : static_cast<Kit*>(output)->drums()) {
			if (drum->type == DrumType::SOUND) {
				deluge::bridge::bind_clipless(*this, drum);
			}
		}
	}
}

// Drop an output's identity record on genuine destruction. Callers guard on currentSong && doc()
// (as removeDocDrum does): during whole-song teardown currentSong is nulled first and the whole project — the
// output_structure with it — is destroyed wholesale, so no per-output removal is needed then.
void Song::removeDocOutput(Output* output) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow an output leaving the song
	// Only the output's own record: an output of another song may share its id.
	if (output->id() && output->model() == &project && project.output_structure.find(*output->id()) != nullptr) {
		if (output->type == OutputType::SYNTH) {
			// It plays its record's state, which this removes. The double static_cast lands on the Sound base
			// subobject.
			static_cast<Sound*>(static_cast<SoundInstrument*>(output))->unbindSlot();
		}
		else if (const std::optional<deluge::model::EffectsOwner> owner = deluge::bridge::chainOwnerOf(*output)) {
			deluge::model::unbindChain(*owner); // a kit or an audio track plays its chain record, which goes now
		}
		project.output_structure.remove(*output->id(), deluge::edits::sink<deluge::project::OutputRecords>(project));
		deluge::bridge::forgetOutputMappings(*this, *output->id());
		if (output->type == OutputType::KIT) { // a kit's rows go with it, their records too
			for (Drum* drum : static_cast<Kit*>(output)->drums()) {
				if (drum->doc() != nullptr) {
					removeDocDrum(drum);
					drum->unbindModel();
				}
				else if (drum->id()) {
					deluge::bridge::forgetDrumMappings(*this, *drum->id());
				}
			}
		}
	}
}

namespace {

/// The highest id any drum in @p node's tree carries: an element of a kit's soundSources, wherever the kit is.
std::optional<uint32_t> highestDrumId(const deluge::serialization::Value& node) {
	std::optional<uint32_t> highest;
	const auto take = [&](std::optional<uint32_t> id) {
		if (id && (!highest || *id > *highest)) {
			highest = id;
		}
	};
	if (node.is_map()) {
		for (const auto& [key, value] : node.entries()) {
			if (key == "soundSources") {
				for (const deluge::serialization::NamedChild& drum : deluge::serialization::children(value)) {
					if (const std::optional<int32_t> id = deluge::serialization::int_of(drum.node->find("id"));
					    id && *id >= 0) {
						take(static_cast<uint32_t>(*id));
					}
				}
			}
			take(highestDrumId(value));
		}
	}
	else if (node.is_array()) {
		for (const deluge::serialization::Value& item : node.items()) {
			take(highestDrumId(item));
		}
	}
	return highest;
}

/// The highest id any output in @p node's tree carries: an element of a song's instruments.
std::optional<uint32_t> highestOutputId(const deluge::serialization::Value& node) {
	std::optional<uint32_t> highest;
	const auto take = [&](std::optional<uint32_t> id) {
		if (id && (!highest || *id > *highest)) {
			highest = id;
		}
	};
	if (node.is_map()) {
		for (const auto& [key, value] : node.entries()) {
			if (key == "instruments") {
				for (const deluge::serialization::NamedChild& output : deluge::serialization::children(value)) {
					if (const std::optional<int32_t> id = deluge::serialization::int_of(output.node->find("id"));
					    id && *id >= 0) {
						take(static_cast<uint32_t>(*id));
					}
				}
			}
			else {
				take(highestOutputId(value));
			}
		}
	}
	else if (node.is_array()) {
		for (const deluge::serialization::Value& item : node.items()) {
			take(highestOutputId(item));
		}
	}
	return highest;
}

} // namespace

Error Song::readFromFile(Deserializer& reader, uint64_t timePerTimerTick) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	model_log::debug("song read from file"_f);
	// Outputs added while the file is read are adopted once ids are known (assignMissingIds), not as they are added.
	struct ReadingFromFile {
		bool& reading;
		explicit ReadingFromFile(bool& flag) : reading(flag) { reading = true; }
		~ReadingFromFile() { reading = false; }
	} readingFromFile{readingFromFile_};
	drumIdsRead_.clear();
	// A drum given a fresh id while the file is read (a second drum on one id) takes one no drum of the file holds.
	if (const std::optional<uint32_t> highest = highestDrumId(deluge::storage::treeReaderOf(reader).root())) {
		drumIdCounter_ = std::max(drumIdCounter_, *highest + 1);
	}
	outputIdsRead_.clear();
	// Likewise an output: a second output on one id takes one no output of the file holds.
	if (const std::optional<uint32_t> highest = highestOutputId(deluge::storage::treeReaderOf(reader).root())) {
		outputIdCounter_ = std::max(outputIdCounter_, *highest + 1);
	}

	arrangementClipsMayLackInstances = true;

	model_log::debug("loading song!!!!!!!!!!!!!!"_f);

	char const* tagName;

	const deluge::serialization::Value* element = deluge::storage::treeReaderOf(reader).currentElement();
	if (element == nullptr || !reader.match('{')) {
		return Error::FILE_CORRUPTED;
	}
	int32_t fileSelectedKind = 0;
	int32_t fileSelectedId = -1;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		switch (first_four_chars(tagName)) {

		case charsToIntegerConstant('x', 'S', 'c', 'r'):

			switch (first_four_chars(tagName + 4)) {

			// "oll\x00" ->xScroll
			case 0x006c6c6f:
				persistentView.xScroll[NAVIGATION_CLIP] = reader.readTagOrAttributeValueInt();
				persistentView.xScroll[NAVIGATION_CLIP] = std::max((int32_t)0, persistentView.xScroll[NAVIGATION_CLIP]);
				break;

			// "ollS" -> xScrollSongView
			case 0x536c6c6f:
				if (!strcmp(tagName, "xScrollSongView")) {
					persistentView.xScrollForReturnToSongView = reader.readTagOrAttributeValueInt();
					persistentView.xScrollForReturnToSongView =
					    std::max((int32_t)0, persistentView.xScrollForReturnToSongView);
					break;
				}
				else {
					goto unknownTag;
				}

			// "ollA" -> xScrollArrangementView"
			case 0x416c6c6f:
				if (!strcmp(tagName, "xScrollArrangementView")) {
					persistentView.xScroll[NAVIGATION_ARRANGEMENT] = reader.readTagOrAttributeValueInt();
					break;
				}
				else {
					goto unknownTag;
				}

			default:
				goto unknownTag;
			}

			reader.exitTag();
			break;

		// "xZoo..."
		case 0x6f6f5a78:

			// "xZoomSongView"
			if (!strcmp(tagName, "xZoomSongView")) {
				persistentView.xZoomForReturnToSongView = reader.readTagOrAttributeValueInt();
				persistentView.xZoomForReturnToSongView = std::max((int32_t)1, persistentView.xZoomForReturnToSongView);
			}

			// "xZoom"
			else if (!strcmp(tagName, "xZoom")) {
				persistentView.xZoom[NAVIGATION_CLIP] = reader.readTagOrAttributeValueInt();
				persistentView.xZoom[NAVIGATION_CLIP] = std::max((uint32_t)1, persistentView.xZoom[NAVIGATION_CLIP]);
			}
			else {
				goto unknownTag;
			}

			reader.exitTag();
			break;

		// "yScr..."
		case 0x72635379:

			switch (first_four_chars(tagName + 4)) {

			// "ollS" -> yScrollSongView"
			case 0x536c6c6f:
				if (!strcmp(tagName, "yScrollSongView")) {
					persistentView.songViewYScroll = reader.readTagOrAttributeValueInt();
					persistentView.songViewYScroll = std::max(1 - kDisplayHeight, persistentView.songViewYScroll);
					break;
				}
				else {
					goto unknownTag;
				}

			// "yScrollArrangementView"
			case 0x416c6c6f:
				if (!strcmp(tagName, "yScrollArrangementView")) {
					persistentView.arrangementYScroll = reader.readTagOrAttributeValueInt();
					persistentView.arrangementYScroll = std::max(1 - kDisplayHeight, persistentView.arrangementYScroll);
					break;
				}
				else {
					goto unknownTag;
				}

			default:
				goto unknownTag;
			}
			reader.exitTag();
			break;

		default:
unknownTag:
			if (!strcmp(tagName, "firmwareVersion") || !strcmp(tagName, "earliestCompatibleFirmware")) {
				reader.tryReadingFirmwareTagFromFile(tagName, false);
				reader.exitTag(tagName);
			}
			else if (!strcmp(tagName, "preview") || !strcmp(tagName, "previewNumPads")) {
				reader.tryReadingFirmwareTagFromFile(tagName, false);
				reader.exitTag(tagName);
			}
			else if (!strcmp(tagName, "sessionLayout")) {
				persistentView.sessionLayout = (SessionLayoutType)reader.readTagOrAttributeValueInt();
				reader.exitTag("sessionLayout");
			}

			else if (!strcmp(tagName, "songGridScrollX")) {
				persistentView.songGridScrollX = reader.readTagOrAttributeValueInt();
				reader.exitTag("songGridScrollX");
			}

			else if (!strcmp(tagName, "songGridScrollY")) {
				persistentView.songGridScrollY = reader.readTagOrAttributeValueInt();
				reader.exitTag("songGridScrollY");
			}

			else if (!strcmp(tagName, "xZoomArrangementView")) {
				persistentView.xZoom[NAVIGATION_ARRANGEMENT] = reader.readTagOrAttributeValueInt();
				reader.exitTag("xZoomArrangementView");
			}

			else if (!strcmp(tagName,
			                 "inArrangementView")) { // For V2.0 pre-beta songs. There'd be another way to detect
			                                         // this...
				persistentView.lastClipInstanceEnteredStartPos = 0;
				reader.exitTag("inArrangementView");
			}

			else if (!strcmp(tagName, "currentTrackInstanceArrangementPos")) {
				persistentView.lastClipInstanceEnteredStartPos = reader.readTagOrAttributeValueInt();
				reader.exitTag("currentTrackInstanceArrangementPos");
			}

			else if (!strcmp(tagName, "arrangementAutoScrollOn")) {
				persistentView.arrangerAutoScrollModeActive = reader.readTagOrAttributeValueInt();
				reader.exitTag("arrangementAutoScrollOn");
			}

			else if (deluge::bridge::isDecodedSongTag(tagName)) {
				reader.exitTag(tagName); // the model's: loadSong decoded it
			}

			else if (!strcmp(tagName, "tripletsLevel")) {
				persistentView.tripletsLevel = reader.readTagOrAttributeValueInt();
				reader.exitTag("tripletsLevel");
				persistentView.tripletsOn = true;
			}

			else if (!strcmp(tagName, "activeModFunction")) {
				// The record keeps what the song says; the knobs use it capped at the board's last section.
				project.settings.write(deluge::edits::sink<deluge::project::SongSettingsRecord>(project))
				    ->mod_knob_mode = static_cast<uint8_t>(reader.readTagOrAttributeValueInt());
				reader.exitTag("activeModFunction");
			}

			else if (!strcmp(tagName, "affectEntire")) {
				persistentView.affectEntire = reader.readTagOrAttributeValueInt();
				reader.exitTag("affectEntire");
			}

			else if (!strcmp(tagName, deluge::bridge::kSelectionIdAttribute)) {
				fileSelectedId = reader.readTagOrAttributeValueInt();
				reader.exitTag(deluge::bridge::kSelectionIdAttribute);
			}

			else if (!strcmp(tagName, deluge::bridge::kSelectionKindAttribute)) {
				fileSelectedKind = reader.readTagOrAttributeValueInt();
				reader.exitTag(deluge::bridge::kSelectionKindAttribute);
			}

			else if (!strcmp(tagName, "lastSelectedParamShortcutX")) {
				lastSelectedParamShortcutX = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamShortcutX");
			}

			else if (!strcmp(tagName, "lastSelectedParamShortcutY")) {
				lastSelectedParamShortcutY = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamShortcutY");
			}

			else if (!strcmp(tagName, "lastSelectedParamArrayPosition")) {
				lastSelectedParamArrayPosition = reader.readTagOrAttributeValueInt();
				reader.exitTag("lastSelectedParamArrayPosition");
			}

			else if (!strcmp(tagName, "chordMem")) {
				reader.match('[');
				int slot_index = 0;
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "chord")) {
						int y = slot_index++;
						if (y >= kDisplayHeight) {
							reader.exitTag("chord");
							continue;
						}
						int i = 0;
						reader.match('[');
						while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
							if (!strcmp(tagName, "note")) {
								reader.match('{');
								while (*(tagName = reader.readNextTagOrAttributeName())) {
									if (!strcmp(tagName, "code")) {
										if (i < MAX_NOTES_CHORD_MEM) {
											chordMem[y][i] = reader.readTagOrAttributeValueInt();
										}
									}
									else {
										reader.exitTag();
									}
								}
								i++;
								reader.match('}'); // note value object
								reader.match('}'); // note box
							}
							else {
								reader.exitTag();
							}
						}
						chordMemNoteCount[y] = std::min(MAX_NOTES_CHORD_MEM, i);
						reader.match(']'); // close note array.
						reader.match('}'); // close chord box.
					}
					else {
						reader.exitTag();
					}
				}
				reader.match(']');
				reader.exitTag("chordMem");
			}

			else if (!strcmp(tagName, "instruments")) {
				reader.match('[');
				Output** lastPointer = live.media.first_output.link();
				while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {

					void* memory;
					Output* newOutput;
					char const* defaultDirPath;
					Error error;

					if (!strcmp(tagName, "audioTrack")) {
						memory = deluge::memory::alloc_fast(sizeof(AudioOutput));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) AudioOutput();
						reader.match('{');
						goto loadOutput;
					}

					else if (!strcmp(tagName, "sound")) {
						memory = deluge::memory::alloc_fast(sizeof(SoundInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						reader.match('{');
						newOutput = new (memory) SoundInstrument();
						defaultDirPath = "SYNTHS";

setDirPathFirst:
						((Instrument*)newOutput)->setDirPath(defaultDirPath);

loadOutput:
						// Its clipless set, read as far as a sequence goes; a set it finds is made and backed
						error = newOutput->readFromFile(reader, this, nullptr, kMaxSequenceLength);

						if (error != Error::NONE) {
							newOutput->~Output();
							delugeDealloc(memory);
							return error;
						}
						// An audio track reaches here too (loadOutput), and is not an Instrument.
						if (newOutput->type != OutputType::AUDIO) {
							static_cast<Instrument*>(newOutput)->mightExistOnCard = true;
						}
						{
							AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
							noteOutputListEdit(this);
							*lastPointer = newOutput;
						}
						lastPointer = &newOutput->next;
						reader.match('}');
					}

					else if (!strcmp(tagName, "kit")) {
						memory = deluge::memory::alloc_fast(sizeof(Kit));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						reader.match('{');
						newOutput = new (memory) Kit();
						defaultDirPath = "KITS";
						goto setDirPathFirst;
					}
					// old firmwares used midiChannel or mpeZone depending on the type, but this distinction is never
					// used. The distinction is later in a different tag which can be "midiChannel" or "zone"
					else if (!strcmp(tagName, "midi") || !strcmp(tagName, "midiChannel")
					         || !strcmp(tagName, "mpeZone")) {
						memory = deluge::memory::alloc_fast(sizeof(MIDIInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) MIDIInstrument();
						reader.match('{'); // descend into the instrument object (needed for JSON; no-op in XML)
						goto loadOutput;
					}

					else if (!strcmp(tagName, "cvChannel")) {
						memory = deluge::memory::alloc_fast(sizeof(CVInstrument));
						if (!memory) {
							return Error::INSUFFICIENT_RAM;
						}
						newOutput = new (memory) CVInstrument();
						reader.match('{'); // descend into the instrument object (needed for JSON; no-op in XML)
						goto loadOutput;
					}

					reader.exitTag(tagName, true);
				}
				reader.exitTag("instruments");
				reader.match(']');
			}

			else if (!strcmp(tagName, "songParams")) {
				reader.match('{');
				// Read the song-global params into the DOM store, then project the store to the engine paramManager
				// (fromDocParamManager). The store is the authority; the engine unpatched set is its projection.
				if (!paramManager.containsAnyMainParamCollections()) {
					Error error = paramManager.setupUnpatched();
					if (error != Error::NONE) {
						return error;
					}
					deluge::model::initGlobalParams(&paramManager);
				}
				// initGlobalParams wrote each default straight into the set's own DOM store (via docForParam), so it
				// holds the authoritative defaults with no engine-to-store copy. Relocate that store into the project
				// tree and re-bind the engine set to the tree copy; the reader then lands the present params on top of
				// the defaults, and nodes are never copied out (avoids a projection self-copy).
				UnpatchedParamSet* songUnpatched = paramManager.getUnpatchedParamSet();
				songUnpatched->bindDomStore(); // ensure a store exists (init normally created it) before relocating
				std::optional<deluge::project::DocParamSet>& songSlot =
				    deluge::bridge::globalEffectableStoreOf(project.master_params);
				songSlot = std::move(*songUnpatched->domStore());
				deluge::project::DocParamSet& songStore = *songSlot;
				songUnpatched->bindTreeStore({.model = &project, .owner = deluge::bridge::SongMaster{}});
				deluge::bridge::clearLanesForLayeredRead(reader, &songStore);
				char const* paramTag;
				while (*(paramTag = reader.readNextTagOrAttributeName())) {
					if (deluge::bridge::readGlobalEffectableParamTagToDoc(reader, paramTag, songStore, 2147483647)) {}
					else if (deluge::bridge::readLayeredParamTagToDoc(reader, paramTag, deluge::host::chains::kParams,
					                                                  nullptr, songStore, nullptr, 2147483647)) {}
					else {
						reader.exitTag(paramTag);
					}
				}
				// Each param with nodes is marked automated, so the arranger plays it.
				songUnpatched->projectFromStoreAfterRead(paramManager.getUnpatchedParamSetSummary());
				reader.exitTag("songParams", true);
			}

			else if (!strcmp(tagName, "tracks") || !strcmp(tagName, "sessionClips")) {
				Error error = readClipsFromFile(reader, &live.clips.session_clips);
				if (error != Error::NONE) {
					return error;
				}
				reader.exitTag();
			}

			else if (!strcmp(tagName, "arrangementOnlyTracks") || !strcmp(tagName, "arrangementOnlyClips")) {
				Error error = readClipsFromFile(reader, &live.clips.arrangement_only_clips);
				if (error != Error::NONE) {
					return error;
				}
				reader.exitTag();
			}

			else {
				Error result = deluge::model::readEffectTag(reader, tagName, *live.master_channel.effectsOwner(),
				                                            &paramManager, 2147483647, nullptr, nullptr, this);
				if (result == Error::NONE) {}
				else if (result != Error::RESULT_TAG_UNUSED) {
					return result;
				}
				else {
					Error result = reader.tryReadingFirmwareTagFromFile(tagName, false);
					if (result != Error::NONE && result != Error::RESULT_TAG_UNUSED) {
						return result;
					}
					if (ALPHA_OR_BETA_VERSION) {
						model_log::debug("unknown tag:  {}"_f, tagName);
					}
					reader.exitTag(tagName);
				}
			}
		}
	}
	selectedParam = deluge::bridge::songSelectionOfFile(fileSelectedKind, fileSelectedId);
	deluge::model::readEffectsFromElement(*live.master_channel.effectsOwner(), *element, getInputTickMagnitude());
	if (const deluge::serialization::Value* params = element->find("songParams")) {
		deluge::project::keep_main_keys_at(*params, deluge::project::MainKeyHome::Params, "songParams",
		                                   live.master_channel.effectsOwner()->binding->main_keys);
	}

	setTimePerTimerTick(timePerTimerTick);

	// make sure the bpm param matches the ticks in case something went wrong? ref issue 2455, possible cause is invalid
	// tempo param. An automated tempo lane is kept as saved (the fix-up's edit would rewrite its curve at each load),
	// as is a #5425 song's, as #5425 reads it: the root's tempo plays.
	const std::optional<deluge::project::DocParamSet>& masterStore =
	    deluge::bridge::globalEffectableStoreOf(project.master_params);
	const deluge::project::DocAutoParam* tempoLane =
	    masterStore ? masterStore->find(deluge::host::chains::param::kTempo) : nullptr;
	const deluge::bridge::LayeredRead* layers = reader.layeredRead();
	if ((tempoLane != nullptr && !tempoLane->nodes().empty())
	    || (layers != nullptr && layers->form == deluge::bridge::LayeredRead::LaneForm::Absolute)) {
		setBPMInner(calculateBPM());
	}
	else {
		setBPM(calculateBPM());
	}

	// Ensure all arranger-only Clips have their section as 255
	for (int32_t t = 0; t < std::ssize(live.clips.arrangement_only_clips); t++) {
		Clip* clip = live.clips.arrangement_only_clips[t];

		clip->setSection(255);
		clip->gotInstanceYet = false;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// Match all Clips up with their Output
	// For each Clip in session and arranger
	std::array<ClipArray*, 2> const arrays{
	    &live.clips.session_clips,
	    &live.clips.arrangement_only_clips,
	};
	for (ClipArray* clipArray : arrays) {
		for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
			Clip* thisClip = (*clipArray)[c]; // TODO: deal with other Clips too!

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(thisClip);

			Error error = thisClip->claimOutput(modelStackWithTimelineCounter);
			if (error != Error::NONE) {
				return error;
			}
		}
	}

	// Give every no-id output/drum a durable id before the relocation, so the relocation (and the loop-length
	// load-binding pass below) resolve by an id that already exists. Loaded owners keep their file ids (no-op).
	assignMissingIds();

	// Bind each AudioClip's unpatched automation node storage to a DOM-owned store, like the song-global one below.
	// Every edit and undo then operates on DOM-owned data and save reads it directly. The store lives on the
	// heap-stable, never-relocating ParamSet, so it survives the clip. AudioClips
	// carry a single unpatched set (a host chain's); instrument clips are bound further below.
	for (ClipArray* clipArray : arrays) {
		for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
			Clip* thisClip = (*clipArray)[c];
			if (thisClip->type == ClipType::AUDIO && thisClip->paramManager.containsAnyMainParamCollections()) {
				UnpatchedParamSet* unpatched = thisClip->paramManager.getUnpatchedParamSet();
				// Relocate the audio clip's unpatched automation into the persistent project tree, keyed by the
				// clip's stable id, and bind the engine set to that tree store (so doc() id-resolves it and
				// docForParam/save read the same nodes). The tree store is seeded from what the file read into the
				// engine set. Clips always have a durable id (ctor-minted), so relocate keyed by it.
				if (std::optional<uint32_t> id = thisClip->id()) {
					deluge::project::DocParamManager& mgr =
					    project.clip_params.write(*id, deluge::edits::sink<deluge::project::ClipParamRecords>(project));
					relocateParamStoreToTree(unpatched, mgr,
					                         {.model = &project, .owner = deluge::project::ClipId{*id}});
				}
			}
			// Relocate instrument-shared clip-level automation into the persistent tree, keyed by
			// (instrument(output), clip), the model's lanes for that clip. Synth = unpatched + patched; kit
			// clip-level FX = unpatched only (a host chain's). Expression (MPE) is relocated too. Because
			// receive() moves only collection pointers, this external binding rides the ParamSet
			// through every park / restore / clip-death re-key, so resolution survives all of it. MIDI CC stores stay
			// inline until the per-clip binding below.
			else if (thisClip->type == ClipType::INSTRUMENT && thisClip->output != nullptr
			         && (thisClip->output->type == OutputType::SYNTH || thisClip->output->type == OutputType::KIT)
			         && thisClip->paramManager.containsAnyMainParamCollections()) {
				std::optional<uint32_t> clipId = thisClip->id();
				std::optional<uint32_t> outId = thisClip->output->id();
				// Both clip and output always have durable ids (ctor / assignMissingIds), so relocate keyed by
				// (instrument(output), clip).
				deluge::project::OwnerId instrOwner{};
				std::optional<uint32_t> clipKey{};
				bool relocate = false;
				if (clipId.has_value() && outId.has_value()) {
					instrOwner = deluge::project::OwnerId::instrument(*outId);
					clipKey = clipId;
					relocate = true;
				}
				if (relocate) {
					deluge::project::DocParamManager& mgr = project.backed_params.write(
					    instrOwner, clipKey, deluge::edits::sink<deluge::project::BackedParamRecords>(project));
					const deluge::bridge::ParamStoreHandle handle{
					    .model = &project,
					    .owner = deluge::project::BackedParamKey{.owner = instrOwner, .clip_id = clipKey}};
					UnpatchedParamSet* unpatched = thisClip->paramManager.getUnpatchedParamSet();
					relocateParamStoreToTree(unpatched, mgr, handle);
					if (thisClip->output->type == OutputType::SYNTH) {
						if (PatchedParamSet* patched = thisClip->paramManager.getPatchedParamSet()) {
							relocateParamStoreToTree(patched, mgr, handle);
						}
						// Relocate the synth's cable depth lanes into the tree's table, keyed by depth id, so save and
						// edits share it.
						if (PatchCableSet* pcs = thisClip->paramManager.getPatchCableSet()) {
							pcs->relocateDepthsInto(handle);
							pcs->bindCables(handle);
						}
					}
					// Relocate this manager's expression (MPE) automation into the tree at the same (instrument, clip)
					// key. ExpressionParamSet is a ParamSet, so it binds exactly like the main sets;
					// getExpressionParamSet() is null when the manager holds no MPE collection.
					if (ExpressionParamSet* expression = thisClip->paramManager.getExpressionParamSet()) {
						relocateParamStoreToTree(expression, mgr, handle);
					}
					seedBendRangesFromEngine(*thisClip);
					// Per-drum (NoteRow) automation for a kit clip, keyed (drum(drum id), clip). Each SoundDrum NoteRow
					// holds its own manager (independent automation per (drum, clip) pair), parked as (SoundDrum, clip)
					// held for it. The binding rides the ParamSet, as above.
					if (thisClip->output->type == OutputType::KIT) {
						InstrumentClip* ic = static_cast<InstrumentClip*>(thisClip);
						for (int32_t n = 0; n < std::ssize(ic->noteRows); n++) {
							NoteRow& nr = ic->noteRows[n];
							if (nr.drum == nullptr || nr.drum->type != DrumType::SOUND
							    || !nr.params().containsAnyMainParamCollections()) {
								continue;
							}
							std::optional<uint32_t> drumId = nr.drum->id();
							if (!drumId.has_value()) {
								continue;
							}
							deluge::project::OwnerId drumOwner = deluge::project::OwnerId::drum(*drumId);
							deluge::project::DocParamManager& dmgr = project.backed_params.write(
							    drumOwner, clipKey, deluge::edits::sink<deluge::project::BackedParamRecords>(project));
							const deluge::bridge::ParamStoreHandle drumHandle{
							    .model = &project,
							    .owner = deluge::project::BackedParamKey{.owner = drumOwner, .clip_id = clipKey}};
							UnpatchedParamSet* du = nr.params().getUnpatchedParamSet();
							relocateParamStoreToTree(du, dmgr, drumHandle);
							if (PatchedParamSet* dp = nr.params().getPatchedParamSet()) {
								relocateParamStoreToTree(dp, dmgr, drumHandle);
							}
							// Per-drum expression (MPE) automation: same (drum, clip) key.
							if (ExpressionParamSet* de = nr.params().getExpressionParamSet()) {
								relocateParamStoreToTree(de, dmgr, drumHandle);
							}
							// Per-drum cable depth lanes: the same (drum, clip) key.
							if (PatchCableSet* dpcs = nr.params().getPatchCableSet()) {
								dpcs->relocateDepthsInto(drumHandle);
								dpcs->bindCables(drumHandle);
							}
						}
					}
				}
			}
		}
	}

	anyOutputsSoloingInArrangement = false;

	model_log::debug("aaa1"_f);

	// Match all instances up with their Clip. And while we're at it, check if any Outputs are soloing in
	// arranger
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->soloingInArrangementMode) {
			anyOutputsSoloingInArrangement = true;
		}

		if (thisOutput->loaded_instances.empty() && deluge::bridge::held_params(*thisOutput, nullptr) == nullptr
		    && thisOutput->type == OutputType::AUDIO) {
			// This clip has no way to get a param manager, and no clips to help it out. Need to create a backup or
			// things will go wrong later.
			ParamManagerForTimeline paramManager{};

			paramManager.setupUnpatched();
			deluge::model::initGlobalParams(&paramManager);

			deluge::bridge::hold_params(*thisOutput, nullptr, &paramManager);
		}

		// Each instance the file held, its clip found by its index; one the file names wrongly is dropped
		deluge::edits::Context ctx{*this, project};
		for (const LoadedInstance& loaded : thisOutput->loaded_instances) {
			Clip* clip = nullptr;
			if (loaded.clip_code != 0xFFFFFFFF) {
				uint32_t lookingForIndex = loaded.clip_code & ~((uint32_t)1 << 31);
				bool isArrangementClip = loaded.clip_code >> 31;

				ClipArray* clips = isArrangementClip ? &live.clips.arrangement_only_clips : &live.clips.session_clips;

				if (lookingForIndex >= static_cast<int32_t>(clips->size())) {
#if ALPHA_OR_BETA_VERSION
					deluge::base::notify::notice("E248");
#endif
					continue;
				}

				clip = (*clips)[lookingForIndex];

				// If Instrument mismatch somehow...
				if (clip->output != thisOutput) {
#if ALPHA_OR_BETA_VERSION
					deluge::base::notify::notice("E451"); // Changed from E041 - was a duplicate.
#endif
					continue;
				}

				// If arrangement-only and it somehow had already got a instance...
				if (isArrangementClip && clip->gotInstanceYet) {

#if ALPHA_OR_BETA_VERSION
					deluge::base::notify::notice("E042");
#endif
					continue;
				}

				// If still here, can mark the Clip as claimed
				clip->gotInstanceYet = true;
			}
			if (!deluge::edits::writes::insert(ctx, *thisOutput, clip, loaded.pos, loaded.length)) {
				break; // no room: the rest of this output's arrangement is lost, as a failed read loses it
			}
		}
		thisOutput->loaded_instances.clear();
		if (thisOutput->type == OutputType::AUDIO) {
			auto ao = (AudioOutput*)thisOutput;
			if (ao->playedInputChannel() == AudioInputChannel::SPECIFIC_OUTPUT) {
				// getOutputFromIndex() falls back to the first output, so don't let a missing or bad index land there
				int32_t index = ao->outputRecordingFromIndex;
				ao->setOutputRecordingFrom((index >= 0 && index < getNumOutputs()) ? getOutputFromIndex(index)
				                                                                   : nullptr);
			}
		}
	}

	arrangementClipsMayLackInstances = false; // All arrangement instances are valid now.

	model_log::debug("aaa2"_f);

	// Ensure no arrangement-only Clips with no instance
	// For each Clip in arrangement
	for (int32_t c = 0; c < std::ssize(live.clips.arrangement_only_clips); c++) {
		Clip* clip = live.clips.arrangement_only_clips[c];

		if (!clip->gotInstanceYet) {
#if ALPHA_OR_BETA_VERSION
			deluge::base::notify::notice("E043");
#endif
			if (runtimeView.currentClip == clip) {
				runtimeView.currentClip = nullptr;
			}
			if (live.sync_scaling_clip == clip) {
				setSyncScalingClipRaw(nullptr);
			}

			live.clips.arrangement_only_clips.erase(live.clips.arrangement_only_clips.begin() + c);
			deleteClipObject(clip, false, InstrumentRemoval::NONE);
			c--;
		}
	}

	// Every clip's records now hold the bend ranges its expression sets were given, however late in the load.
	for (Clip* clip : AllClips::everywhere(this)) {
		seedBendRangesFromEngine(*clip);
	}

	if (live.sync_scaling_clip) {
		Clip* newInputTickScaleClip = live.sync_scaling_clip;
		setSyncScalingClipRaw(nullptr); // We shouldn't have set this manually earlier, anyway - we just saved hassle
		setInputTickScaleClip(newInputTickScaleClip);
	}

	model_log::debug("aaa3"_f);

	reassessWhetherAnyClipsSoloing();

	setupPatchingForAllParamManagers();
	deluge::model::settleLoadedDelays(*this);

	// The DOM is the sole owner of the song-global unpatched automation node storage (project.master_params'
	// global-effectable block); the engine set owner-resolves to it, so every edit and undo operates on DOM-owned data
	// and save reads it directly. The <songParams> read path above already created and bound the store; this handles
	// the file-had-no-<songParams> case (seed from the engine defaults, then bind). The engine holds no node data to
	// move; reads and edits land in the store directly.
	bindSongParamStore();

	// Bind each instrument clip's automation node storage to DOM-owned DocParamSets, like the audio-clip and
	// song-global bindings above. setupPatchingForAllParamManagers has finalized every instrument clip's param manager
	// by now. bindMainParamSetDomStores binds unpatched (always) + patched (synth/drum only) and no-ops for MIDI/CV.
	// For KIT clips the drum params live per-NoteRow, so bind each row's manager too (the kit clip-level manager is
	// its unpatched-only global FX). ParamSets are heap-allocated, so their stores survive NoteRow relocation and
	// receive().
	{
		std::array<ClipArray*, 2> const instClipArrays{&live.clips.session_clips, &live.clips.arrangement_only_clips};
		for (ClipArray* clipArray : instClipArrays) {
			for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
				Clip* thisClip = (*clipArray)[c];
				if (thisClip->type != ClipType::INSTRUMENT || thisClip->output == nullptr) {
					continue;
				}
				OutputType ot = thisClip->output->type;
				// Only bind sound managers (unpatched ParamSet at summaries[0]). MIDI/CV clip managers hold a
				// MIDIParamCollection there, not a ParamSet, so bindMainParamSetDomStores would corrupt them.
				if (ot == OutputType::SYNTH) {
					thisClip->paramManager.bindMainParamSetDomStores(); // synth: unpatched + patched
				}
				else if (ot == OutputType::KIT) {
					thisClip->paramManager.bindMainParamSetDomStores(); // kit clip-level global-FX (unpatched)
					InstrumentClip* instrumentClip = static_cast<InstrumentClip*>(thisClip);
					for (int32_t n = 0; n < std::ssize(instrumentClip->noteRows); n++) {
						NoteRow& noteRow = instrumentClip->noteRows[n];
						if (noteRow.drum != nullptr && noteRow.drum->type == DrumType::SOUND) {
							noteRow.params().bindMainParamSetDomStores(); // per-SoundDrum: unpatched + patched
						}
					}
				}
				else if (ot == OutputType::MIDI_OUT) {
					// A MIDI_OUT clip manager holds a MIDIParamCollection (variable per-CC AutoParams) at
					// summaries[0], not a ParamSet. Relocate its CC automation into the clip's per-clip tree store,
					// keyed by Clip::id in project.clip_params like audio clips, because MIDI CC automation is
					// per-clip (each InstrumentClip owns it; never instrument-shared, never held by an instrument).
					// doc() builds an OwnerId::clip(clip) / Kind::MIDI address for these. CV has no MIDIParamCollection
					// and is skipped.
					if (thisClip->paramManager.containsAnyParamCollectionsIncludingExpression()) {
						MIDIParamCollection* midi = thisClip->paramManager.getMIDIParamCollection();
						// Clips always have a durable id (ctor-minted), so relocate keyed by it.
						if (std::optional<uint32_t> id = thisClip->id()) {
							deluge::project::DocParamManager& mgr = project.clip_params.write(
							    *id, deluge::edits::sink<deluge::project::ClipParamRecords>(project));
							mgr.midi_params = deluge::bridge::toDocMidiParams(*midi);
							// A pre-V2.0 file's CCs interpolated: made good in the model, before the collection reads
							// it
							auto* instrumentClip = static_cast<InstrumentClip*>(thisClip);
							if (instrumentClip->preV2CcLoopLength != 0) {
								(void)deluge::project::fix_pre_v2_cc_lanes(mgr.midi_params,
								                                           instrumentClip->preV2CcLoopLength);
								instrumentClip->preV2CcLoopLength = 0;
							}
							midi->bindTreeMidi({.model = &project, .owner = deluge::project::ClipId{*id}});
						}
					}
				}
			}
		}
	}

	int32_t playbackWillStartInArrangerAtPos =
	    playbackHandler.playbackState ? persistentView.lastClipInstanceEnteredStartPos : -1;

	sortOutWhichClipsAreActiveWithoutSendingPGMs(modelStack, playbackWillStartInArrangerAtPos);

	// Advance the serial-id counters past every id restored from the file, so any object created
	// after load gets a fresh, non-colliding id.
	syncSerialIdCountersFromLoaded();
	deluge::model::clip_writes::adopt_all(*this); // the lists the read built are the records' from here

	return Error::NONE;
}

Error Song::readClipsFromFile(Deserializer& reader, ClipArray* clipArray) {
	char const* tagName;
	reader.match('[');
	while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {

		int32_t allocationSize;
		ClipType clipType;

		if (!strcmp(tagName, "track") || !strcmp(tagName, "instrumentClip")) {
			allocationSize = sizeof(InstrumentClip);
			clipType = ClipType::INSTRUMENT;

readClip:
			if (!clipArray->reserveExtra(1)) {
				return Error::INSUFFICIENT_RAM;
			}

			void* memory = deluge::memory::alloc_fast(allocationSize);
			if (!memory) {
				return Error::INSUFFICIENT_RAM;
			}

			// Read the clip's shell (id + the three pure DocClip fields) tree-natively from the Value node, construct
			// the clip with its file id (the ctor binds clip_structure[id]), then delegate the rest to the streaming
			// readFromFile, which has no handlers for the shell tags and skips them.
			const deluge::serialization::Value* clipNode = deluge::storage::treeReaderOf(reader).currentValue();
			uint32_t loadedId = 0;
			if (clipNode != nullptr) {
				if (const deluge::serialization::Value* n = clipNode->find("id")) {
					loadedId = static_cast<uint32_t>(stringToInt(n->str().c_str()));
				}
			}

			Clip* newClip;
			if (clipType == ClipType::INSTRUMENT) {
				newClip = new (memory) InstrumentClip(*this, /*initViewFromSong=*/false, loadedId);
			}
			else {
				newClip = new (memory) AudioClip(*this, loadedId);
			}

			// Shell fields: pure setters on the bound store.
			if (clipNode != nullptr) {
				if (const deluge::serialization::Value* n = clipNode->find("section")) {
					newClip->setSection(
					    std::min<uint8_t>(stringToInt(n->str().c_str()), (uint8_t)(kMaxNumSections - 1)));
				}
				if (const deluge::serialization::Value* n = clipNode->find("colourOffset")) {
					newClip->setColourOffset(stringToInt(n->str().c_str()));
				}
				if (const deluge::serialization::Value* n = clipNode->find("launchStyle")) {
					newClip->setLaunchStyle(
					    deluge::project::parse_launch_style(n->str()).value_or(LaunchStyle::DEFAULT));
				}
				// loopLength: "length" is the current attribute name, "trackLength" the legacy alias. Clamp to >=1 and
				// seed originalLength.
				const deluge::serialization::Value* lenNode = clipNode->find("length");
				if (lenNode == nullptr) {
					lenNode = clipNode->find("trackLength");
				}
				if (lenNode != nullptr) {
					newClip->setLoopLength(std::max<int32_t>(1, stringToInt(lenNode->str().c_str())));
					newClip->originalLength = newClip->loopLength();
				}

				// Plain base-clip attributes: pure field writes.
				if (const deluge::serialization::Value* n = clipNode->find("isPlaying")) {
					newClip->activeIfNoSolo = (stringToInt(n->str().c_str()) != 0);
				}
				if (const deluge::serialization::Value* n = clipNode->find("isSoloing")) {
					newClip->soloingInSessionMode = (stringToInt(n->str().c_str()) != 0);
				}
				if (const deluge::serialization::Value* n = clipNode->find("isArmedForRecording")) {
					newClip->armedForRecording = (stringToInt(n->str().c_str()) != 0);
				}
				// "status" is the legacy back-compat form of isPlaying/isSoloing (status==2 -> playing, never soloing).
				if (const deluge::serialization::Value* n = clipNode->find("status")) {
					newClip->soloingInSessionMode = false;
					newClip->activeIfNoSolo = (stringToInt(n->str().c_str()) == 2);
				}
				if (const deluge::serialization::Value* n = clipNode->find("sequenceDirection")) {
					newClip->setSequenceDirectionModeRaw(
					    deluge::project::parse_sequence_direction(n->str()).value_or(SequenceDirection::FORWARD));
				}

				// Selection / sync-scale hints: read the flag, then perform the Song-state side effect. Clips are
				// processed in file order, so these last-wins singletons resolve the same as if fired mid-readFromFile.
				// isSyncScaleClip is guarded by synthetic/syncscale.XML.
				if (const deluge::serialization::Value* n = clipNode->find("beingEdited")) {
					if (stringToInt(n->str().c_str())) {
						setCurrentClip(newClip);
						runtimeView.inClipMinderViewOnLoad = true;
					}
				}
				if (const deluge::serialization::Value* n = clipNode->find("selected")) {
					if (stringToInt(n->str().c_str())) {
						setCurrentClip(newClip);
						runtimeView.inClipMinderViewOnLoad = false;
					}
				}
				const deluge::serialization::Value* syncNode = clipNode->find("isSyncScaleClip");
				if (syncNode == nullptr) {
					syncNode = clipNode->find("isSyncScaleTrack"); // legacy alias
				}
				if (syncNode != nullptr && stringToInt(syncNode->str().c_str())) {
					setSyncScalingClipRaw(newClip);
				}

				// muteMidiCommand: a nested <note> object, read tree-natively via LearnedMIDI::readFromTree. Covered by
				// the corpus song carrying a muteMidiCommand (song_roundtrip + json_roundtrip).
				if (const deluge::serialization::Value* muteNode = clipNode->find("muteMidiCommand")) {
					newClip->muteMIDICommand.readNoteFromTree(*muteNode, reader);
				}

				// Per-type view-state: each clip type reads its own pure UI/view attributes.
				newClip->readShellFromTree(*clipNode);
			}

			Error error = newClip->readFromFile(reader, this);
			if (error != Error::NONE) {
				newClip->~Clip();
				delugeDealloc(memory);
				return error;
			}

			(void)clipArray->insertClipAt(newClip, std::ssize(*clipArray)); // We made sure enough space, above

			reader.exitTag(nullptr, true); // exit value object
			reader.match('}');             // exit box.
		}
		else if (!strcmp(tagName, "audioClip")) {
			allocationSize = sizeof(AudioClip);
			clipType = ClipType::AUDIO;

			goto readClip;
		}
		else if (*tagName) {
			reader.exitTag(tagName);
		}
	}
	reader.match(']'); // leave array.
	return Error::NONE;
}

// Needs to be in a separate function than the above because the main song XML file needs to be closed first before
// this is called, because this will open other (sample) files
void Song::loadAllSamples(bool mayActuallyReadFiles, deluge::storage::AudioLoadContext* context) {
	deluge::storage::BlockingSampleLoad load{mayActuallyReadFiles, context};
	walkSampleDemands(load);
}

void Song::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		(void)thisOutput->walkSampleDemands(visitor); // An abort stops only that output's walk.
	}

	// NOTE: Using AllClips instead of AudioClips to ensure we call into the audio engine during
	// the scan, instead of only when we find audio clips!
	for (Clip* clip : AllClips::everywhere(this)) {
		visitor.clipCheckpoint();
		if (clip->type == ClipType::AUDIO) {
			(void)((AudioClip*)clip)->walkSampleDemands(visitor);
		}
	}
}

void Song::loadCrucialSamplesOnly(deluge::storage::AudioLoadContext* context) {
	deluge::storage::BlockingSampleLoad load{true, context};
	walkCrucialSampleDemands(load);
}

void Song::walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	// TODO: This searches just as much as loadAllSamples, why does this not need to call into the
	// audio engine? Is the searching actually ok, and only the loadSample() counts should be considered
	// for calling into the audio engine?
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->getActiveClip() && isClipActive(thisOutput->getActiveClip())) {
			(void)thisOutput->walkCrucialSampleDemands(visitor);
		}
	}

	for (AudioClip* clip : AudioClips::everywhere(this)) {
		if (clip->isActiveOnOutput()) {
			(void)clip->walkSampleDemands(visitor);
		}
	}
}

void Song::deleteSoundsWhichWontSound() {

	// Delete Clips inactive on Output
	// For each Clip in session and arranger
	AllClips allClips = AllClips::everywhere(this);
	for (ClipIterator it = allClips.begin(); it != allClips.end();) {
		Clip* clip = *it;

		if (!clip->isActiveOnOutput() && !deluge::project::edit_keep_alive().keeps_clip(clip->id())) {
			// Arranger instances may still reference this Clip - remove them so they don't dangle (E455)
			clip->output->deleteAnyInstancesOfClip(*this, clip);
			it.deleteClip(InstrumentRemoval::NONE);
		}
		else {
			++it;
		}
	}

	// Now there's only one Clip left per Output

	// Delete Clips which won't sound
	// For each Clip in session and arranger
	for (ClipIterator it = allClips.begin(); it != allClips.end();) {
		Clip* clip = *it;

		if (clip->deleteSoundsWhichWontSound(this)) {
			clip->output->deleteAnyInstancesOfClip(*this, clip);
			it.deleteClip(InstrumentRemoval::DELETE);
		}
		else {
			++it;
		}
	}

	{
		deluge::edits::Context ctx{*this, project};
		deluge::model::RecordOperation operation{this}; // one table for every output's
		for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
			deluge::edits::writes::clear(ctx, *thisOutput);
		}
	}

	live.parked.let_go_all(*this);

	// Can't delete the ones with no Clips, cos these might be needed by their ModControllables
	deleteAllBackedUpParamManagersWithClips();
}

deluge::effects::MasterChainInputs Song::renderAudio(std::span<StereoSample> outputBuffer,
                                                     deluge::dsp::Q<31>* reverbBuffer, int32_t sideChainHitPending) {

	const deluge::players::ManagerReads songParams{paramManager}; // what plays: the song's track player
	const deluge::dsp::Q<27> volumePostFX = live.master_channel.conversions().volume(
	    reads(songParams).knob(deluge::bridge::unpatchedIndex(deluge::host::chains::param::kVolume)),
	    deluge::model::volume_from_knob);
	// The outputs take the halved volume's word as their reverb adjust
	const int32_t reverbAmountAdjust = halve_floor(volumePostFX).raw();

	// A "post-FX volume" calculation also happens in audioDriver.render(), which is a bit more relevant really
	// because that's where filters are happening

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	deluge::model::for_each_output(*this, [&](Output& output) {
		if (!output.inValidState) {
			return;
		}

		bool isClipActiveNow =
		    (output.getActiveClip() && isClipActive(output.getActiveClip()->getClipBeingRecordedFrom()));
		if (output.shouldRenderInSong()) {
			// Masks nothing on the device's audio tier, where an output can take a millisecond and the USB interrupt
			// (control requests and MIDI) must not wait that long. Offline export renders on the interaction tier,
			// where this is what keeps the other tiers out.
			AudioExcludedSection renderSection;
			const auto profiled =
			    deluge::profile::audio_detail::span("output {name}"_f, deluge::site::capped<24>(output.name));
			output.renderOutput(modelStack, outputBuffer, reverbBuffer, reverbAmountAdjust, sideChainHitPending,
			                    !isClipActiveNow, isClipActiveNow);
		}
	});
	// If recording the "MIX", this is the place where we want to grab it - before any master FX or volume applied
	// Go through each SampleRecorder, feeding them audio
	for (SampleRecorder* recorder = AudioEngine::firstRecorder; recorder; recorder = recorder->next) {

		if (recorder->status >= RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING) {
			continue;
		}

		if (recorder->mode == AudioInputChannel::MIX) {
			recorder->feedAudio(outputBuffer, true);
		}
	}

	// The master's inputs are read before the tick below; its chain renders in the engine, around the reverb.
	const deluge::effects::MasterChainInputs master = deluge::model::masterChainInputs(*this, volumePostFX);

	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
	    && currentPlaybackMode == &arrangement) {
		// The song's track player ticks its params
		trackPlayer_.tick_samples(static_cast<int32_t>(outputBuffer.size()));
	}
	return master;
}

void Song::setTimePerTimerTick(uint64_t newTimeBig) {
	deluge::project::SongSettings after = settings();
	after.samples_per_timer_tick_big = newTimeBig;
	writeSettings(after);
}

void Song::setSwingAmount(int8_t amount) {
	deluge::project::SongSettings after = settings();
	after.groove.swing_amount = amount;
	writeSettings(after);
}

bool Song::hasAnySwing() {
	return settings_as_played().groove.hasSwing(); // the render's tick asks
}

void Song::resyncLFOs(bool reset_state) {

	deluge::model::for_each_output(*this, [&](Output& each) {
		Output* const thisOutput = &each;
		if (reset_state || thisOutput->getActiveClip()) {
			thisOutput->resyncLFOs(reset_state);
		}
		// Yes, do it even for Clips that aren't actually "playing" / active in the Song
	});
}

NoteRow* Song::findNoteRowForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	// For each Clip in session and arranger for specific Output - but if currentlySwappingInstrument, use master
	// list for arranger Clips
	ClipArray* clipArray = &live.clips.session_clips;
	bool doingClipsProvidedByOutput = false;
decideNumElements:
	int32_t numElements = std::ssize(*clipArray);
	// TODO: Should use AllClips(), but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		InstrumentClip* instrumentClip;
		if (!doingClipsProvidedByOutput) {
			Clip* clip = (*clipArray)[c];
			if (clip == stopTraversalAtClip) {
				return nullptr;
			}
			if (clip->output != kit) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clip;
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *kit)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clipInstance->clip;
		}

		NoteRow* noteRow = instrumentClip->row_playing(drum); // the row holding the drum's params now
		if (noteRow) {
			return noteRow;
		}
	}
	if (!doingClipsProvidedByOutput && clipArray == &live.clips.session_clips) {
		if (arrangementClipsMayLackInstances) {
			clipArray = &live.clips.arrangement_only_clips;
			goto decideNumElements;
		}
		else {
			doingClipsProvidedByOutput = true;
			numElements = deluge::model::instances_of(*this, *kit).size();
			goto traverseClips;
		}
	}

	return nullptr;
}

ParamManagerForTimeline* Song::findParamManagerForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip) {
	NoteRow* noteRow = findNoteRowForDrum(kit, drum, stopTraversalAtClip);
	if (!noteRow) {
		return nullptr;
	}
	return &noteRow->params();
}

void Song::setupPatchingForAllParamManagersForDrum(SoundDrum* drum) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// We don't know the Kit / Instrument. That's unfortunate. We'll work it out if we can
	Output* output = nullptr;

	// For each Clip in session and arranger for specific Output - but if currentlySwappingInstrument, use master
	// list for arranger Clips
	ClipArray* clipArray = &live.clips.session_clips;
	bool doingClipsProvidedByOutput = false;
decideNumElements:
	int32_t numElements = std::ssize(*clipArray);
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		InstrumentClip* instrumentClip;
		if (!doingClipsProvidedByOutput) {
			Clip* clip = (*clipArray)[c];

			if (output) {
				if (clip->output != output) {
					continue;
				}
			}
			else {
				if (clip->output->type != OutputType::KIT) {
					continue;
				}
			}

			instrumentClip = (InstrumentClip*)clip;
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *output)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			instrumentClip = (InstrumentClip*)clipInstance->clip;
		}

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);

		ModelStackWithNoteRow* modelStackWithNoteRow =
		    drum->kit != nullptr && drum->lane()
		        ? deluge::bridge::drum_stack_on(*modelStackWithTimelineCounter, *drum->kit, instrumentClip,
		                                        *drum->lane())
		        : nullptr;

		NoteRow* noteRow = modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;
		if (noteRow) {
			if (!output) {
				output =
				    instrumentClip->output; // The "if" check at the start should be unnecessary... but just in case.
			}

			if (noteRow->params().containsAnyMainParamCollections()) {

				ModelStackWithParamCollection* modelStackWithParamCollection = noteRow->params().getPatchCableSet(
				    modelStackWithNoteRow->addOtherTwoThings(drum, &noteRow->params()));

				((PatchCableSet*)modelStackWithParamCollection->paramCollection)
				    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
					                *modelStackWithParamCollection->paramManager);
			}
		}
	}

	// If we just finished iterating the sessionClips, we next want to do the arrangementOnlyClips.
	if (!doingClipsProvidedByOutput && clipArray == &live.clips.session_clips) {
		// If Instrument is currently being "swapped", or if we still don't actually know the Output, then we have
		// to do things the slow way and search every arrangementOnlyClip
		if (arrangementClipsMayLackInstances || !output) {
			clipArray = &live.clips.arrangement_only_clips;
			goto decideNumElements;
		}

		// Or more ideally, we would have found the Output along the way, so we can just grab its arrangement-only
		// Clips directly from it
		else {
			doingClipsProvidedByOutput = true;
			numElements = deluge::model::instances_of(*this, *output).size();
			goto traverseClips;
		}
	}
}

void Song::setupPatchingForAllParamManagersForInstrument(SoundInstrument* sound) {

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack = setupModelStackWithSong(modelStackMemory, this)
	                                                ->addTimelineCounter(nullptr)
	                                                ->addModControllableButNoNoteRow(sound);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != sound) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *sound)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		modelStack->setTimelineCounter(clip);
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addParamManager(&clip->paramManager);
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

		((PatchCableSet*)modelStackWithParamCollection->paramCollection)
		    ->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
			                *modelStackWithParamCollection->paramManager);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *sound).size();
		goto traverseClips;
	}
}

void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForInstrument(
    deluge::midi::Device& cable, SoundInstrument* instrument) {

	if (cable.settings().velocity_to_level == 0) {
		return;
	}

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack = setupModelStackWithSong(modelStackMemory, this)
	                                                ->addTimelineCounter(nullptr)
	                                                ->addModControllableButNoNoteRow(instrument);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != instrument) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *instrument)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		modelStack->setTimelineCounter(clip);
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addParamManager(&clip->paramManager);
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

		PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

		patchCableSet->grabVelocityToLevelFromMIDICable(cable);
		patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
		                             *modelStackWithParamCollection->paramManager);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *instrument).size();
		goto traverseClips;
	}
}

// kit is required, fortunately. Unlike some of the other "for drum" functions here.
void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForDrum(deluge::midi::Device& cable,
                                                                                      SoundDrum* drum, Kit* kit) {

	if (cable.settings().velocity_to_level == 0) {
		return;
	}

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// For each Clip in session and arranger for specific Output
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: Should use AllClips but less obvious, so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != kit) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *kit)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		ModelStackWithNoteRow* modelStackWithNoteRow =
		    drum->kit != nullptr && drum->lane()
		        ? deluge::bridge::drum_stack_on(*modelStackWithTimelineCounter, *drum->kit,
		                                        static_cast<InstrumentClip*>(clip), *drum->lane())
		        : nullptr;
		NoteRow* noteRow = modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;
		if (!noteRow) {
			continue;
		}

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStackWithNoteRow->addModControllable((SoundDrum*)drum)->addParamManager(&noteRow->params());

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    noteRow->params().getPatchCableSet(modelStackWithThreeMainThings);

		PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

		patchCableSet->grabVelocityToLevelFromMIDICable(cable);
		patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
		                             *modelStackWithParamCollection->paramManager);
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *kit).size();
		goto traverseClips;
	}
}

void Song::grabVelocityToLevelFromMIDICableAndSetupPatchingForEverything(deluge::midi::Device& cable) {
	// if (device->settings().velocity_to_level == 0) return; // In this case, we'll take 0 to actually mean zero.

	// TODO: backed up ParamManagers?

	// If currently swapping an Instrument, it can't be assumed that all arranger-only Clips for this Instrument are
	// in its arrangement instances, which otherwise is a nice time-saver

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (Clip* clip : AllClips::everywhere(this)) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		Output* output = clip->output;

		if (output->type == OutputType::SYNTH) {
			SoundInstrument* synth = (SoundInstrument*)output;
			if (synth->midiInput.containsSomething() && synth->midiInput.cable == &cable) {

				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    modelStackWithTimelineCounter->addModControllableButNoNoteRow(synth)->addParamManager(
				        &clip->paramManager);

				ModelStackWithParamCollection* modelStackWithParamCollection =
				    clip->paramManager.getPatchCableSet(modelStackWithThreeMainThings);

				PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;
				patchCableSet->grabVelocityToLevelFromMIDICable(cable);

				patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
				                             *modelStackWithParamCollection->paramManager);
			}
		}

		else if (output->type == OutputType::KIT) {
			Kit* kit = (Kit*)output;

			for (Drum* drum : kit->drums()) {
				if (drum->type == DrumType::SOUND && drum->midiInput.containsSomething()
				    && drum->midiInput.cable == &cable) {

					ModelStackWithNoteRow* modelStackWithNoteRow =
					    drum->lane() ? deluge::bridge::drum_stack_on(*modelStackWithTimelineCounter, *kit,
						                                             static_cast<InstrumentClip*>(clip), *drum->lane())
						             : nullptr;
					NoteRow* noteRow =
					    modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;
					if (!noteRow) {
						continue;
					}

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithNoteRow->addModControllable((SoundDrum*)drum)
					        ->addParamManager(&noteRow->params());

					ModelStackWithParamCollection* modelStackWithParamCollection =
					    noteRow->params().getPatchCableSet(modelStackWithThreeMainThings);

					PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

					patchCableSet->grabVelocityToLevelFromMIDICable(cable);
					patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
					                             *modelStackWithParamCollection->paramManager);
				}
			}
		}
	}
}

deluge::music::ScaleChoice Song::cycleThroughScales(DetachedRowsSink* sink) {
	const deluge::music::ScaleRegistry& scales = deluge::music::built_in_scales();
	const deluge::music::ScaleChoice startScale = project.scale.key.scale_choice();
	deluge::music::ScaleChoice newScale = startScale;
	// Try the next scale until one works, or we've tried them all.
	while (true) {
		newScale = deluge::music::step_choice(scales, newScale, deluge::music::Direction::Up);
		const auto* preset = std::get_if<deluge::music::ScaleId>(&newScale);
		if ((preset == nullptr || !settings().disabled_scales.contains(*preset)) && setScale(newScale, sink)) {
			return newScale;
		}
		if (newScale == startScale) {
			return newScale;
		}
	}
}

std::optional<deluge::music::ScaleChoice> Song::setScale(deluge::music::ScaleChoice newScale, DetachedRowsSink* sink) {
	if (const auto* preset = std::get_if<deluge::music::ScaleId>(&newScale)) {
		if (setScaleNotes(deluge::music::built_in_scales().get(*preset).steps, sink)) {
			return newScale;
		}
		return std::nullopt;
	}
	if (!project.scale.user_scale_notes.empty() && setScaleNotes(project.scale.user_scale_notes, sink)) {
		return newScale;
	}
	return std::nullopt;
}

bool Song::setScaleNotes(deluge::music::PitchClassSet newScaleNotes, DetachedRowsSink* sink) {
	newScaleNotes.add(0); // ensure root

	// Scales of up to 7 notes map every note by its degree letter, which never refuses: notes on a letter the new scale
	// lacks keep their pitch (music/western/degree_letters.cppm). Larger user scales go through the mapper, counting
	// each note as its anchor, so accidentals do not alter the mapping.
	const deluge::music::NotesInUse inUse{.anchors = anchorsInScaleModeClips(project.scale.key),
	                                      .pitches = notesInScaleModeClips()};
	const std::optional<deluge::music::KeyChange> changes =
	    deluge::music::scale_change_to(project.scale.key, newScaleNotes, inUse, project.scale.scale_mapper);
	if (!changes) {
		return false;
	}

	(void)replaceMusicalMode(*changes, true, deluge::music::AccidentalHandling::FollowAnchor, 0, sink);

	project.scale.key.mode = newScaleNotes;

	// Save possible user scale
	if (!deluge::music::built_in_scales().match(newScaleNotes)) {
		project.scale.user_scale_notes = newScaleNotes;
	}

	return true;
}

// What does this do exactly, again?
void Song::ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Sound* sound) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);
		instrumentClip->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithTimelineCounter, sound);
	}
}

namespace {

/// @return @p samples samples per timer tick as UQ32.32, at least the shortest tick, at most the longest.
uint64_t tick_big_of(double samples) {
	if (samples >= (double)4294967296) {
		return std::numeric_limits<uint64_t>::max();
	}
	const auto big = static_cast<uint64_t>(samples * 4294967296 + 0.5);
	return (big >> 32) < kMinTimePerTimerTick ? (uint64_t)kMinTimePerTimerTick << 32 : big;
}

} // namespace

void Song::setTempoFromNumSamples(double newTempoSamples) {
	setTimePerTimerTick(tick_big_of(newTempoSamples));
}

namespace {
/// The song's tempo param's address.
deluge::project::ParamAddress tempoAddress() {
	return deluge::project::ParamAddress{.owner = deluge::project::OwnerId::song(),
	                                     .space = deluge::project::ParamSpace::ENGINE,
	                                     .id = deluge::host::chains::param::kTempo};
}
} // namespace

void Song::setBPM(float tempoBPM) {
	setTempoLane(tempoBPM);
	setBPMInner(tempoBPM);
}

void Song::setTempoLane(float tempoBPM) {
	// record it with accuracy of .01. Max tempo is about 20 000bpm so this should fit fine
	auto intTempo = (int32_t)(tempoBPM * 100);
	int32_t pos = -1;   // means use the live position
	int32_t length = 0; // means record at live position

	// if you're holding a pad in arranger view and external clock is not active
	const std::optional<int32_t> pressed = arrangerPressedPos();
	if (pressed && !playbackHandler.isExternalClockActive()) [[unlikely]] {
		// Edit the tempo BPM for a specific point on the timeline (e.g. by holding on
		// a grid timeline pad while moving tempo encoder in arranger view).
		//
		// This fills in the tempo automation on the timeline with "tempoBPM" from
		// "pos" until the next automation event.
		pos = *pressed;
		if (const std::optional<deluge::bridge::LaneTarget> tempo = deluge::bridge::lane_at(*this, tempoAddress())) {
			length = std::min<int32_t>(deluge::automation::distance_to_next_node(
			                               *tempo, pos, deluge::automation::loop_length_of(*tempo), false),
			                           arrangerMaxLength());
		}
	}

	// The lane at the live position (length 0), or a region from a held arranger pad; folded into the newest step,
	// which the tempo's own write opens. Records while recording: the tempo encoder sets the tempo only with SHIFT up
	// (SHIFT turns the swing), and a song's own setup and load hold none.
	deluge::edits::Context editCtx{*this, this->project};
	deluge::edits::SetParamValue edit{tempoAddress(),
	                                  intTempo,
	                                  deluge::project::WhileRecording::Record,
	                                  pos,
	                                  length,
	                                  deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::apply(editCtx, edit);
}

void Song::clearTempoAutomation() {
	deluge::edits::Context editCtx{*this, this->project};
	(void)deluge::edits::delete_param_automation(editCtx, tempoAddress(), ActionAddition::ALLOWED,
	                                             deluge::edits::SetParamValue::Resolve::EXACT);
}

void Song::setBPMInner(float tempoBPM) {
	setTempoFromNumSamples(samplesPerTimerTickAt(tempoBPM));
}

double Song::samplesPerTimerTickAt(float tempoBPM) const {
	const int32_t magnitude = timing().inside_world_tick_magnitude();
	if (magnitude > 0) {
		tempoBPM *= ((uint32_t)1 << magnitude);
	}
	double timePerTimerTick = (double)110250 / tempoBPM;
	if (magnitude < 0) {
		timePerTimerTick *= ((uint32_t)1 << (-magnitude));
	}
	return timePerTimerTick;
}

float Song::bpmFromParams(int32_t magnitude, int8_t whichValue) const {
	float newBPM = metronomeValuesBPM[whichValue];
	magnitude += getInputTickMagnitude();
	if (magnitude > 0) {
		newBPM /= ((uint32_t)1 << magnitude);
	}
	else if (magnitude < 0) {
		newBPM *= ((uint32_t)1 << (0 - magnitude));
	}
	return newBPM;
}

void Song::deleteClipObject(Clip* clip, bool songBeingDestroyedToo, InstrumentRemoval instrumentRemovalInstruction) {
	// An arrangement take's spare goes with it, and a pending overdub's next
	if (clip->type == ClipType::AUDIO) {
		if (AudioClip* spare = static_cast<AudioClip*>(clip)->spare.exchange(nullptr)) {
			deleteClipObject(spare, songBeingDestroyedToo, InstrumentRemoval::NONE);
		}
	}
	if (Clip* next = clip->overdubSpare.exchange(nullptr)) {
		deleteClipObject(next, songBeingDestroyedToo, InstrumentRemoval::NONE);
	}

	// The clip's tree-resident param store (if any) is retired with the clip. Capture the key now while
	// the clip is valid; erase the entry after the clip (and its bound ParamSets) are destructed below.
	std::optional<uint32_t> treeParamId = clip->id();

	if (!songBeingDestroyedToo) {
		// Callers must remove any instances referencing this Clip first, or the arrangement is left pointing at
		// freed memory - and pickAnActiveClipIfPossible() would pick this Clip back up mid-destruction (E411/E412).
		deluge::contract::check(!(clip->output && clip->output->clipHasInstance(*this, clip)), "E455"_f);

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, this, clip);

		clip->prepareForDestruction(modelStack, instrumentRemovalInstruction);
		deluge::bridge::forgetClipMappings(*this, clip->id()); // its mute command goes with it

		// The render may still hold the clip from block to block (currentClip, syncScalingClip, another clip's
		// beingRecordedFromClip, the view's active timeline counter): it lets go of those at its next block, and only
		// then is the clip freed.
		AudioEngine::retire(clip);
		return;
	}

	// From ~Song(): the whole song is unreachable, so nothing the render reads can reach the clip.
#if ALPHA_OR_BETA_VERSION
	if (clip->type == ClipType::AUDIO) {
		// Trying to diversify Qui's E278
		deluge::contract::check(!(((AudioClip*)clip)->recorder), "i001"_f);
	}
#endif

	void* toDealloc = dynamic_cast<void*>(clip);
	clip->~Clip();
	delugeDealloc(toDealloc);

	if (treeParamId.has_value()) {
		project.clip_params.remove(*treeParamId, deluge::edits::sink<deluge::project::ClipParamRecords>(project));
	}
}

int32_t Song::getMaxMIDIChannelSuffix(int32_t channel, const Output* ignoring) {
	if (channel >= 16) {
		return -1; // MPE zones - just don't do freakin suffixes?
	}

	bool* inUse = (bool*)shortStringBuffer; // Only actually needs to be 27 long
	memset(inUse, 0, 27);

	int32_t maxSuffix = -2;

	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->type == OutputType::MIDI_OUT && output != ignoring) {
			MIDIInstrument* instrument = (MIDIInstrument*)output;
			if (instrument->getChannel() == channel) {
				int32_t suffix = instrument->channelSuffix;
				if (suffix < -1 || suffix >= 26) {
					continue; // Just for safety
				}
				inUse[suffix + 1] = true;
				if (suffix > maxSuffix) {
					maxSuffix = suffix;
				}
			}
		}
	}

	// Find first empty suffix
	for (int32_t s = -1; s < 26; s++) {
		if (!inUse[s + 1]) {
			if (s < maxSuffix) {
				return maxSuffix;
			}
			else {
				return s;
			}
		}
	}

	// If here, they're all full up - that's not great
	return 25; // "Z"
}

bool Song::getAnyClipsSoloing() const {
	return anyClipsSoloing;
}

void Song::reassessWhetherAnyClipsSoloing() {
	anyClipsSoloing = false;

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->soloingInSessionMode) {
			anyClipsSoloing = true;
			return;
		}
	}
}

void Song::turnSoloingIntoJustPlaying(bool getRidOfArmingToo) {
	if (!anyClipsSoloing) {
		if (getRidOfArmingToo) {

			// Just get rid of arming
			for (int32_t l = 0; l < std::ssize(live.clips.session_clips); l++) {
				Clip* loopable = live.clips.session_clips[l];
				if (loopable->launchStyle() == LaunchStyle::DEFAULT
				    && currentSong->project.arrangement.sections[loopable->section()].num_repetitions != -2) {
					loopable->setArmState(ArmState::OFF);
				}
			}
		}
		return;
	}

	// Stop all other playing-but-not-soloing Clips, and turn all soloing Clip into playing Clip!
	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		clip->activeIfNoSolo = clip->soloingInSessionMode;
		clip->soloingInSessionMode = false;

		if (getRidOfArmingToo) {
			if (clip->launchStyle() != LaunchStyle::FILL && clip->launchStyle() != LaunchStyle::ONCE) {
				clip->setArmState(ArmState::OFF);
			}
		}
	}

	anyClipsSoloing = false;
}

float Song::getTimePerTimerTickFloat() {
	return (float)timing().samples_per_timer_tick_big / 4294967296;
}

uint32_t Song::getTimePerTimerTickRounded() {
	return (uint64_t)((uint64_t)timing().samples_per_timer_tick_big + (uint64_t)(uint32_t)2147483648uL) >> 32; // Rounds
}

void Song::addOutput(Output* output, bool atStart) {
	deluge::model::RecordOperation operation{*this}; // the render reads the new output when the add ends

	if (readingFromFile_) {
		// The read lists its outputs as its file names them: its records' tracks are seeded from the list at its end
		Output** prevPointer = live.media.first_output.link();
		if (!atStart) {
			while (*prevPointer) {
				prevPointer = &(*prevPointer)->next;
			}
		}
		AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
		noteOutputListEdit(this);
		output->next = *prevPointer;
		*prevPointer = output;
	}
	else {
		// Its id first, by adoptOutput()'s rule: its track is named by it
		if (output->doc() == nullptr && (!output->id() || project.output_structure.find(*output->id()) != nullptr)) {
			output->setId(generateNewOutputId());
		}
		if (!live.parked.is_parked(*output)) {
			live.parked.hand_in(*output);
		}
		{
			const deluge::project::DefaultWriteScope record_scope{
			    deluge::project::LaneWrite::Load}; // the track the list follows; the step that adds it holds it
			deluge::project::Topology& topology = project.topology;
			const deluge::project::TrackId id{*output->id()};
			const std::size_t place = atStart ? 0 : topology.track_count();
			if (topology.track(id) != nullptr) {
				topology.move_track(id, place,
				                    deluge::edits::sink<deluge::project::TrackOrderRecord>(
				                        project)); // a track an edit made ahead of its output (writes::swap)
			}
			else {
				(void)topology.add_track(deluge::bridge::track_of(*output), place,
				                         deluge::edits::sink<deluge::project::TrackRecords>(project),
				                         deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
			}
		}
		deluge::model::reconcile_tracks(*this);
	}
	if (atStart) {
		persistentView.arrangementYScroll++;
	}

	if (output->soloingInArrangementMode) {
		anyOutputsSoloingInArrangement = true;
	}

	// Must resync LFOs - these (if synced) will roll even when no activeClip
	if (this == currentSong) {
		output->resyncLFOs();
	}

	// An output added to a running song joins the model now: its record and, for a synth, its sound's slot.
	if (!readingFromFile_) {
		adoptOutput(output); // which seeds what the render plays from it
	}
}

// Make sure you first free all the Instrument's voices before calling this!
void Song::deleteOutputThatIsInMainList(
    Output* output,
    bool stopAnyAuditioningFirst // Usually true, but if deleting while loading a Song due to invalid data, we don't
	                             // want this, and it'd cause an error.
) {

	removeOutputFromMainList(output, stopAnyAuditioningFirst);

	output->prepareForHibernationOrDeletion();
	deleteOutput(output);
}

// Returns index, or -1 if error
int32_t Song::removeOutputFromMainList(
    Output* output,
    bool stopAnyAuditioningFirst // Usually true, but if deleting while loading a Song due to invalid data, we don't
	                             // want this, and it'd cause an error.
) {
	bool wasSoloing = output->soloingInArrangementMode;
	bool seenAnyOtherSoloing = false;

	// Remove the Output from the main list
	Output** prevPointer;
	int32_t outputIndex = 0;
	for (prevPointer = live.media.first_output.link(); *prevPointer != output; prevPointer = &(*prevPointer)->next) {
		if (*prevPointer == nullptr) {
			return -1; // Shouldn't be necessary, but better to safeguard
		}

		if ((*prevPointer)->soloingInArrangementMode) {
			seenAnyOtherSoloing = true;
		}
		outputIndex++;
	}

	const std::optional<deluge::project::TrackId> track =
	    output->id() ? std::optional{deluge::project::TrackId{*output->id()}} : std::nullopt;
	if (readingFromFile_ || !track || project.topology.track(*track) == nullptr) {
		// The read's own list (its records are seeded at its end), or an output no track names
		releaseFromList(*output, stopAnyAuditioningFirst);
		{
			AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
			noteOutputListEdit(this);
			*prevPointer = output->next;
		}
		deluge::model::note_list_built(*this);
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
	else {
		// Its track goes: the list follows, and the output it lets go of is the caller's. A kit's rows are its own
		// first, read from the track it leaves.
		deluge::model::RecordOperation operation{*this};
		releaseFromList(*output, stopAnyAuditioningFirst);
		{
			const deluge::project::DefaultWriteScope record_scope{
			    deluge::project::LaneWrite::Load}; // the track the list follows; the step that removes it holds it
			project.topology.remove_track(*track, deluge::edits::sink<deluge::project::TrackRecords>(project),
			                              deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
		}
		deluge::model::reconcile_tracks(*this);
		(void)live.parked.unpark(*this, *output);
		// The walk below goes on from the place the output left
		prevPointer = live.media.first_output.link();
		for (int32_t i = 0; i < outputIndex && *prevPointer != nullptr; ++i) {
			prevPointer = &(*prevPointer)->next;
		}
	}

	scrollArrangementAfterTrackLeft(outputIndex);

	// If the removed Output was soloing, and we haven't yet seen any other soloing Outputs, we'd better check out
	// the rest
	if (wasSoloing && !seenAnyOtherSoloing) {
		anyOutputsSoloingInArrangement = false;
		for (; *prevPointer; prevPointer = &(*prevPointer)->next) {
			if ((*prevPointer)->soloingInArrangementMode) {
				anyOutputsSoloingInArrangement = true;
				goto allDone;
			}
		}
	}

allDone:
	return outputIndex;
}

void Song::scrollArrangementAfterTrackLeft(int32_t outputIndex) {
	int32_t bottomYDisplay = -persistentView.arrangementYScroll;
	int32_t topYDisplay = bottomYDisplay + getNumOutputs();

	bottomYDisplay = std::max(0_i32, bottomYDisplay);
	topYDisplay = std::min(kDisplayHeight - 1, topYDisplay);

	const int32_t yDisplay = outputIndex - persistentView.arrangementYScroll;

	if (yDisplay - bottomYDisplay < topYDisplay - yDisplay) {
		persistentView.arrangementYScroll--;
	}
}

// Hibernates or deletes old one.
// Any audio routine calls that happen during the course of this function won't have access to either the old or new
// Instrument, because neither will be in the master list when they happen
void Song::moveOutput(Output* output, int32_t direction) {
	deluge::model::RecordOperation operation{*this}; // the render reads the new order when the move ends
	deluge::project::Topology& topology = project.topology;
	if (!readingFromFile_ && output->id()) {
		const deluge::project::TrackId id{*output->id()};
		const auto tracks = topology.tracks();
		const auto at = std::ranges::find(tracks, id, &deluge::project::Track::id);
		if (at != tracks.end()) {
			const auto place = std::distance(tracks.begin(), at) + (direction >= 0 ? 1 : -1);
			{
				const deluge::project::DefaultWriteScope record_scope{
				    deluge::project::LaneWrite::Load}; // the order the list follows; the step that moves it holds it
				topology.move_track(id, static_cast<std::size_t>(std::max<std::ptrdiff_t>(place, 0)),
				                    deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
			}
			deluge::model::reconcile_tracks(*this);
			return;
		}
	}
	if (direction >= 0) {
		Output** prevPointer = live.media.first_output.link();
		while (*prevPointer != output) {
			prevPointer = &((*prevPointer)->next);
		}
		Output* higher = output->next;
		AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
		noteOutputListEdit(this);
		*prevPointer = higher;
		output->next = higher->next;
		higher->next = output;
	}
	else {
		Output** prevPointer = live.media.first_output.link();
		while ((*prevPointer)->next != output) {
			prevPointer = &((*prevPointer)->next);
		}
		Output* lower = (*prevPointer);
		AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
		noteOutputListEdit(this);
		*prevPointer = output;
		lower->next = output->next;
		output->next = lower;
	}
	deluge::model::note_list_built(*this); // the read's own order, or an output no track names
}

void Song::releaseFromList(Output& output, bool stopAuditioning) {
	live.track_list.released.push_back(&output); // the reconciler lets go of it no second time
	if (stopAuditioning) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		output.stopAnyAuditioning(setupModelStackWithSong(modelStackMemory, this));
	}
	// A kit off the list holds its rows itself
	if (output.type == OutputType::KIT) {
		deluge::model::release_kit_rows(*this, *static_cast<Kit*>(&output));
	}
	// An audio track off the list monitors nothing: the track it records from renders itself
	if (output.type == OutputType::AUDIO) {
		static_cast<AudioOutput&>(output).letGoOfSource();
	}
}

void Song::setupWokenOutput(Output& output) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	output.setupWithoutActiveClip(setupModelStackWithSong(modelStackMemory, this));
	if (output.type == OutputType::AUDIO) {
		static_cast<AudioOutput&>(output).takeUpSource(*this);
	}
	if (this == currentSong) {
		output.resyncLFOs(); // synced LFOs roll even with no active clip
	}
}

void Song::followReplacement(Output& old, Output& replacement, int32_t place) {
	if (readingFromFile_ || place < 0 || !replacement.id()) {
		return; // the read's records are seeded from its list at its end
	}
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the tracks the list follows; the step that replaces holds them
	deluge::project::Topology& topology = project.topology;
	const deluge::project::TrackId id{*replacement.id()};
	if (old.id() && old.id() != replacement.id()) {
		topology.remove_track(deluge::project::TrackId{*old.id()},
		                      deluge::edits::sink<deluge::project::TrackRecords>(project),
		                      deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
	}
	if (const deluge::project::Track* made = topology.track(id); made != nullptr) {
		// Made by the instances' swap, with no device yet: it takes the replacement's, in the step that replaces
		if (deluge::project::Device device = deluge::bridge::track_of(replacement).device; made->device != device) {
			if (auto written = topology.write_track(id, deluge::edits::sink<deluge::project::TrackRecords>(project))) {
				(*written)->device = std::move(device);
			}
		}
		topology.move_track(id, static_cast<std::size_t>(place),
		                    deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
	}
	else {
		(void)topology.add_track(deluge::bridge::track_of(replacement), static_cast<std::size_t>(place),
		                         deluge::edits::sink<deluge::project::TrackRecords>(project),
		                         deluge::edits::sink<deluge::project::TrackOrderRecord>(project));
	}
}

void Song::replaceInstrument(Instrument* oldOutput, Instrument* newOutput, bool keepNoteRowsWithMIDIInput,
                             ReplacedOutput replaced) {
	// The list held as this splices it: the records follow below, before the list's reconcile when the hold ends
	deluge::model::TrackListHold hold{*this};
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // an instrument taking another's place adopts its records
	// One structural change: no refresh runs while the old output is off the list and still holds the instances
	deluge::modulation::LaneOperation operation;
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput == newOutput) {
			// NOTIFY-DEFERRED: the fail on the next line never returns to the UI tick, so a
			// queued cancel would never drain.
			deluge::base::notify::notice_cancel_popup();
			deluge::contract::fail("i009"_f);
		}
	}

	// We don't detach the Instrument's activeClip here anymore. This happens in InstrumentClip::changeInstrument(),
	// called below. If we changed it here, near-future calls to the audio routine could cause new voices to be
	// sounded, with no later unassignment.

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	oldOutput->stopAnyAuditioning(modelStack);
	// A kit off the list holds its rows itself
	if (oldOutput->type == OutputType::KIT) {
		deluge::model::release_kit_rows(*this, *static_cast<Kit*>(oldOutput));
	}

	// Remove the oldInstrument from the list of Instruments
	const int32_t place = hold.take_out(*oldOutput);

	Clip* favourClipForCloningParamManager = nullptr;

	// The song's table follows each binding the runtime hands over below, and the records list the replacing instrument
	// in the old one's place: both name it by the id it joins the model with, so it has that id from here on.
	const bool tableFollows = !readingFromFile_ && oldOutput->id().has_value();
	if (!readingFromFile_) {
		claimOutputId(*newOutput);
	}
	const std::vector<uint32_t> oldRows = deluge::bridge::rowIdsOf(oldOutput);
	// The kit replaced takes its hibernated drums with it (nothing can re-add its rows), and holds its rows itself
	if (oldOutput->type == OutputType::KIT) {
		live.drum_hibernation.let_go_kit(*this, *static_cast<Kit*>(oldOutput));
	}
	// A kit put on a track (its id one another kit held) brings its own rows: the records take them from it
	if (newOutput->type == OutputType::KIT && newOutput->id()) {
		deluge::model::forget_kit_rows(*this, deluge::project::TrackId{*newOutput->id()});
	}

	// Migrate input MIDI channel / device. Putting this up here before any calls to changeInstrument() is good,
	// because then if a default velocity is set, for the MIDIDevice, that gets grabbed by the Clip's ParamManager
	// during that call.
	((Instrument*)newOutput)->midiInput = ((Instrument*)oldOutput)->midiInput;
	((Instrument*)oldOutput)->midiInput.clear();
	// A synth or kit replaced by a preset of its own type hands its learned knobs to the preset, which drops its own
	// (a kit's are its affect-entire knobs): a knob learned to the clip's params keeps controlling the same params
	// through the preset change. One with none leaves the preset's own.
	std::optional<deluge::model::EffectsOwner> handedOverFrom;
	if (newOutput->type == oldOutput->type
	    && (newOutput->type == OutputType::SYNTH || newOutput->type == OutputType::KIT)) {
		const std::optional<deluge::model::EffectsOwner> old =
		    deluge::model::effects_owner_of(deluge::model::owner_of(*oldOutput));
		if (old && deluge::bridge::handsOverKnobs(*this, *oldOutput)) {
			const deluge::model::EffectsOwner incoming =
			    *deluge::model::effects_owner_of(deluge::model::owner_of(*newOutput));
			// Knobs the table does not hold yet (this song's own read) move here; the table's move below.
			incoming.knobs->loaded = std::move(old->knobs->loaded);
			old->knobs->loaded.clear();
			handedOverFrom = old;
		}
	}

	if (tableFollows) {
		deluge::bridge::handOverInstrument(*this, *oldOutput->id(), *newOutput->id(), handedOverFrom.has_value());
	}
	if (handedOverFrom && handedOverFrom->sound != nullptr) { // a kit's presets have no knob-less params to zero
		handedOverFrom->sound->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(this);
	}
	// A kit's rows give their commands up to the clips' rows, and a new kit's rows take them: the table as it was names
	// their devices. The handover above leaves every row's entry as it was.
	std::optional<deluge::bridge::RowCommandMoves> rowMoves;
	if (tableFollows && (oldOutput->type == OutputType::KIT || newOutput->type == OutputType::KIT)) {
		rowMoves.emplace(*this);
	}

	arrangementClipsMayLackInstances = true;

	// Tell all the Clips to change their Instrument.
	// For each Clip in session and arranger for specific Output...
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: Should use AllClips, but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != oldOutput) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *oldOutput)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (oldOutput->type != OutputType::AUDIO) {
			InstrumentClip* instrumentClip = (InstrumentClip*)clip;

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			Error error = instrumentClip->changeInstrument(
			    modelStackWithTimelineCounter, newOutput, nullptr, InstrumentRemoval::NONE,
			    (InstrumentClip*)favourClipForCloningParamManager, keepNoteRowsWithMIDIInput,
			    true); // TODO: deal with errors!
		}

		// If this is the first Clip we dealt with, tell all the rest of the Clips to just clone it from this one
		// (if there isn't already a ParamManager backed up in memory for them)
		if (!favourClipForCloningParamManager) {
			favourClipForCloningParamManager = clip;
		}
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *oldOutput).size();
		goto traverseClips;
	}

	// The old kit's rows gave their commands up to the clips' rows.
	if (rowMoves && oldOutput->type == OutputType::KIT) {
		deluge::bridge::recordMovedDrumCommands(*static_cast<Kit*>(oldOutput), rowMoves->before(), {}, *this);
	}

	// Migrate all the instances from oldInstrument to newInstrument
	{
		deluge::edits::Context ctx{*this, project};
		deluge::edits::writes::swap(ctx, *newOutput, *oldOutput);
	}

	arrangementClipsMayLackInstances = false;

	// The track's own state (its colour, arranger flags, Track Link, default velocity) goes with the track: taken from
	// the old instrument's record while it has one, given to the new one's once it has its own
	const deluge::model::TrackState trackState = deluge::model::take_track_state(*this, *oldOutput);
	oldOutput->seedDocOutputIdentity(); // the name and knob mode are the instrument's: its record follows them
	retargetRecordingFromReferences(oldOutput, newOutput);

	// Properly do away with the oldInstrument: a step holding the replace keeps it in the pool
	if (replaced == ReplacedOutput::HandedIn && !readingFromFile_) {
		live.parked.hand_in(*oldOutput);
	}
	else {
		deleteOrAddToHibernationListOutput(oldOutput);
	}

	// Put the newInstrument into the master list, and its track in the records in the old one's place
	hold.put_in(*newOutput, place);
	followReplacement(*oldOutput, *newOutput, place);
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	// The replacing instrument joins the model as an added one does.
	if (!readingFromFile_) {
		adoptOutput(newOutput);
	}
	deluge::model::give_track_state(*this, *newOutput, trackState);
	newOutput->seedDocOutputIdentity();
	if (tableFollows) {
		// A hibernating instrument woken here was bound already: what it brings the table lacks goes in all the same.
		deluge::bridge::recordArrivingOutput(*newOutput, *this);
		if (rowMoves && newOutput->type == OutputType::KIT) { // its rows took the clips' rows' commands
			deluge::bridge::recordMovedDrumCommands(*static_cast<Kit*>(newOutput), rowMoves->before(), oldRows, *this);
		}
		rowMoves.reset(); // the writes the render held meanwhile land
		deluge::bridge::projectOutputMappings(*this, *newOutput->id());
	}
}

// NOTE: for Instruments not currently in any list
void Song::deleteOrAddToHibernationListOutput(Output* output) {
	// If un-edited (which will include all CV Instruments, and any MIDI without mod knob assignments)
	if (output->type == OutputType::AUDIO || output->type == OutputType::CV || !((Instrument*)output)->editedByUser) {
		output->prepareForHibernationOrDeletion();
		deleteOutput(output);
	}

	// Otherwise, hibernate it
	else {
		// Hibernated instruments stay allocated but leave the active output list, so audio tracks must stop targeting
		// them (they'd be saved as the wrong track).
		clearRecordingFromReferencesTo(output);
		addInstrumentToHibernationList((Instrument*)output);
	}
}

// NOTE: for Instruments currently in the main list
void Song::deleteOrHibernateOutput(Output* output) {
	// If edited (which won't include any CV Instruments), just hibernate it. Only allowed for audio Instruments
	if (output->type != OutputType::CV && output->type != OutputType::AUDIO) {
		Instrument* instrument = (Instrument*)output;
		if (!instrument->editedByUser) {
			goto deleteIt;
		}

		moveInstrumentToHibernationList(instrument);
	}

	// Otherwise, we can delete it
	else {
deleteIt:
		deleteOutputThatIsInMainList(output);
	}
}

// Call before an Output is destructed. Output only remembers the one AudioOutput that monitors it, but any number of
// AudioOutputs can be recording from it (a cloned overdub copies the pointer without taking over the monitoring), and
// each of those would be left pointing at freed memory.
void Song::clearRecordingFromReferencesTo(Output* output) {
	for (Output* other = live.media.first_output; other; other = other->next) {
		if (other != output && other->getOutputRecordingFrom() == output) {
			other->clearRecordingFrom();
		}
	}
}

// When an output is replaced (preset change, output type change), every track recording from it follows to the new one,
// not just the one monitoring it. Otherwise the rest are left on an output that's about to be deleted or hibernated.
void Song::retargetRecordingFromReferences(Output* oldOutput, Output* newOutput) {
	for (Output* other = live.media.first_output; other; other = other->next) {
		if (other != oldOutput && other->type == OutputType::AUDIO && other->getOutputRecordingFrom() == oldOutput) {
			static_cast<AudioOutput*>(other)->setOutputRecordingFrom(newOutput);
		}
	}
}

void Song::deleteOutput(Output* output) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow an output leaving the song
	clearRecordingFromReferencesTo(output);
	if (output->type == OutputType::KIT) {
		live.drum_hibernation.let_go_kit(*this, *static_cast<Kit*>(output)); // nothing can re-add its rows
		deluge::model::release_kit_rows(*this, *static_cast<Kit*>(output));  // it outlives its song's records
	}
	for (int y = 0; y < 8; y++) {
		auto& m = project.arrangement.session_macros[y];
		if (m.kind == SessionMacroKind::OUTPUT_CYCLE && m.output_id.has_value() && m.output_id == output->id()) {
			m.kind = SessionMacroKind::NO_MACRO;
		}
	}

	output->deleteBackedUpParamManagers(this);

	// The destructor runs later (retire, below: no earlier than two render blocks from now), so undo here what it would
	// otherwise undo late on other objects: detach a sample recorder, give up a monitoring claim on the output this one
	// records from, and clear the pointer of an output recording this one. Each of those objects can be freed in the
	// meantime (a song swap destroys every output at once), and ~Output/~AudioOutput would then write into freed
	// memory.
	output->removeRecorder();
	output->clearRecordingFrom();
	if (Output* recordingThis = output->getOutputRecordingThis()) {
		recordingThis->clearRecordingFrom();
	}
	// The DOM record goes now too: by the time ~Output runs, currentSong may be another song whose output ids collide.
	if (output->doc() != nullptr) {
		removeDocOutput(output);
		output->unbindModel();
	}

	AudioEngine::retire(output);
}

void Song::moveInstrumentToHibernationList(Instrument* instrument) {

	// Hibernated instruments stay allocated but leave the active output list, so audio tracks must stop targeting them.
	clearRecordingFromReferencesTo(instrument);

	removeOutputFromMainList(instrument);

	if (instrument->type == OutputType::MIDI_OUT) {
		live.parked.keep_spare_midi(*static_cast<MIDIInstrument*>(instrument));
	}
	else {
		addInstrumentToHibernationList(instrument);
	}
}

void Song::addInstrumentToHibernationList(Instrument* instrument) {
	live.parked.park(*this, *instrument);
}

void Song::removeInstrumentFromHibernationList(Instrument* instrument) {
	(void)live.parked.unpark(*this, *instrument);
}

void Song::deleteOrHibernateOutputIfNoClips(Output* output) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	output->pickAnActiveClipIfPossible(modelStack, true, PgmChangeSend::ONCE, false);

	// If no other Clips have this Output...
	if (!output->getActiveClip()) {
		deleteOrHibernateOutput(output);
	}
}

void Song::deleteHibernatingInstrumentWithSlot(OutputType outputType, char const* name) {
	live.parked.let_go_named(*this, outputType, name);
}

void Song::markAllInstrumentsAsEdited() {
	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			continue;
		}

		Instrument* instrument = (Instrument*)output;
		bool shouldMoveToEmptySlot = false; // Deprecated. See newer branch.
		instrument->beenEdited(shouldMoveToEmptySlot);
	}
}

// The audio track named @p name, if any (letter case not counting): a rename to another audio track's name is
// refused
AudioOutput* Song::getAudioOutputFromName(std::string_view name) {
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->type == OutputType::AUDIO) {
			if (deluge::base::text::caseless_equal(thisOutput->name.c_str(), name)) {
				return (AudioOutput*)thisOutput;
			}
		}
	}
	return nullptr;
}

// You can put name as NULL if it's MIDI or CV
Instrument* Song::getInstrumentFromPresetSlot(OutputType outputType, int32_t channel, int32_t channelSuffix,
                                              char const* name, char const* dirPath, bool searchHibernating,
                                              bool searchNonHibernating) {

	if (searchNonHibernating) {
		for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
			bool match = thisOutput->matchesPreset(outputType, channel, channelSuffix, name, dirPath);
			if (match) {
				return (Instrument*)thisOutput;
			}
		}
	}

	if (searchHibernating) {
		for (Output* thisOutput : live.parked.wakeable()) {
			bool match = thisOutput->matchesPreset(outputType, channel, channelSuffix, name, dirPath);
			if (match) {
				return (Instrument*)thisOutput;
			}
		}
	}

	return nullptr;
}

int32_t Song::getOutputIndex(Output* output) {
	int32_t count = 0;
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput == output) {
			return count;
		}
		count++;
	}

	return 0; // fail
}

Output* Song::getOutputFromIndex(int32_t index) {
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (!index) {
			return thisOutput;
		}
		index--;
	}

	return live.media.first_output; // fail
}

void Song::syncSerialIdCountersFromLoaded() {
	const auto advancePast = [](uint32_t& counter, std::optional<uint32_t> id) {
		if (id.has_value() && *id >= counter) {
			counter = *id + 1;
		}
	};
	for (Output* output = live.media.first_output; output != nullptr; output = output->next) {
		advancePast(outputIdCounter_, output->id());
	}
	for (Clip* clip : live.clips.session_clips) {
		project.topology.note_clip_id(deluge::project::ClipId{clip->id()});
	}
	for (Clip* clip : live.clips.arrangement_only_clips) {
		project.topology.note_clip_id(deluge::project::ClipId{clip->id()});
	}
	for (Output* output = live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::KIT) {
			for (Drum* drum : ((Kit*)output)->drums()) {
				advancePast(drumIdCounter_, drum->id());
			}
		}
	}
}

Clip* Song::clipForId(uint32_t id) {
	for (Clip* clip : live.clips.session_clips) {
		if (clip->id() == id) {
			return clip;
		}
	}
	for (Clip* clip : live.clips.arrangement_only_clips) {
		if (clip->id() == id) {
			return clip;
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		if (clip->id() == id) {
			return clip; // a take the render made since the last commit
		}
	}
	return nullptr;
}

Output* Song::outputForId(uint32_t id) {
	for (Output* output = live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == id) {
			return output;
		}
	}
	return nullptr;
}

Drum* Song::drumForId(uint32_t id) {
	for (Output* output = live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		for (Drum* drum : ((Kit*)output)->drums()) {
			if (drum->id() == id) {
				return drum;
			}
		}
	}
	return nullptr;
}

int32_t Song::getNumOutputs() {
	int32_t count = 0;
	for (Output* output = live.media.first_output; output; output = output->next) {
		count++;
	}
	return count;
}

void Song::reassessWhetherAnyOutputsSoloingInArrangement() {
	anyOutputsSoloingInArrangement = false;
	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->soloingInArrangementMode) {
			anyOutputsSoloingInArrangement = true;
			return;
		}
	}
}

bool Song::getAnyOutputsSoloingInArrangement() {
	return anyOutputsSoloingInArrangement;
}

void Song::setupPatchingForAllParamManagers() {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(instrumentClip);

		((Instrument*)instrumentClip->output)->setupPatching(modelStackWithTimelineCounter);
	}
}

void Song::deleteBackedUpParamManagersForClip(Clip* clip) {
	deluge::bridge::clip_destroyed(*this, *clip); // each owner's lanes for it become the owner's clipless lanes
}

// TODO: should we also check whether any arranger clips active and playing in session mode? For next function
// too...
bool Song::doesOutputHaveActiveClipInSession(Output* output) {

	for (Clip* clip : AllClips::inSession(this)) {
		if (isClipActive(clip) && clip->output == output) {
			return true;
		}
	}

	return false;
}

// This is for non-audio Instruments only, so no name is relevant
bool Song::doesNonAudioSlotHaveActiveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot) {

	// For each Clip in session
	for (Clip* clip : AllClips::inSession(this)) {

		if (isClipActive(clip) && clip->type == ClipType::INSTRUMENT) {

			Instrument* instrument = (Instrument*)clip->output;

			if (instrument->type == outputType && ((NonAudioInstrument*)instrument)->getChannel() == slot
			    && (outputType == OutputType::CV || ((MIDIInstrument*)instrument)->channelSuffix == subSlot)) {
				return true;
			}
		}
	}

	return false;
}

// This is for non-audio Instruments only, so no name is relevant
bool Song::doesNonAudioSlotHaveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot,
                                             const Output* ignoring) {

	// For each Clip in session
	for (Clip* clip : AllClips::inSession(this)) {

		if (clip->type == ClipType::INSTRUMENT && clip->output != ignoring) {

			Instrument* instrument = (Instrument*)clip->output;

			if (instrument->type == outputType && ((NonAudioInstrument*)instrument)->getChannel() == slot
			    && (outputType == OutputType::CV || ((MIDIInstrument*)instrument)->channelSuffix == subSlot)) {
				return true;
			}
		}
	}

	return false;
}

bool Song::doesOutputHaveAnyClips(Output* output) {
	// Check arranger ones first via arrangement instances
	// TODO: why is this better than arrangerOnlyClips? Is this just a performance
	// consideration?
	for (const deluge::model::InstanceView instance : deluge::model::instances_of(*this, *output)) {
		if (instance.clip) {
			return true;
		}
	}

	// Then session ones
	for (Clip* clip : AllClips::inSession(this)) {
		if (clip->output == output) {
			return true;
		}
	}

	return false;
}

void Song::restoreClipStatesBeforeArrangementPlay() {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		clip->activeIfNoSolo = clip->wasActiveBefore;
		clip->soloingInSessionMode = false;
	}

	anyClipsSoloing = false;

	// Do not set the Instruments' activeClips. We want them to stay as they were when the song ended
}

// Returns 0 if they're all full
int32_t Song::getLowestSectionWithNoSessionClipForOutput(Output* output) {
	bool* sectionRepresented = (bool*)shortStringBuffer;
	memset(sectionRepresented, 0, kMaxNumSections);

	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];
		if (clip->output == output && clip->section() < kMaxNumSections) {
			sectionRepresented[clip->section()] = true;
		}
	}

	for (int32_t s = 0; s < kMaxNumSections; s++) {
		if (!sectionRepresented[s]) {
			return s;
		}
	}

	return 0;
}

void Song::assertActiveness(ModelStackWithTimelineCounter* modelStack, int32_t endInstanceAtTime) {

	Clip* theActiveClip = (Clip*)modelStack->getTimelineCounter();

	bool anyClipStoppedSoloing = false;

	Output* output = theActiveClip->output;

	// Stop any Clips with same Output
	// For each Clip in session and arranger for specific Output
	int32_t numElements = std::ssize(live.clips.session_clips);
	bool doingArrangementClips = false;
	// TODO: Should use AllClips(), but less obvious so later.
traverseClips:
	for (int32_t c = 0; c < numElements; c++) {
		Clip* clip;
		if (!doingArrangementClips) {
			clip = live.clips.session_clips[c];
			if (clip->output != output) {
				continue;
			}
		}
		else {
			const deluge::model::InstanceView arranged = deluge::model::instances_of(*this, *output)[c];
			const deluge::model::InstanceView* clipInstance = &arranged;
			if (!clipInstance->clip) {
				continue;
			}
			if (!clipInstance->clip->isArrangementOnlyClip()) {
				continue;
			}
			clip = clipInstance->clip;
		}

		if (clip != theActiveClip && isClipActive(clip)) {

			if (playbackHandler.isEitherClockActive() && currentSong == this) {
				clip->expectNoFurtherTicks(this, true);
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT && endInstanceAtTime != -1) {
					clip->getClipToRecordTo()->endInstance(endInstanceAtTime);
				}
			}

			if (clip->soloingInSessionMode) {
				clip->soloingInSessionMode = false;
				anyClipStoppedSoloing = true;
			}
			else {
				clip->activeIfNoSolo = false;
			}
		}
	}
	if (!doingArrangementClips) {
		doingArrangementClips = true;
		numElements = deluge::model::instances_of(*this, *output).size();
		goto traverseClips;
	}

	if (anyClipStoppedSoloing) {
		reassessWhetherAnyClipsSoloing();
	}
	output->setActiveClip(modelStack);
}

bool Song::isClipActive(Clip const* clip) const {
	return clip->soloingInSessionMode || (clip->activeIfNoSolo && !getAnyClipsSoloing());
}

void Song::sendAllMIDIPGMs() {
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->sendMIDIPGM();
	}
}

// This is only called right after Song loaded, so we can assume all Instruments have a NULL activeClip
// It's not possible for this to stop there from being more than zero soloing Clips
void Song::sortOutWhichClipsAreActiveWithoutSendingPGMs(ModelStack* modelStack,
                                                        int32_t playbackWillStartInArrangerAtPos) {

	// If beginning playback in arranger, that's where we figure out which Clips are active - on their Outputs, and
	// generally
	if (playbackWillStartInArrangerAtPos != -1) {
		anyClipsSoloing = false;

		// We still want as many Outputs as possible to have activeClips, even if those Clips are not "active".
		// First, try arranger-only Clips.
		for (Output* output = live.media.first_output; output; output = output->next) {

			// Don't do any additional searching of session Clips, cos it'd be really inefficient searching all
			// session Clips for each Output
			output->pickAnActiveClipForArrangementPos(modelStack, playbackWillStartInArrangerAtPos,
			                                          PgmChangeSend::NEVER);
		}
	}

	// If not about to start playback in arranger, we give the active session Clips first dibs on being active on
	// their Output
	else {

		for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
			Clip* clip = live.clips.session_clips[c];

			// If Clip is supposedly active...
			if (isClipActive(clip)) {

				// If the Instrument already had a Clip, we gotta be inactive...
				if (clip->output->getActiveClip()) {
					if (getAnyClipsSoloing()) {
						clip->soloingInSessionMode = false;
					}
					else {
						clip->activeIfNoSolo = false;
					}
				}

				// Otherwise, it's ours
				else {
					clip->output->setActiveClip(modelStack->addTimelineCounter(clip), PgmChangeSend::NEVER);
				}
			}
		}

		// We still want as many Outputs as possible to have activeClips, even if those Clips are not "active".
		// First, try arranger-only Clips
		for (Output* output = live.media.first_output; output; output = output->next) {

			// Don't do any additional searching of session Clips, cos it'd be really inefficient searching all
			// session Clips for each Instrument
			output->pickAnActiveClipIfPossible(modelStack, false, PgmChangeSend::NEVER, false);
		}
	}

	// And finally, go through session Clips again, giving any more to Instruments that can be given
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		// And if beginning arranger playback, some additional setting up to do at the same time
		if (playbackWillStartInArrangerAtPos != -1) {
			clip->wasActiveBefore = clip->activeIfNoSolo;
			clip->soloingInSessionMode = false;
			if (!clip->output->getActiveClip()) {
				clip->activeIfNoSolo = false;
			}
		}

		if (!clip->output->getActiveClip()) {
			clip->output->setActiveClip(modelStack->addTimelineCounter(clip), PgmChangeSend::NEVER);
		}
	}

	// Now, we want to ensure (in case of bad song file data) that any Output that doesn't have an activeClip (aka
	// doesn't have ANY Clip) definitely does have a backedUpParamManager. Only for audio Instruments
	for (Output* output = live.media.first_output; output;) {

		Output* nextOutput = output->next;

		// Also while we're at it, for SoundInstruments (Synths), get them to grab a copy of the arp settings
		if (output->getActiveClip()) {
			if (output->type == OutputType::SYNTH) {
				((SoundInstrument*)output)
				    ->defaultArpSettings.cloneFrom(&((InstrumentClip*)output->getActiveClip())->arpSettings);
			}
			else if (output->type == OutputType::KIT) {
				((Kit*)output)->defaultArpSettings.cloneFrom(&((InstrumentClip*)output->getActiveClip())->arpSettings);
			}
		}

		// Ok, back to the main task - if there's no activeClip...
		else {
			if (output->type == OutputType::SYNTH || output->type == OutputType::KIT) {
				if (!deluge::bridge::held_params(*output, nullptr)) {
#if ALPHA_OR_BETA_VERSION
					deluge::base::notify::notice("E044");
#endif
					deleteOutputThatIsInMainList(output,
					                             false); // Do *not* try to stop any auditioning first. There is
					                                     // none, and doing so would/did cause an E170.
					goto getOut;
				}
			}

			output->setupWithoutActiveClip(modelStack);
			deluge::bridge::projectCliplessBendRanges(*output);
		}

#if ALPHA_OR_BETA_VERSION
		// For Kits, ensure that every audio Drum has a ParamManager somewhere
		if (output->type == OutputType::KIT) {
			Kit* kit = (Kit*)output;
			for (Drum* thisDrum : kit->drums()) {
				if (thisDrum->type == DrumType::SOUND) {
					SoundDrum* soundDrum = (SoundDrum*)thisDrum;
					if (!deluge::bridge::held_params(soundDrum,
					                                 NULL)) { // If no backedUpParamManager...
						// If no ParamManager with a NoteRow somewhere...
						deluge::contract::check(findParamManagerForDrum(kit, soundDrum), "E102"_f);
					}
				}
			}
		}
#endif

getOut:
		output = nextOutput;
	}
}

// Can assume that no soloing when this is called, i.e. any Clips in here which say they're active actually are
void Song::deactivateAnyArrangementOnlyClips() {
	const auto deactivate = [&](Clip* clip) {
		if (clip->activeIfNoSolo) {
			clip->expectNoFurtherTicks(this);
			clip->activeIfNoSolo = false;
		}
	};
	for (Clip* clip : AllClips::inArrangementOnly(this)) {
		deactivate(clip);
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		deactivate(clip); // a take the render made since the last commit
	}
}

Clip* Song::getLongestClip(bool includeInactive, bool includeArrangementOnly) {
	Clip* longestClip = nullptr;

	// TODO: What about "includeArrangementOnly" ??? It was unused before the loop got changed
	// to use AllClips::everywhere(this), but uh-huh.

	// For each Clip in session and arranger
	for (Clip* clip : AllClips::everywhere(this)) {

		if (includeInactive || isClipActive(clip)) {
			if (!longestClip || clip->loopLength() > longestClip->loopLength()) {
				longestClip = clip;
			}
		}
	}

	return longestClip;
}

// If no such Clip exists, removes the multiple-or-factor criteria
// Includes arrangement-only Clips, which might still be playing
Clip* Song::getLongestActiveClipWithMultipleOrFactorLength(int32_t targetLength, bool revertToAnyActiveClipIfNone,
                                                           Clip* excludeClip) {
	Clip* foundClip = nullptr;
	bool foundClipIsFitting = false;
	int32_t foundClipLength;

	// For each Clip in session and arranger
	for (Clip* clip : AllClips::everywhere(this)) {

		if (clip != excludeClip && isClipActive(clip) && clip->launchStyle() != LaunchStyle::FILL) {
			int32_t clipLength = clip->loopLength();
			if (clipLength == targetLength
			    || (clipLength > targetLength && ((uint32_t)clipLength % (uint32_t)targetLength) == 0)
			    || (targetLength > clipLength && ((uint32_t)targetLength % (uint32_t)clipLength) == 0)) {
				if (!foundClipIsFitting || !foundClip || clipLength > foundClipLength) {
					foundClip = clip;
					foundClipIsFitting = true;
					foundClipLength = clipLength;
				}
			}
			else {
				if (revertToAnyActiveClipIfNone && !foundClipIsFitting) {
					foundClip = clip;
				}
			}
		}
	}

	return foundClip;
}

bool Song::isOutputActiveInArrangement(Output* output) {
	return (output->soloingInArrangementMode
	        || (!getAnyOutputsSoloingInArrangement() && !output->mutedInArrangementMode));
}

MIDIInstrument* Song::grabHibernatingMIDIInstrument(int32_t channel, int32_t channelSuffix) {
	return live.parked.take_spare_midi(channel, channelSuffix);
}

void Song::stopAllMIDIAndGateNotesPlaying() {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (InstrumentClip* instrumentClip : InstrumentClips::everywhere(this)) {
		if (isClipActive(instrumentClip) && instrumentClip->output->type != OutputType::SYNTH) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(instrumentClip);
			instrumentClip->stopAllNotesPlaying(modelStackWithTimelineCounter);
		}
	}
}

void Song::stopAllAuditioning() {
	deluge::playback::noteInteractionOwnedWrite(deluge::playback::InteractionOwned::Auditioning);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	for (Output* output = live.media.first_output; output; output = output->next) {
		output->stopAnyAuditioning(modelStack);
	}
}

void Song::ensureAllInstrumentsHaveAClipOrBackedUpParamManager(char const* errorMessageNormal,
                                                               char const* errorMessageHibernating) {

#if ALPHA_OR_BETA_VERSION

	// Non-hibernating Instruments
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput->type != OutputType::SYNTH && thisOutput->type != OutputType::KIT) {
			continue;
		}

		// If has Clip, that's fine
		if (getClipWithOutput(thisOutput)) {}

		else {
			deluge::contract::check(deluge::bridge::has_params(*this, thisOutput), "{}"_f, errorMessageNormal);
		}
	}

	// And hibernating Instruments
	for (Output* parkedOutput : live.parked.parked()) {
		if (parkedOutput->type != OutputType::SYNTH && parkedOutput->type != OutputType::KIT) {
			continue; // the pool parks audio tracks too
		}
		auto* thisInstrument = static_cast<Instrument*>(parkedOutput);

		// If has Clip, it shouldn't!
		if (getClipWithOutput(thisInstrument)) {
			// gtridr got, V4.0.0-beta2. Before I fixed memory corruption issues, so hopefully could just be that.
			deluge::contract::fail("E056"_f);
		}

		else {
			deluge::contract::check(deluge::bridge::has_params(*this, static_cast<Output*>(thisInstrument)), "{}"_f,
			                        errorMessageHibernating);
		}
	}
#endif
}

Error Song::placeFirstInstancesOfActiveClips(int32_t pos) {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (isClipActive(clip)) {
			if (!deluge::channel::begin_take_instance(*clip->output, *clip, pos, clip->loopLength())) {
				// No take starts: the instances placed so far stay, their removal in the take's step
				deluge::channel::finish_take(*this);
				return Error::INSUFFICIENT_RAM;
			}
		}
	}
	// The take's first instances into the store now: the interaction tier reads them from here on
	deluge::channel::commit_instance_copies(*this);
	return Error::NONE;
}

// Normally we leave detachClipsToo as false, becuase we need to keep them attached because
// resumeClipsClonedForArrangementRecording() is about to be called, and needs them attached, and will detach them
// itself
void Song::endInstancesOfActiveClips(int32_t pos, bool detachClipsToo) {
	endInstancesOfActiveClipsRendered(pos, detachClipsToo);
	// Into the store now, where the interaction tier reads it next, and the take's undo recorded
	if (!deluge::memory::onRenderTier()) {
		deluge::channel::finish_take(*this);
	}
}

void Song::endInstancesOfActiveClipsRendered(int32_t pos, bool detachClipsToo) {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (isClipActive(clip)) {

			Clip* clipNow = clip->getClipToRecordTo();

			if (detachClipsToo) {
				clipNow->beingRecordedFromClip = nullptr;
			}

			// The take's instance ends here; one that would end where it began goes
			deluge::channel::end_take_instance(*clip->output, *clipNow, pos);
		}
	}
}

void Song::resumeClipsClonedForArrangementRecording() {

	alignas(ModelStackWithAutoParam) char modelStackMemoryClone[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStackClone = setupModelStackWithSong(modelStackMemoryClone, this);

	alignas(ModelStackWithAutoParam) char modelStackMemoryOriginal[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStackOriginal = setupModelStackWithSong(modelStackMemoryOriginal, this);

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* originalClip = live.clips.session_clips[c];

		Clip* clonedClip = originalClip->output->getActiveClip();
		if (clonedClip && clonedClip->beingRecordedFromClip == originalClip) {
			if (clonedClip->type == ClipType::INSTRUMENT && !deluge::memory::onRenderTier()) {
				// Its rows end at their length now: an undo's revert unlists the take before a drain could
				deluge::channel::take_back_repeats(*static_cast<InstrumentClip*>(clonedClip));
			}
			ModelStackWithTimelineCounter* modelStackWithTimelineCounterClone =
			    modelStackClone->addTimelineCounter(clonedClip);
			ModelStackWithTimelineCounter* modelStackWithTimelineCounterOriginal =
			    modelStackOriginal->addTimelineCounter(originalClip);
			clonedClip->resumeOriginalClipFromThisClone(modelStackWithTimelineCounterOriginal,
			                                            modelStackWithTimelineCounterClone);
		}
	}
}

void Song::clearArrangementBeyondPos(int32_t pos, Action* action) {
	deluge::edits::Context ctx{*this, project};
	// Arrangement record's step holds each song lane the trim cuts as a pair: the take records over the song's lanes
	// with no step of its own.
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit};
		std::optional<deluge::edits::LaneCapture> capture; // the step's frame for each lane the trim cuts
		if (action != nullptr) {
			capture.emplace(*action, *this);
			deluge::edits::for_each_lane(
			    *this, {.owner = deluge::project::OwnerId::song(), .clip_id = std::nullopt},
			    [&](const deluge::project::ParamAddress& address, deluge::project::DocAutoParam& lane) {
				    const auto& nodes = lane.nodes();
				    if (nodes.empty() || nodes[nodes.size() - 1].pos < pos) {
					    return; // the trim leaves it
				    }
				    if (const std::optional<deluge::bridge::LaneTarget> target =
					        deluge::edits::lane_target(*this, address)) {
					    capture->note(*target);
				    }
			    });
		}
		// The pairs hold the undo: the kernels' own records are not kept
		const std::array owners{
		    deluge::edits::LaneOwnerSpan{.key = {.owner = deluge::project::OwnerId::song(), .clip_id = std::nullopt},
			                             .length = static_cast<int32_t>(getLoopLength())}};
		(void)deluge::edits::trim_lanes(ctx, owners, static_cast<uint32_t>(std::max(pos, 0)));
	}

	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		const int32_t i = deluge::model::instances_of(*this, *thisOutput).first_at_or_after(pos);

		// We go through deleting the instances one by one. This is actually quite inefficient, but complicated
		// to improve on because the deletion of the Clips themselves, where there are arrangement-only ones, causes
		// the calling of output->pickAnActiveClipIfPossible. So we have to ensure that extra instances don't
		// exist at any instant in time, or else it'll look at those to pick the new activeClip, which might not
		// exist anymore.
		for (int32_t j = deluge::model::instances_of(*this, *thisOutput).size() - 1; j >= i; j--) {
			const deluge::project::InstanceId id = deluge::model::instances_of(*this, *thisOutput)[j].id;
			(void)deluge::edits::remove_instance_and_its_clip(ctx, *thisOutput, id, action);
		}

		// Shorten the previous one if need be
		int32_t numElements = deluge::model::instances_of(*this, *thisOutput).size();
		if (numElements) {
			const deluge::model::InstanceView clipInstance =
			    deluge::model::instances_of(*this, *thisOutput)[numElements - 1];
			int32_t maxLength = pos - clipInstance.pos;
			if (clipInstance.length > maxLength) {
				deluge::edits::ResizeInstance resize{deluge::project::TrackId{thisOutput->id().value_or(0)},
				                                     clipInstance.id, maxLength};
				(void)deluge::edits::apply(ctx, resize, action);
			}
		}
	}
}

// Note: in most cases (when action supplied), will try to pick a new activeClip even if told not to. But this
// should be ok
void Song::deletingClipInstanceForClip(Output* output, Clip* clip, Action* action, bool shouldPickNewActiveClip) {

	// An arrangement-only clip leaves the model with its last instance; the clips stage keeps it unlisted for an undo,
	// and its output picks another active clip
	if (clip && clip->isArrangementOnlyClip()) {
		deluge::edits::Context ctx{*this, project};
		deluge::edits::RemoveClip remove{deluge::project::ClipId{clip->id()}};
		if (deluge::edits::apply(ctx, remove, action) != Error::NONE || action == nullptr) {
			actionLogger.note_record_failed(); // done, or half done, with no undo: older steps must not replay onto it
		}
	}
}

bool Song::arrangementHasAnyClipInstances() {
	for (Output* thisOutput = live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		if (!deluge::model::instances_of(*this, *thisOutput).empty()) {
			return true;
		}
	}
	return false;
}

void Song::setParamsInAutomationMode(bool newState) {

	if (runtimeView.paramsInAutomationMode == newState) {
		return;
	}

	runtimeView.paramsInAutomationMode = newState;

	UnpatchedParamSet* unpatchedParams = paramManager.getUnpatchedParamSet();

	// If going automated...
	if (newState) {

		// Back up the unautomated values
		for (int32_t p = 0; p < params::kMaxNumUnpatchedParams; p++) {
			live.unautomated_param_values[p] = deluge::players::shownValue(*unpatchedParams, p);
		}
	}

	// Or if going un-automated
	else {

		// Restore the unautomated values, where automation is present
		for (int32_t p = 0; p < params::kMaxNumUnpatchedParams; p++) {
			// The played lane: this runs on the render too, which reads the published one
			if (unpatchedParams->params[p].isAutomated(unpatchedParams->playedLane(p))) {
				// where the song's player plays it, by the song's own set: this runs on the render too (a song swap
				// into an arranger song at a launch event), which never reaches the address index
				deluge::players::postPlayed(*unpatchedParams, p, deluge::players::PlayerCommand::Kind::TEMPORARY,
				                            live.unautomated_param_values[p]);
			}
		}
	}

	// The knobs and the sound menu showing the song's params take the change: posted, as the render may run this
	if (deluge::project::post_param_automation(deluge::project::OwnerKey{deluge::project::OwnerId::song()},
	                                           deluge::gui::ui::soundMenuOwner(), true)) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::PlayedAutomation);
	}
}

// returns true if the whole instrument should be replaced, and not just the instrument for the given clip
// returns false iff in clip view for a clip that does not have an instance in arranger. Or if called with no clip
// which could happen from the arranger audition pad availability will be unused in session or arranger view,
// available in session for active clips in clip view, and any for inactive clips
bool Song::shouldOldOutputBeReplaced(Clip* clip, bool from_song_view, Availability* availabilityRequirement) {
	// If Clip has an "instance" within its Output in arranger, then we can only change the entire Output to a
	// different Output If in session view, change the whole instrument
	if (!clip || clip->output->clipHasInstance(*this, clip) || from_song_view) {
		if (availabilityRequirement) {
			*availabilityRequirement = Availability::INSTRUMENT_UNUSED;
		}
		return true;
	}

	else {

		if (availabilityRequirement) {
			// If Clip is "active", just make sure we pick an Output that doesn't have a Clip "active" in session
			if (isClipActive(clip)) {
				*availabilityRequirement = Availability::INSTRUMENT_AVAILABLE_IN_SESSION;
			}

			// Or if it's not "active", we can give it any Output we like
			else {
				*availabilityRequirement = Availability::ANY;
			}
		}

		// We still may as well replace the Output so long as it doesn't have any *other* Clips
		return (getClipWithOutput(clip->output, false, clip) == nullptr);
	}
}

Output* Song::navigateThroughPresetsForInstrument(Output* output, int32_t offset,
                                                  const deluge::edits::StepOpening& opening) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a preset step: the records take what it reads
	if (output->type == OutputType::AUDIO) {
		return output;
	}

	Instrument* oldInstrument = (Instrument*)output;

	OutputType outputType = oldInstrument->type;

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E063", "H063");

	// If we're in MIDI or CV mode, easy - just change the channel
	if (outputType == OutputType::MIDI_OUT || outputType == OutputType::CV) {

		NonAudioInstrument* oldNonAudioInstrument = (NonAudioInstrument*)oldInstrument;

		int32_t oldChannel = oldNonAudioInstrument->getChannel();
		int32_t newChannel = oldNonAudioInstrument->getChannel();

		int32_t oldChannelSuffix, newChannelSuffix;
		if (outputType == OutputType::MIDI_OUT) {
			oldChannelSuffix = ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix;
			newChannelSuffix = ((MIDIInstrument*)oldNonAudioInstrument)->channelSuffix;
		}

		// CV
		if (outputType == OutputType::CV) {
			int channelToSearch = 0;
			Instrument* instrument = nullptr;
			do {
				newChannel = CVInstrument::navigateChannels(newChannel, offset);

				if (newChannel == oldChannel) {
					deluge::base::notify::notice(deluge::base::notify::Message::NoFreeChannelSlotsAvailableInSong);
					return output;
				}
				if (newChannel == CVInstrumentMode::both) {
					// in this case we just need to make sure the one were not about to give up is free
					// there probably should be a gatekeeper managing the cv/gate resources but that's a lot to
					// change and this doesn't matter much
					channelToSearch = oldChannel == 0 ? 1 : 0;
				}
				else {
					channelToSearch = newChannel;
				}
				instrument =
				    currentSong->getInstrumentFromPresetSlot(outputType, channelToSearch, -1, nullptr, nullptr, false);
			} while (instrument != nullptr && instrument != oldInstrument);
		}

		// Or MIDI
		else {

			oldNonAudioInstrument->setChannel(-1); // Get it out of the way

			do {
				// Use +/-1 step regardless of encoder so channel-wrap logic stays correct.
				int32_t step = (offset > 0) ? 1 : -1;
				newChannelSuffix += step;

				// Turned left
				if (offset < 0) {
					if (newChannelSuffix < -1) {
						newChannel = (newChannel + step) & 15;
						newChannelSuffix = currentSong->getMaxMIDIChannelSuffix(newChannel);
					}
				}

				// Turned right
				else {
					if (newChannelSuffix >= 26 || newChannelSuffix > currentSong->getMaxMIDIChannelSuffix(newChannel)) {
						newChannel = (newChannel + step) & 15;
						newChannelSuffix = -1;
					}
				}

				if (newChannel == oldChannel && newChannelSuffix == oldChannelSuffix) {
					oldNonAudioInstrument->setChannel(oldChannel); // Put it back
					deluge::base::notify::notice(deluge::base::notify::Message::NoFreeChannelSlotsAvailableInSong);
					return output;
				}

			} while (currentSong->getInstrumentFromPresetSlot(outputType, newChannel, newChannelSuffix, nullptr,
			                                                  nullptr, false));

			oldNonAudioInstrument->setChannel(oldChannel); // Put it back, before switching notes off etc
		}

		if (oldNonAudioInstrument->getActiveClip() && playbackHandler.isEitherClockActive()) {
			oldNonAudioInstrument->getActiveClip()->expectNoFurtherTicks(currentSong);
		}

		// Because these are just MIDI / CV instruments and we're changing them for all Clips, we can just change
		// the existing Instrument object!
		// The re-channel is the gesture's step (a preset run's, which its turns join)
		deluge::edits::trackSettingFor(*oldNonAudioInstrument, "channel",
		                               deluge::serialization::Value::make_integer(newChannel), opening);
		if (outputType == OutputType::MIDI_OUT) {
			deluge::edits::trackSettingFor(*oldNonAudioInstrument, "channelSuffix",
			                               deluge::serialization::Value::make_integer(newChannelSuffix), opening);
		}
	}

	// A Kit or Synth: acquired by InstrumentLoad, and applied by applyNavigateThroughPresets().
	else {
		return output;
	}

	currentSong->instrumentSwapped(oldInstrument);

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E064", "H064");

	return oldInstrument;
}

Output* Song::applyNavigateThroughPresets(Instrument* oldInstrument, const deluge::storage::AcquireResult& acquired,
                                          const deluge::edits::StepOpening& opening) {
	// Every turn that stays where it is leaves through here: `main`'s `removeWorkingAnimationAndGetOut`
	// (`origin/main:src/deluge/model/song/song.cpp`'s `Song::navigateThroughPresetsForInstrument`).
	const auto removeWorkingAnimationAndGetOut = [oldInstrument]() -> Output* {
		deluge::outcome::follow_up(deluge::base::notify::FollowUp::ClearWorking);
		return oldInstrument;
	};
	if (acquired.error != Error::NONE) {
		if (acquired.error != Error::NO_ERROR_BUT_GET_OUT) {
			deluge::base::notify::notice(acquired.error);
		}
		return removeWorkingAnimationAndGetOut();
	}
	if (acquired.alreadyInSong) {
		// The walk passes instruments already in the song over until its second wrap, and then takes one. There is
		// nothing to swap, and replaceInstrument() freezes (i009) on an Instrument already in its output list, so the
		// turn stays where it is, as a walk that found nowhere to go does.
		return removeWorkingAnimationAndGetOut();
	}
	Instrument* newInstrument = acquired.instrument;
	// Back on the device the run started from, which its step holds: the run's undo lists it again
	if (deluge::edits::step_back_to_run_origin(*newInstrument,
	                                           deluge::project::TrackId{oldInstrument->id().value_or(0)})) {
		deluge::outcome::follow_up(deluge::base::notify::FollowUp::ClearWorking);
		return newInstrument;
	}
	if (acquired.wasHibernating) {
		removeInstrumentFromHibernationList(newInstrument);
	}

	deluge::edits::Context ctx{*this, project};
	const Error replaced = deluge::edits::replace_track(ctx, *oldInstrument, *newInstrument, opening);
	deluge::base::notify::notice_clear_working();
	if (replaced != Error::NONE) {
		deluge::outcome::failed(replaced, deluge::outcome::Where::OutputSwap);
		return oldInstrument;
	}
	deluge::edits::preset_run_landed(opening, deluge::project::TrackId{newInstrument->id().value_or(0)});

	ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E064", "H064");

	return newInstrument;
}

void Song::instrumentSwapped(Instrument* newInstrument) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

	// If we're playing, in this arrangement mode... (TODO: what if it just switched on while we were loading?)
	if (arrangement.hasPlaybackActive()) {
		const deluge::model::InstanceList instances = deluge::model::instances_of(*this, *newInstrument);
		int32_t i = instances.first_at_or_after(arrangement.getLivePos() + 1) - 1;

tryAgain:
		if (i >= 0) {

			const deluge::model::InstanceView arranged = instances[i];
			const deluge::model::InstanceView* clipInstance = &arranged;

			// If it didn't have an actual Clip, look further back in time
			if (!clipInstance->clip) {
				i--;
				goto tryAgain;
			}

			// Ok, we've got one with a Clip.

			// If it's still playing...
			if (clipInstance->pos + clipInstance->length > playbackHandler.getActualSwungTickCount()) {
				deluge::playback::MoveSection section{"Song::instrumentSwapped arranger"};
				arrangement.resumeClipInstancePlayback(*clipInstance); // Sets activeClip
			}

			// Otherwise, just set the activeClip anyway
			else {
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
				    modelStack->addTimelineCounter(clipInstance->clip);
				newInstrument->setActiveClip(modelStackWithTimelineCounter);
			}
		}
	}

	// Or if not, is there another Clip which is active, which needs sorting out with the newInstrument?
	else {
		Clip* thisClip = getClipWithOutput(newInstrument, true);
		if (thisClip) {

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(thisClip);

			// Assert that thisClip is the active Clip with this Instrument - make any other Clips inactive
			// (activity status could have changed while we were loading...)
			assertActiveness(modelStackWithTimelineCounter);

			if (playbackHandler.isEitherClockActive()) {
				deluge::playback::MoveSection section{"Song::instrumentSwapped"};
				thisClip->setPosForParamManagers(modelStackWithTimelineCounter);
			}
		}
	}

	// If all else failed, just try to get any activeClip possible
	newInstrument->pickAnActiveClipIfPossible(modelStack);
}

Instrument* Song::changeOutputType(Instrument* oldInstrument, OutputType newOutputType,
                                   const deluge::edits::StepOpening& opening) {

	int16_t newSlot = 0;
	int8_t newSubSlot = -1;

	int32_t oldSlot = newSlot;

	Instrument* newInstrument = nullptr;

	// MIDI / CV
	if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {

		int32_t numChannels = (newOutputType == OutputType::MIDI_OUT) ? 16 : kNumCVInstrumentChannels;

		while (true) {

			if (!getInstrumentFromPresetSlot(newOutputType, newSlot, newSubSlot, nullptr, nullptr, false)) {
				break;
			}

			newSlot = (newSlot + 1) % numChannels;
			newSubSlot = -1;

			// If we've searched all channels...
			if (newSlot == oldSlot) {
				deluge::base::notify::notice(deluge::base::notify::Message::NoAvailableChannels);
				return nullptr;
			}
		}

		if (newOutputType == OutputType::MIDI_OUT) {
			newInstrument = grabHibernatingMIDIInstrument(newSlot, newSubSlot);
			if (newInstrument) {
				goto gotAnInstrument;
			}
		}
		newInstrument = StorageManager::createNewNonAudioInstrument(newOutputType, newSlot, newSubSlot);
		if (!newInstrument) {
			deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
			return nullptr;
		}

gotAnInstrument:
		{}
	}

	// Synth or Kit: acquired by InstrumentLoad, and applied by applyChangeOutputType().
	else {
		return nullptr;
	}

	return replaceForTypeChange(*oldInstrument, *newInstrument, opening);
}

Instrument* Song::replaceForTypeChange(Instrument& oldInstrument, Instrument& newInstrument,
                                       const deluge::edits::StepOpening& opening) {
	deluge::edits::Context ctx{*this, project};
	if (const Error error = deluge::edits::replace_track(ctx, oldInstrument, newInstrument, opening);
	    error != Error::NONE) {
		deluge::outcome::failed(error, deluge::outcome::Where::OutputSwap);
		return nullptr;
	}
	return &newInstrument;
}

Instrument* Song::applyChangeOutputType(Instrument* oldInstrument, const deluge::storage::AcquireResult& acquired,
                                        const deluge::edits::StepOpening& opening) {
	if (acquired.error != Error::NONE) {
		deluge::base::notify::notice(acquired.error);
		return nullptr;
	}
	Instrument* newInstrument = acquired.instrument;
	if (acquired.wasHibernating) {
		removeInstrumentFromHibernationList(newInstrument);
	}

	return replaceForTypeChange(*oldInstrument, *newInstrument, opening);
}

void Song::setupClipIndexesForSaving() {
	// For each Clip in session and arranger
	ClipArray* clipArray = &live.clips.session_clips;
	int32_t sessionIndex = 0;
	for (Clip* clip : AllClips::inSession(this)) {
		clip->indexForSaving = sessionIndex++;
	}
	int32_t arrangerOnlyIndex = 0;
	for (Clip* clip : AllClips::inArrangementOnly(this)) {
		clip->indexForSaving = arrangerOnlyIndex++;
	}
}

AudioOutput* Song::getFirstAudioOutput() {
	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			return (AudioOutput*)output;
		}
	}
	return nullptr;
}

AudioInputChannel defaultAudioOutputInputChannel = AudioInputChannel::UNSET;

AudioOutput* Song::createNewAudioOutput(Output* replaceOutput, bool list) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow a new audio output
	int32_t highestNumber = 0;

	// Find highest number existent so far
	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->type == OutputType::AUDIO) {
			// An output named AUDIO and a number, the case of AUDIO aside.
			const std::string_view name{output->name.c_str()};
			if (name.size() < 5 || !deluge::base::text::caseless_equal(name.substr(0, 5), "AUDIO")
			    || !deluge::base::text::all_digits(name.substr(5))) {
				continue;
			}

			int32_t number = stringToInt(name.data() + 5);
			if (number > highestNumber) {
				highestNumber = number;
			}
		}
	}

	std::string newName;
	newName = "AUDIO";

	newName.append(deluge::base::text::int_text(highestNumber + 1));

	ParamManagerForTimeline newParamManager;
	Error error = newParamManager.setupUnpatched();
	if (error != Error::NONE) {
		return nullptr;
	}

	void* outputMemory = deluge::memory::alloc_fast(sizeof(AudioOutput));
	if (!outputMemory) {
		return nullptr;
	}

	auto* newOutput = new (outputMemory) AudioOutput();
	newOutput->setName(newName);

	// Set input channel to previously used one. If none selected, see what's in Song
	if (defaultAudioOutputInputChannel == AudioInputChannel::UNSET) {

		defaultAudioOutputInputChannel = AudioInputChannel::LEFT;
		for (Output* output = live.media.first_output; output; output = output->next) {
			if (output->type == OutputType::AUDIO) {
				defaultAudioOutputInputChannel = ((AudioOutput*)output)->playedInputChannel();
				break;
			}
		}
	}

	newOutput->setInputChannel(defaultAudioOutputInputChannel);

	deluge::model::initAudioClipParams(&newParamManager);

	deluge::bridge::hold_params(*newOutput, nullptr, &newParamManager, true);

	if (!list) {
		return newOutput; // a new track's: a CreateTrack lists it
	}
	// The render reads the output on the list, with its id, when the add ends
	deluge::model::RecordOperation operation{*this};
	if (replaceOutput) {
		replaceOutputLowLevel(newOutput, replaceOutput);
	}

	else {
		addOutput(newOutput);
	}
	return newOutput;
}

Output* Song::getNextAudioOutput(int32_t offset, Output* oldOutput, Availability availabilityRequirement) {

	Output* newOutput = oldOutput;

	// Forward
	if (offset < 0) { // Reverses direction
		while (true) {
			newOutput = newOutput->next;
			if (!newOutput) {
				newOutput = live.media.first_output;
			}
			if (newOutput == oldOutput) {
				break;
			}
			if (availabilityRequirement >= Availability::INSTRUMENT_AVAILABLE_IN_SESSION
			    && doesOutputHaveActiveClipInSession(newOutput)) {
				continue;
			}
			if (newOutput->type == OutputType::AUDIO) {
				break;
			}
		}
	}

	// Backward
	else {
		Output* investigatingOutput = oldOutput;
		while (true) {
			investigatingOutput = investigatingOutput->next;
			if (!investigatingOutput) {
				investigatingOutput = live.media.first_output;
			}
			if (investigatingOutput == oldOutput) {
				break;
			}
			if (availabilityRequirement >= Availability::INSTRUMENT_AVAILABLE_IN_SESSION
			    && doesOutputHaveActiveClipInSession(investigatingOutput)) {
				continue;
			}
			if (investigatingOutput->type == OutputType::AUDIO) {
				newOutput = investigatingOutput;
			}
		}
	}

	return newOutput;
}

// Unassign all Voices first
void Song::replaceOutputLowLevel(Output* newOutput, Output* oldOutput, ReplacedOutput replaced) {
	// The list held as this splices it: the records follow below, before the list's reconcile when the hold ends
	deluge::model::TrackListHold hold{*this};
	// One structural change: no refresh runs while the old output is off the list and still holds the instances
	deluge::modulation::LaneOperation operation;

	releaseFromList(*oldOutput, true);

	const int32_t place = hold.take_out(*oldOutput);
	hold.put_in(*newOutput, place);

	// Migrate all the instances from oldInstrument to newInstrument (its id first: the records hold its track by it,
	// and adoptOutput() below keeps an id already given)
	if (!readingFromFile_ && !newOutput->id()) {
		newOutput->setId(generateNewOutputId());
	}
	{
		deluge::edits::Context ctx{*this, project};
		deluge::edits::writes::swap(ctx, *newOutput, *oldOutput);
	}

	// The track's own state goes with the track (as replaceInstrument's does)
	const deluge::model::TrackState trackState = deluge::model::take_track_state(*this, *oldOutput);
	oldOutput->seedDocOutputIdentity(); // the name and knob mode are the instrument's: its record follows them
	retargetRecordingFromReferences(oldOutput, newOutput);
	// The new output joins the model now, as addOutput's does: its record, and its backups under its id.
	if (!readingFromFile_) {
		adoptOutput(newOutput);
	}
	deluge::model::give_track_state(*this, *newOutput, trackState);
	newOutput->seedDocOutputIdentity();

	followReplacement(*oldOutput, *newOutput, place);

	// Properly do away with the oldInstrument: a step holding the replace keeps it in the pool
	if (replaced == ReplacedOutput::HandedIn && !readingFromFile_) {
		live.parked.hand_in(*oldOutput);
	}
	else {
		deleteOrAddToHibernationListOutput(oldOutput);
	}

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

void Song::getNoteLengthName(etl::istring& buffer, uint32_t noteLength, char const* const notesString,
                             bool clarifyPerColumn) const {
	getNoteLengthNameFromMagnitude(buffer, getNoteMagnitudeFfromNoteLength(noteLength, getInputTickMagnitude()),
	                               notesString, clarifyPerColumn);
}

Instrument* Song::getNonAudioInstrumentToSwitchTo(OutputType newOutputType, Availability availabilityRequirement,
                                                  int16_t newSlot, int8_t newSubSlot,
                                                  bool* instrumentWasAlreadyInSong) {
	int32_t numChannels = (newOutputType == OutputType::MIDI_OUT) ? 16 : kNumCVInstrumentChannels;
	Instrument* newInstrument;
	int32_t oldSlot = newSlot;

	while (true) {

		newInstrument = getInstrumentFromPresetSlot(newOutputType, newSlot, newSubSlot, nullptr, nullptr,
		                                            false); // This will always be false! Might rework this though

		if (availabilityRequirement == Availability::ANY) {
			break;
		}
		else if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION) {
			if (!newInstrument || !getClipWithOutput(newInstrument, true)) {
				break;
			}
		}
		else if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
			if (!newInstrument) {
				break;
			}
		}

		newSlot = (newSlot + 1) % numChannels;
		newSubSlot = -1;

		// If we've searched all channels...
		if (newSlot == oldSlot) {
			deluge::base::notify::notice(deluge::base::notify::Message::NoUnusedChannelsAvailable);
			return nullptr;
		}
	}

	*instrumentWasAlreadyInSong = (newInstrument != nullptr);

	// If that didn't work... make a new Instrument to switch to
	if (!newInstrument) {

		if (newOutputType == OutputType::MIDI_OUT) {
			newInstrument = grabHibernatingMIDIInstrument(newSlot, newSubSlot);
			if (newInstrument) {
				goto gotAnInstrument;
			}
		}
		newInstrument = StorageManager::createNewNonAudioInstrument(newOutputType, newSlot, newSubSlot);
		if (!newInstrument) {
			deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
			return nullptr;
		}
	}

gotAnInstrument:
	return newInstrument;
}

void Song::removeSessionClip(Clip* clip, int32_t clipIndex, bool forceClipsAboveToMoveVertically, bool undoable) {
	// A gesture's delete of a clip that is no pending overdub, whose track keeps a clip (another, or this one in the
	// arrangement-only list when instances play it), is one undo step of Edits: the merge of an instance's back-to-back
	// repeats, a unique clone handed in for each further instance, then the RemoveClip, which keeps the clip unlisted
	// or moves it to the arrangement-only list. A track's last clip takes its track with it, by a DeleteTrack in the
	// same step. The song's last track cannot go, and no gesture reaches its last clip (session_model::remove_clip
	// refuses the final clip). A pending overdub's delete records nothing: no step holds the placeholder.
	bool track_keeps_another = false;
	for (Clip* other : AllClips::everywhere(this)) {
		track_keeps_another = track_keeps_another || (other != clip && other->output == clip->output);
	}
	const bool takes_track = !track_keeps_another && !clip->output->clipHasInstance(*this, clip);
	deluge::contract::check(!(undoable && !clip->isPendingOverdub && takes_track && getNumOutputs() <= 1),
	                        "a gesture deleted the song's last clip"_f);
	const bool by_edit = undoable && !clip->isPendingOverdub;
	// The gesture's step: opened by its first Edit, then joined by the rest
	const deluge::edits::StepOpening opening{
	    .type = ActionType::CLIP_DELETE, .addition = ActionAddition::NOT_ALLOWED, .break_history_without_step = true};
	Action* step = nullptr;
	bool step_opened = false;
	deluge::edits::Context ctx{*this, project};
	// Part of a gesture done with no record of it: older steps must not replay onto it
	const auto unrecorded = [&](Error error) {
		if (error != Error::NONE || step == nullptr) {
			actionLogger.note_record_failed();
		}
		return error;
	};
	const auto apply_in_step = [&](deluge::edits::ReversibleEdit& edit) {
		if (!std::exchange(step_opened, true)) {
			return unrecorded(deluge::edits::apply(ctx, edit, opening, &step));
		}
		return unrecorded(deluge::edits::apply(ctx, edit, step));
	};
	const deluge::project::TrackId track{clip->output->id().value_or(0)};

	// If this is the clip the clip screens show...
	if (runtimeView.currentClip == clip) {
		runtimeView.currentClip = nullptr;
	}

	// Must unsolo the Clip before we delete it, in case its play-pos needs to be grabbed for another Clip
	if (clip->soloingInSessionMode) {
		session.unsoloClip(clip);
	}

	// See if any instances in arranger
	bool foundAtLeastOneInstanceInArranger = false;
	Output* output = clip->output;

	// Each instance read again after every write: each write republishes the instances it is read from
	for (int32_t i = 0; i < deluge::model::instances_of(*this, *output).size(); i++) {
		const deluge::model::InstanceView clipInstance = deluge::model::instances_of(*this, *output)[i];
		if (clipInstance.clip == clip) {

			int32_t lengthGotUpTo = clipInstance.length;
			int32_t startPos = clipInstance.pos;

			bool deletedAnyElements = false;

lookAtNextOne:
			const deluge::model::InstanceList instances = deluge::model::instances_of(*this, *output);
			if (i + 1 < instances.size() && (lengthGotUpTo % clip->loopLength()) == 0) {

				// See if next instance has the same Clip and lines up as a repeat...
				const deluge::model::InstanceView nextClipInstance = instances[i + 1];
				if (nextClipInstance.clip == clip && startPos + lengthGotUpTo == nextClipInstance.pos) {

					// Delete that later instance; one that stays ends the merge where it starts
					if (by_edit) {
						deluge::edits::RemoveInstance merged{track, nextClipInstance.id};
						if (apply_in_step(merged) != Error::NONE) {
							goto mergedAll;
						}
					}
					else {
						deluge::edits::writes::erase(ctx, *output, nextClipInstance.id);
					}
					lengthGotUpTo += nextClipInstance.length;
					arrangement.rowEdited(output, nextClipInstance.pos, nextClipInstance.pos + nextClipInstance.length,
					                      clip, nullptr);
					deletedAnyElements = true;
					goto lookAtNextOne;
				}
			}

mergedAll:
			// If we'd already found one, we'll have to create a clone for this one - and possibly extend it
			if (foundAtLeastOneInstanceInArranger) {
				if (by_edit) {
					(void)unrecorded(arrangement.doUniqueCloneOnClipInstance(
					    *output, clipInstance.id, lengthGotUpTo, false, &step,
					    std::exchange(step_opened, true) ? std::nullopt : std::optional{opening}));
				}
				else {
					Action* no_step = nullptr; // the history was cleared above
					(void)arrangement.doUniqueCloneOnClipInstance(*output, clipInstance.id, lengthGotUpTo, false,
					                                              &no_step);
				}
			}

			// Otherwise, just extend its length if needed
			else {
				if (deletedAnyElements) {
					int32_t oldLength = clipInstance.length;
					if (by_edit) {
						deluge::edits::ResizeInstance lengthen{track, clipInstance.id, lengthGotUpTo};
						(void)apply_in_step(lengthen);
					}
					else {
						deluge::edits::writes::set(ctx, *output, clipInstance.id, lengthGotUpTo);
					}
					if (const std::optional<deluge::model::InstanceView> lengthened =
					        deluge::model::instance_view(*this, *output, clipInstance.id)) {
						arrangement.rowEdited(output, startPos + oldLength, startPos + lengthGotUpTo, nullptr,
						                      &*lengthened);
					}
				}
			}

			foundAtLeastOneInstanceInArranger = true;
		}
	}

	int32_t clipYDisplay = clipIndex - persistentView.songViewYScroll;
	int32_t bottomYDisplay = -persistentView.songViewYScroll;
	int32_t topYDisplay = bottomYDisplay + std::ssize(live.clips.session_clips) - 1;
	bottomYDisplay = std::max(bottomYDisplay, 0_i32);
	topYDisplay = std::min(topYDisplay, kDisplayHeight - 1);
	int32_t amountOfStuffAbove = topYDisplay - clipYDisplay;
	int32_t amountOfStuffBelow = clipYDisplay - bottomYDisplay;

	if (by_edit) {
		// With instances it moves to the arrangement-only list, in no section
		deluge::edits::RemoveClip remove{deluge::project::ClipId{clip->id()}, 0, deluge::edits::RemoveClip::kNoSection};
		if (apply_in_step(remove) == Error::NONE && takes_track) {
			output->cutAllSound();
			const int32_t place = getOutputIndex(output);
			deluge::edits::DeleteTrack delete_track{track};
			if (apply_in_step(delete_track) == Error::NONE) {
				scrollArrangementAfterTrackLeft(place);
				if (Action* step = actionLogger.firstAction[BEFORE]; step != nullptr) {
					actionLogger.updateAction(step); // a redo scrolls as the gesture did
				}
			}
		}
	}

	// If there was at least one instance, don't properly delete the Clip - just put it in the arranger only. But do
	// stop it playing! One record write, so no table is published with the clip in neither list.
	else if (foundAtLeastOneInstanceInArranger) {
		deluge::model::RecordOperation operation{*this};
		removeSessionClipLowLevel(clip, clipIndex);
		(void)live.clips.arrangement_only_clips.insertClipAt((InstrumentClip*)clip, 0);
		deluge::model::clip_writes::adopt(*this, *clip);
		clip->setSection(255);
	}

	// A pending overdub leaves by id, its inverse dropped: kept unlisted by the clips stage, then let go of as the
	// inverse goes (callers run outside any record write, so the stage has run by then). One the model does not hold
	// leaves as any other clip does
	else if (clip->isPendingOverdub
	         && deluge::edits::RemoveClip{deluge::project::ClipId{clip->id()}}.apply(ctx).has_value()) {}

	// Otherwise, delete as usual
	else {
		removeSessionClipLowLevel(clip, clipIndex);
		deleteClipObject(clip, false, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
	}

	if (forceClipsAboveToMoveVertically || amountOfStuffAbove > amountOfStuffBelow) {
		persistentView.songViewYScroll--;
	}

	AudioEngine::mustUpdateReverbParamsBeforeNextRender =
	    true; // Necessary? Maybe the Instrument would get deleted from the master list?
}

// Please stop the Clip from soloing before calling this
void Song::removeSessionClipLowLevel(Clip* clip, int32_t clipIndex) {

	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session && clip->activeIfNoSolo) {
		clip->expectNoFurtherTicks(this);
		clip->activeIfNoSolo = false;
	}

	for (int y = 0; y < 8; y++) {
		auto& m = project.arrangement.session_macros[y];
		if (m.kind == SessionMacroKind::CLIP_LAUNCH && m.clip_id == clip->id()) {
			m.kind = SessionMacroKind::NO_MACRO;
		}
	}

	live.clips.session_clips.erase(live.clips.session_clips.begin() + clipIndex);
	deluge::model::clip_writes::adopt(*this, *clip);
}

bool Song::deletePendingOverdubsRendered() {
	return deletePendingOverdubsOn<true>(nullptr, nullptr);
}

// originalClipIndex is optional
bool Song::deletePendingOverdubs(Output* onlyWithOutput, int32_t* originalClipIndex,
                                 bool createConsequencesForOtherLinearlyRecordingClips) {
	return deletePendingOverdubsOn<false>(onlyWithOutput, originalClipIndex);
}

namespace {
/// @brief Whether a tier-split body (`template <bool kRendered>`) takes its render arm: always in the render's form;
///        in the other form, when called on the render tier. Its interaction arm follows as
///        `else if constexpr (!kRendered)`, so the render's form compiles none of it (the placement walk sees no
///        call there).
template <bool kRendered>
[[nodiscard]] bool takesRenderArm() {
	if constexpr (kRendered) {
		return true;
	}
	else {
		return deluge::memory::onRenderTier();
	}
}
} // namespace

template <bool kRendered>
bool Song::deletePendingOverdubsOn(Output* onlyWithOutput, int32_t* originalClipIndex) {

	// You'd kind of think that we'd want to just not bother with this if playback isn't active, but we're not
	// allowed to apply that logic, cos this will get called as playback ends, but after playbackState is set to 0

	// But, we're still allowed to do this check
	if (playbackHandler.isEitherClockActive() && currentPlaybackMode != &session) {
		return false;
	}

	bool anyDeleted = false;

	// For each Clip in session
	for (int32_t c = std::ssize(live.clips.session_clips) - 1; c >= 0; c--) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->isPendingOverdub && (!onlyWithOutput || clip->output == onlyWithOutput)) {
			if (deluge::channel::dropped(*clip)) {
				continue; // already on its way out
			}
			if (takesRenderArm<kRendered>()) {
				// The render may neither write the lists nor free a clip: the next commit removes it
				clip->setArmState(ArmState::OFF);
				(void)deluge::channel::note_dropped_clip(*clip); // with no room it stays, disarmed, for a later discard
			}
			else if constexpr (!kRendered) {
				removeSessionClip(clip, c, true);
				if (originalClipIndex && *originalClipIndex > c) {
					(*originalClipIndex)--;
				}
			}

			anyDeleted = true;
		}
		// this isn't actually deleting, but it is clearing a pending overdub which is what matters for the caller
		else if (clip->armState == ArmState::ON_TO_RECORD) {
			clip->setArmState(ArmState::OFF);
			anyDeleted = true;
		}
	}
	// Those the render made since the last commit, in no list yet
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		if (!clip->isPendingOverdub || (onlyWithOutput && clip->output != onlyWithOutput)
		    || deluge::channel::dropped(*clip)) {
			continue;
		}
		if (takesRenderArm<kRendered>()) {
			clip->setArmState(ArmState::OFF);
			(void)deluge::channel::note_dropped_clip(*clip);
		}
		else if constexpr (!kRendered) {
			if (deluge::channel::drop_made_clip(*clip)) {
				persistentView.songViewYScroll--; // the step its making took, as a listed one's removal takes it back
				deleteClipObject(clip, false, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
			}
		}
		anyDeleted = true;
	}
	model_log::debug("Deleted pending overdubs"_f);
	return anyDeleted;
}

int32_t Song::getYScrollSongViewWithoutPendingOverdubs() {
	int32_t numToSearch =
	    std::min<int32_t>(std::ssize(live.clips.session_clips), persistentView.songViewYScroll + kDisplayHeight);

	int32_t outputValue = persistentView.songViewYScroll;

	for (int32_t i = 0; i < numToSearch; i++) {
		Clip* clip = live.clips.session_clips[i];
		if (clip->isPendingOverdub && !deluge::channel::dropped(*clip)) {
			outputValue--;
		}
	}
	const deluge::channel::PendingMadeClips pending = deluge::channel::pending_made_clips(*this);
	for (std::size_t i = 0; i < pending.count; i++) {
		if (pending.lists[i] == deluge::model::ClipList::SESSION && pending.indexes[i] < numToSearch
		    && pending.clips[i]->isPendingOverdub && !deluge::channel::dropped(*pending.clips[i])) {
			outputValue--;
		}
	}

	return outputValue;
}

Clip* Song::getPendingOverdubWithOutput(Output* output) {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->isPendingOverdub && clip->output == output && !deluge::channel::dropped(*clip)) {
			return clip;
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		if (clip->isPendingOverdub && clip->output == output && !deluge::channel::dropped(*clip)) {
			return clip; // the render made it since the last commit
		}
	}

	return nullptr;
}

Clip* Song::getClipWithOutputAboutToBeginLinearRecording(Output* output) {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->output == output && clip->armState != ArmState::OFF && !isClipActive(clip)
		    && clip->wantsToBeginLinearRecording(this)) {
			return clip;
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		if (clip->output == output && clip->armState != ArmState::OFF && !isClipActive(clip)
		    && clip->wantsToBeginLinearRecording(this)) {
			return clip; // the render made it since the last commit
		}
	}

	return nullptr;
}

namespace {

/// Whether @p clip is a pending overdub that layers continuously by cloning, not on its way out: when it begins
/// recording, the next overdub is made, so one is kept staged for it.
bool wants_overdub_spare(Clip& clip) {
	return clip.isPendingOverdub && clip.overdubNature == OverDubType::ContinuousLayering
	       && clip.shouldCloneForOverdubs() && !deluge::channel::dropped(clip);
}

/// What the clone the render would make of @p clip is made from: its lanes' publications, its length, section, colour,
/// launch style, soloing and output. Never 0, which says no spare was staged.
uint32_t overdub_spare_key(Clip& clip) {
	const ParamCollection* params = clip.paramManager.summaries[0].paramCollection;
	uint32_t key = 2166136261U;
	const auto mix = [&](uint32_t value) { key = (key ^ value) * 16777619U; };
	mix(params != nullptr ? params->publications() : 0);
	mix(static_cast<uint32_t>(clip.loopLength()));
	mix(static_cast<uint32_t>(clip.section()));
	mix(static_cast<uint32_t>(clip.colourOffset()));
	mix(static_cast<uint32_t>(clip.launchStyle()));
	mix(clip.soloingInSessionMode ? 1U : 0U);
	mix(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(clip.output)));
	return key | 1U;
}

/// Delete @p clip's staged next overdub, if any.
void drop_overdub_spare(Song& song, Clip& clip) {
	if (Clip* spare = clip.overdubSpare.exchange(nullptr, std::memory_order_acq_rel)) {
		song.deleteClipObject(spare, false, InstrumentRemoval::NONE);
	}
	clip.overdubSpareAgainst = 0;
}

/// Give @p clip a staged next overdub, unless one was staged (or failed to be) from what @p clip is now: the clone the
/// render would make as @p clip begins recording, its lanes published.
void stage_overdub_spare(Song& song, Clip& clip) {
	const uint32_t key = overdub_spare_key(clip);
	if (clip.overdubSpareAgainst == key) {
		return; // staged from this, or failed from it: tried again once the clip changes
	}
	drop_overdub_spare(song, clip); // cloned from the clip as it was
	clip.overdubSpareAgainst = key;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, &song)->addTimelineCounter(&clip);
	Clip* spare = clip.cloneAsNewOverdub(stack, OverDubType::ContinuousLayering);
	if (spare == nullptr) {
		return;
	}
	spare->overdubNature = OverDubType::ContinuousLayering;
	if (!deluge::modulation::publishParamManager(spare->paramManager)) {
		song.deleteClipObject(spare, false, InstrumentRemoval::NONE);
		return;
	}
	deluge::model::give_view(*spare); // the render reaches it as it begins recording, unlisted: as its records stand
	clip.overdubSpare.store(spare, std::memory_order_release);
}

/// Stage or drop @p clip's next overdub, as its state asks.
void restage_overdub(Song& song, Clip& clip) {
	if (wants_overdub_spare(clip)) {
		stage_overdub_spare(song, clip);
	}
	else if (clip.overdubSpareAgainst != 0) {
		drop_overdub_spare(song, clip);
	}
}

} // namespace

void Song::restageOverdubSpares() {
	for (Clip* clip : live.clips.session_clips) {
		restage_overdub(*this, *clip);
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		restage_overdub(*this, *clip);
	}
}

Clip* Song::createPendingNextOverdubBelowClip(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature) {
	return createPendingNextOverdubOn<false>(clip, clipIndex, newOverdubNature);
}

Clip* Song::createPendingNextOverdubBelowClipRendered(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature) {
	return createPendingNextOverdubOn<true>(clip, clipIndex, newOverdubNature);
}

template <bool kRendered>
Clip* Song::createPendingNextOverdubOn(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature) {
	Clip* newClip = clip; // we're returning the clip to be scheduled, default to this one
	// No automatic overdubs are allowed during soloing, cos that's just too complicated
	if (anyClipsSoloing) {
		return nullptr;
	}
	// Use the traditional cloning looper only for clips that don't support overdubbing in place.
	if (clip->shouldCloneForOverdubs()) {
		if (!deluge::channel::has_made_clip_room()) {
			deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
			return nullptr;
		}
		if (takesRenderArm<kRendered>()) {
			// The render makes no clip: it takes the one the interaction tier staged for this clip's recording
			newClip = newOverdubNature == OverDubType::ContinuousLayering
			              ? clip->overdubSpare.exchange(nullptr, std::memory_order_acq_rel)
			              : nullptr;
			if (newClip == nullptr) {
				deluge::modulation::noteOverdubSpareMissed();
				return nullptr;
			}
		}
		else if constexpr (!kRendered) {
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			newClip = clip->cloneAsNewOverdub(modelStackWithTimelineCounter, newOverdubNature);
		}

		if (newClip && newClip != clip) {
			newClip->overdubNature = newOverdubNature;
			// Below its source, by id: the render notes it for the next commit; a gesture hands it in at once
			if (!deluge::channel::note_made_clip(*newClip, deluge::model::ClipList::SESSION, clipIndex,
			                                     deluge::channel::MadeKind::OVERDUB)) {
				if (takesRenderArm<kRendered>()) {
					clip->overdubSpare.store(newClip, std::memory_order_release); // the render frees no clip
					deluge::modulation::noteOverdubSpareMissed();
					return nullptr;
				}
				else if constexpr (!kRendered) {
					// In no list, so nothing reaches it: freed as the clone's own failures free it
					newClip->~Clip();
					delugeDealloc(newClip);
					deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
					return nullptr;
				}
			}
			if constexpr (!kRendered) {
				if (!deluge::memory::onRenderTier()) {
					deluge::channel::hand_in_made_clips(*this, newClip);
				}
			}
			if (clipIndex != persistentView.songViewYScroll) {
				persistentView.songViewYScroll++;
			}

			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		}
	}
	else {
		clip->setupOverdubInPlace(newOverdubNature);
	}

	return newClip;
}

bool Song::hasAnyPendingNextOverdubs() {

	// For each Clip in session
	for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
		Clip* clip = live.clips.session_clips[c];

		if (clip->isPendingOverdub && !deluge::channel::dropped(*clip)) {
			return true;
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*this)) {
		if (clip->isPendingOverdub && !deluge::channel::dropped(*clip)) {
			return true; // the render made it since the last commit
		}
	}

	return false;
}

int32_t Song::countAudioVoices() const {
	int32_t i = 0;
	deluge::model::for_each_output(*this, [&](Output& each) {
		Output* const output = &each;
		if (output->type == OutputType::AUDIO) {
			// this checks whether the audio output is skipping rendering
			// to be rendering, the audio output must have:
			// a) an active clip; and
			// b) is monitoring and/or has a voice sample assigned
			if (!output->isSkippingRendering()) {
				AudioClip* clip = (AudioClip*)output->getActiveClip();
				// this seems to be the only way to find whether the voice is sounding; a sampler or looper track can
				// be rendering with no active clip (main #5385)
				if (clip != nullptr && isClipActive(clip)) {
					i++;
				}
			}
		}
	});
	return i;
}

void Song::cullAudioClipVoice() {
	AudioClip* bestClip = nullptr;
	uint64_t lowestImmunity = 0xFFFFFFFFFFFFFFFF;

	// find the audio clip with the lowest cull immunity
	deluge::model::for_each_output(*this, [&](Output& each) {
		Output* const output = &each;
		if (output->type == OutputType::AUDIO) {
			if (output->getActiveClip()) {
				AudioClip* clip = (AudioClip*)output->getActiveClip();
				if (clip->voiceSample && clip->voiceSample->phase() > deluge::dsp::UQ<24>{}) {
					uint64_t immunity = clip->getCullImmunity();
					// is this the audio clip with the lowest cull immunity so far?
					if (immunity < lowestImmunity) {
						lowestImmunity = immunity;
						bestClip = clip;
					}
				}
			}
		}
	});

	// did we find an audio clip voice to cull?
	if (bestClip) {
		// cull the audio clip voice with the lowest immunity
		bestClip->unassignVoiceSample(false);
		model_log::debug("audio clip voice culled!"_f);
	}
}

void Song::swapClips(Clip* newClip, Clip* oldClip, int32_t clipIndex) {
	live.clips.session_clips[clipIndex] = newClip;
	deluge::markMappingIndexStale(); // the index offers the new clip's mute command at this place
	deluge::bridge::mark_topology_dirty();
	deluge::model::clip_writes::forget(*this, deluge::project::ClipId{oldClip->id()});
	deluge::model::clip_writes::adopt(*this, *newClip);

	if (oldClip == getSyncScalingClip()) {
		setSyncScalingClipRaw(newClip);
	}

	if (oldClip == runtimeView.currentClip) {
		runtimeView.currentClip = newClip;
	}

	// A clip-launch macro launches the clip that replaces its clip (main #5377).
	for (auto& macro : project.arrangement.session_macros) {
		if (macro.kind == SessionMacroKind::CLIP_LAUNCH && macro.clip_id == oldClip->id()) {
			macro.clip_id = newClip->id();
		}
	}

	deleteClipObject(oldClip);
}

Clip* Song::replaceInstrumentClipWithAudioClip(Clip* oldClip, int32_t clipIndex) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow a clip's new audio output
	AudioOutput* newOutput = createNewAudioOutput();
	if (!newOutput) {
		return nullptr;
	}
	AudioClip* newClip = makeAudioClipFrom(*oldClip, *newOutput);
	if (newClip == nullptr) {
		return nullptr;
	}
	// Must unsolo the Clip before we delete it, in case its play-pos needs to be grabbed for another Clip
	if (playbackHandler.playbackState && isClipActive(oldClip) && oldClip->soloingInSessionMode) {
		session.unsoloClip(oldClip);
	}
	swapClips(newClip, oldClip, clipIndex);
	return newClip;
}

AudioClip* Song::makeAudioClipFrom(Clip& oldClip, AudioOutput& output, bool copyMute) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records follow a clip's new audio output
	void* clipMemory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (!clipMemory) {
		return nullptr;
	}
	output.setColour(oldClip.output->colour);

	auto* newClip = new (clipMemory) AudioClip(*this);
	newClip->cloneFrom(&oldClip);
	if (copyMute) {
		deluge::bridge::applyPendingMappingOps(*this); // the render's writes land first
		project.mappings.copy_clip_mute(
		    oldClip.id(), newClip->id(),
		    deluge::edits::sink<deluge::project::MappingRecords>(project)); // the mute command it took
		deluge::markMappingIndexStale();
	}
	newClip->setColourOffset(new_clip_colour(*this, *newClip));
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, this);
	newClip->setOutput(modelStack->addTimelineCounter(newClip), &output);

	if (defaultAudioClipOverdubOutputCloning == -1) {
		defaultAudioClipOverdubOutputCloning = 1;
		for (int32_t c = 0; c < std::ssize(live.clips.session_clips); c++) {
			Clip* clip = live.clips.session_clips[c];
			if (clip->type == ClipType::AUDIO && clip->armedForRecording) {
				defaultAudioClipOverdubOutputCloning = ((AudioClip*)clip)->overdubsShouldCloneOutput;
				break;
			}
		}
	}
	newClip->setOverdubsShouldCloneOutput(defaultAudioClipOverdubOutputCloning);

	// Not active while playing when the clip it replaces plays
	if (playbackHandler.playbackState && isClipActive(&oldClip)) {
		newClip->activeIfNoSolo = false;
	}
	return newClip;
}

void Song::changeSwingInterval(int32_t newValue) {
	deluge::project::SongSettings after = settings();
	after.groove.swing_interval = static_cast<SyncLevel>(newValue);
	writeSettings(after);
}

uint32_t Song::getSixteenthNoteLength() {
	return increaseMagnitude(6, getInputTickMagnitude());
}

uint32_t Song::getQuarterNoteLength() {
	return increaseMagnitude(24, getInputTickMagnitude());
}

uint32_t Song::getBarLength() {
	return increaseMagnitude(96, getInputTickMagnitude());
}

// ----- PlayPositionCounter implementation -------

bool Song::isPlayingAutomationNow() const {
	return (currentPlaybackMode == &arrangement || playbackHandler.recording == RecordingMode::ARRANGEMENT);
}

bool Song::backtrackingCouldLoopBackToEnd() const {
	return false;
}

int32_t Song::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const {
	return 2147483647;
}

ActiveModOwner Song::getActiveModOwner(bool /*song_or_arranger_root*/) {
	return persistentView.affectEntire ? ActiveModOwner{.timeline = this, .owner = &live.master_channel}
	                                   : ActiveModOwner{};
}

void Song::expectEvent() {
	playbackHandler.expectEvent();
}

uint32_t Song::getLivePos() const {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return playbackHandler.getActualArrangementRecordPos();
	}
	else {
		return arrangement.getLivePos();
	}
}

// I think I created this function to be called during the actioning of a swung tick, when we know that no further
// swung ticks have passed since the last actioned one
int32_t Song::getLastProcessedPos() const {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return playbackHandler.getArrangementRecordPosAtLastActionedSwungTick();
	}
	else {
		return arrangement.lastProcessedPos;
	}
}

int32_t Song::getLoopLength() const {
	return 2147483647;
}

TimelineCounter* Song::getTimelineCounterToRecordTo() {
	return this;
}

void Song::setDefaultVelocityForAllInstruments(uint8_t newDefaultVelocity) {
	for (Output* output = live.media.first_output; output; output = output->next) {
		if (output->type != OutputType::AUDIO) {
			((Instrument*)output)->setDefaultVelocity(newDefaultVelocity);
		}
	}

	for (Output* output : live.parked.parked()) {
		if (output->type == OutputType::AUDIO) {
			continue;
		}
		static_cast<Instrument*>(output)->setDefaultVelocity(newDefaultVelocity);
	}
}

int32_t Song::convertSyncLevelFromFileValueToInternalValue(int32_t fileValue) {
	return deluge::project::sync_level_from_file(fileValue, getInputTickMagnitude());
}

int32_t Song::convertSyncLevelFromInternalValueToFileValue(int32_t internalValue) {
	return deluge::project::sync_level_to_file(internalValue, getSavedInputTickMagnitude());
}

std::string Song::getSongFullPath() {
	std::string fullPath;
	fullPath.append(project.metadata.dir_path);
	fullPath.append("/");
	fullPath.append(project.metadata.name);
	fullPath.append(project.metadata.file_extension);
	return fullPath;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void Song::setSongFullPath(const char* fullPath) {
	if (char* filename = strrchr((char*)fullPath, '/')) {
		auto fullPathLength = strlen(fullPath);
		char dir[sizeof(char) * fullPathLength + 1];

		memset(dir, 0, sizeof(char) * fullPathLength + 1);
		strncpy(dir, fullPath, fullPathLength - strlen(filename));

		project.metadata.dir_path = dir;
		project.metadata.name = ++filename;
	}
	else {
		project.metadata.name = fullPath;
	}
	// The name is the file's without its extension, which the song keeps apart.
	const size_t dot = project.metadata.name.rfind('.');
	if (dot != std::string::npos) {
		project.metadata.file_extension = project.metadata.name.substr(dot);
		project.metadata.name.resize(dot);
	}
}
#pragma GCC diagnostic pop

void Song::midiCableBendRangeUpdatedViaMessage(ModelStack* modelStack, deluge::midi::GroupRef from,
                                               int32_t channelOrZone, int32_t whichBendRange, int32_t bendSemitones) {

	// Go through all Instruments...
	for (Output* thisOutput = currentSong->live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		thisOutput->offerBendRangeUpdate(modelStack, from, channelOrZone, whichBendRange, bendSemitones);
	}
}

void Song::getCurrentRootNoteAndScaleName(etl::istring& buffer) {
	std::array<char, deluge::music::western::kNoteTextSize> noteName{};
	buffer.append(deluge::music::western::note_text(noteName, currentSong->project.scale.key.root, songSpelling(),
	                                                {.flat_sign = FLAT_CHAR})
	                  .data());
	buffer.append(" ");
	buffer.append(
	    deluge::music::choice_name(deluge::music::built_in_scales(), project.scale.key.scale_choice()).data());
}

void Song::displayCurrentRootNoteAndScaleName() {
	deluge::outcome::raise(deluge::base::notify::OutcomeKind::ScaleShown,
	                       deluge::base::notify::ScaleOutcome{.root = static_cast<int16_t>(project.scale.key.root),
	                                                          .when_changed = false});
}

bool Song::transpose(int32_t interval) {
	if (!anyScaleModeClips()) {
		return false;
	}
	if (masterTransposeInterval != 0) {
		interval *= currentSong->masterTransposeInterval;
	}
	transposeAllScaleModeClips(interval);
	displayCurrentRootNoteAndScaleName();
	return true;
}

void Song::adjustMasterTransposeInterval(int32_t interval) {
	masterTransposeInterval += interval;
	if (masterTransposeInterval < 0) {
		masterTransposeInterval = 0;
	}
	displayMasterTransposeInterval();
}

void Song::displayMasterTransposeInterval() {
	etl::string<40> popupMsg;

	popupMsg.append("Transpose Interval: \n");
	if (masterTransposeInterval == 0) {
		popupMsg.append("Encoder");
	}
	else {
		std::array<char, 12> digits{};
		popupMsg.append(deluge::base::text::format_int(digits, masterTransposeInterval).data());
		popupMsg.append(" Semitones");
	}
	deluge::base::notify::notice(std::string_view(popupMsg));
}

ModelStackWithThreeMainThings* Song::setupModelStackWithSongAsTimelineCounter(void* memory) {
	return setupModelStackWithThreeMainThingsButNoNoteRow(memory, this, &live.master_channel, this, &paramManager);
}

ModelStackWithTimelineCounter* Song::setupModelStackWithCurrentClip(void* memory) {
	return setupModelStackWithTimelineCounter(memory, this, runtimeView.currentClip);
}

ModelStackWithThreeMainThings* Song::addToModelStack(ModelStack* modelStack) {
	return modelStack->addTimelineCounter(this)->addOtherTwoThingsButNoNoteRow(&live.master_channel, &paramManager);
}

void Song::updateBPMFromAutomation() {
	// There seems to be a param manager bug where it occasionally reports unautomated params as 0 so just ignore
	// that
	// What plays: the song's track player where it plays the song's params
	const deluge::players::ManagerReads manager{currentSong->paramManager};
	int32_t currentTempo =
	    currentSong->reads(manager).unpatched(deluge::bridge::unpatchedIndex(deluge::host::chains::param::kTempo));
	if (currentTempo && currentTempo != intBPM) {
		// The clock alone: automation plays, the set tempo stays as set
		playbackHandler.play_automated_tempo(
		    tick_big_of(samplesPerTimerTickAt(static_cast<float>(currentTempo) / 100)));
		intBPM = currentTempo;
	}
}

//    for (Output* output = firstOutput; output; output = output->next) {
