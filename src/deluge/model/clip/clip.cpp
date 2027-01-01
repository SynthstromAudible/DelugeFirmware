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

#include "model/clip/clip.h"
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_follow.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_view.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/params/staged_repeat.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/doc_clip_fields.h"
#include "project/edit_keep_alive.h"
#include "project/launch_style.h"
#include "project/main_keys.h"
#include "project/mapping_table.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "storage/save/view_record.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/notify.h"
#include "util/outcome.h"
#include "util/render_model_writes.h"
import std.compat;
import deluge.base.contract;
import deluge.serialization.value;

using namespace deluge::site::literals;

using namespace deluge;

namespace params = deluge::modulation::params;

uint32_t loopRecordingCandidateRecentnessNextValue = 1;

Clip::Clip(ClipType newType, Song& song, uint32_t loadedId) : type(newType) {
	// Use the loaded file id when known (id-first construction), else mint from the per-song counter. Bind the DOM
	// structure record under that id in the ctor: docClip_ is authoritative and never null, so the clip works
	// immediately.
	if (loadedId == 0) {
		deluge::note_model_write(deluge::ModelWriteSite::TOPOLOGY_MINT);
	}
	id_ = loadedId != 0 ? loadedId : song.generateNewClipId();
	docClip_ = &song.project.getOrCreateDocClip({.clip_id = id_});
	topology_ = &song.project.topology;
	model_ = &song.project;
	soloingInSessionMode = false;
	armState = ArmState::OFF;
	activeIfNoSolo = true;
	activeIfNoSoloBeforeStemExport = activeIfNoSolo;
	exportStem = false;
	wasActiveBefore = false; // Want to set this default in case a Clip was created during playback

	setSection(0);
	output = nullptr;
	beingRecordedFromClip = nullptr;
	isPendingOverdub = false;
	isUnfinishedAutoOverdub = false;
	setColourOffset(-60);
	overdubNature = OverDubType::Normal;
	originalLength = 0;
	armedForRecording = true;
	setLaunchStyle(LaunchStyle::DEFAULT);
	// A record reused under this id starts as a new clip's: no name, forward, holding no values of its own.
	update_fields([](deluge::project::DocClipFields& own) {
		own.name.clear();
		own.sequence_direction = SequenceDirection::FORWARD;
		own.values = {};
	});
	fillEventAtTickCount = 0;
	if (type != ClipType::AUDIO) {
		// Bound and unlisted: the render cannot reach the clip yet. An audio clip's ctor gives it once its record is
		// made
		deluge::model::give_view(*this);
	}

	// initialize automation clip view variables
	onAutomationClipView = false;
	lastSelectedParamShortcutX = kNoSelection;
	lastSelectedParamShortcutY = kNoSelection;
	lastSelectedParamArrayPosition = 0;
	lastSelectedOutputType = OutputType::NONE;
	lastSelectedPatchSource = PatchSource::None;
	// end initialize of automation clip view variables

	sequenceDirectionMode = SequenceDirection::FORWARD;
}

namespace {
/// Clips destroyed while a reference the render reads between blocks still pointed at them. Always on; relaxed,
/// because it is evidence, not synchronisation: a Clip may be destroyed on one tier while the count is read on another.
std::atomic<int32_t> g_clipsDestroyedWhileReferenced{0};

/// Whether @p output is in @p song's main or hibernating list. Compares pointers only, so an output already freed is
/// never dereferenced.
bool outputIsInSong(Song const& song, Output const* output) {
	for (Output const* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	for (Output const* o : song.live.parked.parked()) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

/// Whether anything the render reads between blocks still points at @p clip: the current song's currentClip or
/// syncScalingClip, another of its clips' beingRecordedFromClip, or the activeClip of an output the current song still
/// holds. Only the current song is looked at: the render reaches clips through currentSong alone.
bool renderStillReferences(Clip* clip) {
	if (currentSong == nullptr) {
		return false;
	}
	if (currentSong->getCurrentClip() == clip || currentSong->live.sync_scaling_clip == clip) {
		return true;
	}
	for (ClipArray const* array :
	     {&currentSong->live.clips.session_clips, &currentSong->live.clips.arrangement_only_clips}) {
		for (Clip const* other : *array) {
			if (other != clip && other->beingRecordedFromClip == clip) {
				return true;
			}
		}
	}
	for (Clip const* other : deluge::channel::pending_made_clips(*currentSong)) {
		if (other != clip && other->beingRecordedFromClip == clip) {
			return true;
		}
	}
	return clip->output != nullptr && outputIsInSong(*currentSong, clip->output)
	       && clip->output->getActiveClip() == clip;
}
} // namespace

int32_t Clip::clipsDestroyedWhileReferenced() {
	return g_clipsDestroyedWhileReferenced.load(std::memory_order_relaxed);
}

Clip::~Clip() {
	// A deleted clip reaches here through AudioEngine::retire(), after the render let go of everything it held of it,
	// or from ~Song(), once the whole song is unreachable (currentSong is null or already another song). Either way
	// nothing the render reads may still point here.
	if (renderStillReferences(this)) {
		g_clipsDestroyedWhileReferenced.fetch_add(1, std::memory_order_relaxed);
	}
#if ALPHA_OR_BETA_VERSION
	deluge::contract::check(!(currentSong != nullptr && currentSong->getCurrentClip() == this), "E471"_f);
#endif
	// AudioEngine::retire() already took a deleted clip out of MIDI follow's held-note table; this covers the clips
	// destroyed without a retire (discarded during creation, a song torn down whole).
	midiFollow.removeClip(this);
	// Drop this clip's DOM structural record so the tree store doesn't accumulate dead entries. Guarded on
	// the record being currentSong's: a whole song is torn down with currentSong null or already another song (whose
	// clip ids may collide with this one's), and its entire project (clip_structure included) goes with it, so no
	// per-clip removal is needed then. An undoable delete keeps the Clip object alive in its
	// consequence, so ~Clip — hence this removal — runs only when the clip is genuinely gone (the DocClip survives
	// across undo/redo, matching the object).
	if (currentSong && isDomBound()) {
		std::optional<deluge::project::ClipAddress> addr = deluge::edits::clipAddressFor(*this);
		if (addr && currentSong->project.resolveClip(*addr) == docClip_) {
			currentSong->project.removeDocClip(*addr);
		}
	}
}

// This is more exhaustive than copyBasicsFrom(), and is designed to be used *between* different Clip types, just for
// the things which Clips have in common
void Clip::cloneFrom(Clip const* otherClip) {
	Clip::copyBasicsFrom(otherClip);
	soloingInSessionMode = otherClip->soloingInSessionMode;
	setArmState(otherClip->armState);
	activeIfNoSolo = otherClip->activeIfNoSolo;
	wasActiveBefore = otherClip->wasActiveBefore;
	muteMIDICommand = otherClip->muteMIDICommand;
	lastProcessedPos = otherClip->lastProcessedPos;
	repeatCount = otherClip->repeatCount;
	armedForRecording = otherClip->armedForRecording;
	setLaunchStyle(otherClip->launchStyle());
}

static_assert(Clip::kClipParamsKey == deluge::project::kClipParamsKey);

deluge::project::DocClipFields& Clip::write_fields() {
	if (deluge::memory::onRenderTier()) {
		deluge::note_model_write(deluge::ModelWriteSite::CLIP_FIELDS);
	}
	else if (model_ != nullptr) {
		model_->note_clip_fields(deluge::project::ClipId{id_}, deluge::edits::recorder());
	}
	return docClip_->fields;
}

void Clip::make_render_take(int32_t length) {
	// The writes setSection() and setLoopLength() would count, without write_fields()'s interaction-tier noting
	deluge::project::DocClipFields& fields = docClip_->fields;
	if (fields.section != 255) {
		deluge::note_model_write(deluge::ModelWriteSite::CLIP_FIELDS);
		fields.section = 255;
	}
	played_view_.section = 255; // the render's own write: it plays what it wrote
	note_render_view_write(RenderViewWrite::Section);
	deluge::note_model_write(deluge::ModelWriteSite::CLIP_LENGTH);
	if (length != fields.loop_length) {
		timedMainKeysStale_ = true; // main's lanes were timed against the old length: forgotten at the next save
		deluge::note_model_write(deluge::ModelWriteSite::CLIP_FIELDS);
		fields.loop_length = length;
	}
	played_view_.loop_length = length;
	note_render_view_write(RenderViewWrite::LoopLength);
	play_record_length();
}

void Clip::land_extend(int32_t length) {
	if (length != fields().loop_length) {
		timedMainKeysStale_ = true; // main's lanes were timed against the old length: forgotten at the next save
		write_fields().loop_length = length;
	}
	// The render may have reached a further loop end since: it plays on to that, which a later drain writes. Else
	// it plays on to the extend until it takes the view holding it
	const AudioExcludedSection section;
	if (playback_length() == length) {
		play_record_length();
	}
}

void Clip::play_record_length() {
	if (deluge::memory::onRenderTier()) {
		std::atomic_ref{playback_length_}.store(0, std::memory_order_relaxed);
		std::atomic_ref{edited_length_}.store(kNoEditedLength, std::memory_order_relaxed);
		return;
	}
	if (playback_length() == 0) {
		return;
	}
	std::atomic_ref{edited_length_}.store(fields().loop_length, std::memory_order_relaxed);
	if (model_ != nullptr) {
		model_->clip_changed(deluge::project::ClipId{id_}); // a view holding the length reaches the render
	}
}

void Clip::take_view(const deluge::model::ClipView& view, uint32_t render_writes) noexcept {
	const deluge::model::ClipView played = played_view_;
	played_view_ = view;
	if (const uint32_t now = render_view_writes(); now != render_writes) {
		// A value the render wrote since the view was built is newer than the view's: it keeps its own
		const auto wrote = [&](RenderViewWrite value) {
			const uint32_t shift = 8U * std::to_underlying(value);
			return ((now >> shift) & 0xFFU) != ((render_writes >> shift) & 0xFFU);
		};
		if (wrote(RenderViewWrite::Given)) {
			played_view_ = played; // given off the render after the view was built: the given view is newer
		}
		if (wrote(RenderViewWrite::LoopLength)) {
			played_view_.loop_length = played.loop_length;
		}
		if (wrote(RenderViewWrite::Section)) {
			played_view_.section = played.section;
		}
		if (wrote(RenderViewWrite::LaunchStyle)) {
			played_view_.launch_style = played.launch_style;
		}
	}
	const int32_t playing = playback_length();
	if (playing == 0) {
		return;
	}
	const int32_t edited = std::atomic_ref{edited_length_}.load(std::memory_order_relaxed);
	if ((edited != kNoEditedLength && played_view_.loop_length == edited) || played_view_.loop_length >= playing) {
		std::atomic_ref{playback_length_}.store(0, std::memory_order_relaxed); // the record's length, taken
		std::atomic_ref{edited_length_}.store(kNoEditedLength, std::memory_order_relaxed);
	}
}

namespace {
/// [render] -> [interaction] The render's writes of any clip's view since boot (model::render_view_writes_total()).
std::atomic<uint32_t> g_render_view_writes{0};
} // namespace

void Clip::count_view_write(RenderViewWrite value) noexcept {
	const uint32_t shift = 8U * std::to_underlying(value);
	const std::atomic_ref writes{render_view_writes_};
	uint32_t seen = writes.load(std::memory_order_relaxed);
	while (!writes.compare_exchange_weak(seen, (seen & ~(0xFFU << shift)) | ((((seen >> shift) + 1U) & 0xFFU) << shift),
	                                     std::memory_order_release, std::memory_order_relaxed)) {}
}

void Clip::note_render_view_write(RenderViewWrite value) noexcept {
	count_view_write(value);
	g_render_view_writes.fetch_add(1, std::memory_order_release);
}

void Clip::set_given_view(const deluge::model::ClipView& view) noexcept {
	played_view_ = view;
	count_view_write(RenderViewWrite::Given);
}

void Clip::forgetTimedMainKeys() {
	deluge::project::drop_positional_at(docClip_->extras, deluge::project::MainKeyHome::Params, kClipParamsKey);
	timedMainKeysStale_ = false;
}

void Clip::forgetStaleTimedMainKeys() {
	if (timedMainKeysStale_) {
		forgetTimedMainKeys();
	}
}

void Clip::copyMainKeysFrom(const Clip& other) {
	docClip_->extras.erase(kClipParamsKey);
	for (const auto& [key, value] : other.docClip_->extras.entries()) {
		if (key == kClipParamsKey) {
			docClip_->extras.keep(key, value);
		}
	}
	timedMainKeysStale_ = other.timedMainKeysStale_;
}

void Clip::copyBasicsFrom(Clip const* otherClip) {
	deluge::note_model_write(deluge::ModelWriteSite::CLIP_BASICS);
	// On the tick (Session::doLaunch's pending overdub) the setters write the render's view too: it plays the copy at
	// once
	setLoopLength(otherClip->loopLength());
	setColourOffset(otherClip->colourOffset());
	// modKnobMode = otherClip->modKnobMode;
	setSection(otherClip->section());
	setLaunchStyle(otherClip->launchStyle());
	onAutomationClipView = otherClip->onAutomationClipView;
}

const deluge::project::DocClipFields& Clip::fields_to_write() const {
	if (deluge::memory::onRenderTier()) {
		const deluge::RenderReadProbe probe;
		return fields();
	}
	return fields();
}

void Clip::setupForRecordingAsAutoOverdub(Clip* existingClip, Song* song, OverDubType newOverdubNature) {
	copyBasicsFrom(existingClip);

	uint32_t newLength = existingClip->loopLength();

	if (newOverdubNature != OverDubType::ContinuousLayering) {
		uint32_t currentScreenLength = currentSong->persistentView.xZoom[NAVIGATION_CLIP] << kDisplayWidthMagnitude;

		// If new length is a multiple of screen length, just use screen length
		if ((newLength % currentScreenLength) == 0) {
			newLength = currentScreenLength;
		}
	}

	setLoopLength(originalLength = newLength);

	soloingInSessionMode = existingClip->soloingInSessionMode;
	setArmState(ArmState::ON_NORMAL);
	activeIfNoSolo = false;
	wasActiveBefore = false;
	isPendingOverdub = true;
	isUnfinishedAutoOverdub = true;
}

void Clip::setArmState(ArmState state) {
	if (armState == state) {
		return;
	}
	armState = state;
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipArming);
}

bool Clip::cancelAnyArming() {
	if (armState != ArmState::OFF) {
		setArmState(ArmState::OFF);
		return true;
	}
	return false;
}

int32_t Clip::getMaxZoom() {
	int32_t maxLength = getMaxLength();
	uint32_t thisLength = kDisplayWidth * 3;
	while (thisLength < maxLength) {
		thisLength <<= 1;
	}
	return thisLength >> kDisplayWidthMagnitude;
}

uint32_t Clip::getLivePos() const {
	int32_t currentPosHere = lastProcessedPos;

	int32_t numSwungTicksInSinceLastActioned = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	if (currentlyPlayingReversed) {
		numSwungTicksInSinceLastActioned = -numSwungTicksInSinceLastActioned;
	}

	int32_t livePos = currentPosHere + numSwungTicksInSinceLastActioned;
	if (livePos < 0) {
		livePos += loopLength(); // Could happen if reversing and currentPosHere is 0.
	}

	return livePos;
}

uint32_t Clip::getActualCurrentPosAsIfPlayingInForwardDirection() {
	int32_t actualPos = lastProcessedPos;

	int32_t numSwungTicksInSinceLastActioned = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	if (currentlyPlayingReversed) {
		actualPos = loopLength() - actualPos;
	}

	actualPos += numSwungTicksInSinceLastActioned;

	return actualPos;
}

int32_t Clip::getCurrentPosAsIfPlayingInForwardDirection() {
	int32_t posToReturn = lastProcessedPos;

	if (currentlyPlayingReversed) {
		posToReturn = loopLength() - posToReturn;
	}

	return posToReturn;
}

int32_t Clip::getLastProcessedPos() const {
	return lastProcessedPos;
}

Clip* Clip::getClipBeingRecordedFrom() {
	if (beingRecordedFromClip) {
		return beingRecordedFromClip;
	}
	else {
		return this;
	}
}

namespace deluge::model {

ClipView view_of(const Clip& clip) {
	const project::DocClipFields& fields = clip.fields();
	ClipView view{.loop_length = fields.loop_length, .section = fields.section, .launch_style = fields.launch_style};
	if (clip.type == ClipType::AUDIO) {
		// None while the audio clip's own ctor has yet to make it: that ctor gives the view again once it has
		if (const project::DocAudioClip* record = static_cast<const AudioClip&>(clip).doc()) {
			view.attack = record->attack;
			view.voice_priority = record->voice_priority;
		}
	}
	return view;
}

void give_view(Clip& clip) {
	if (memory::onRenderTier()) {
		// A clip the render made or took as it begins playing it: its records are its own
		const RenderReadProbe probe;
		clip.set_played_view(view_of(clip));
		return; // the interaction tier's newest view comes with the clip's listing
	}
	const ClipView view = view_of(clip);
	clip.set_given_view(view);
	clip.set_newest_view(view);
	clip.set_staged_render_view_writes(clip.render_view_writes());
}

uint32_t render_view_writes_total() noexcept {
	return g_render_view_writes.load(std::memory_order_acquire);
}

} // namespace deluge::model

bool Clip::isArrangementOnlyClip() const {
	return (section() == 255);
}

bool Clip::isActiveOnOutput() {
	return (output->getActiveClip() == this);
}

// Note: it's now the caller's job to increment currentPos before calling this! But we check here whether it's looped
// and needs setting back to "0". We may change the TimelineCounter in the modelStack if new Clip got created.
void Clip::processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t ticksSinceLast) {

	// Firstly, a bit of stuff that has to be dealt with ideally before calling posReachedEnd(), and definitely before
	// we think about pingponging while in reverse. The consequence of not doing this is only apparent in one special
	// case, where a NoteRow contains just one tail-less sound (e.g. kick sample) right on beat "0". Pingponging breaks
	// in such a case. Reason being, when coming back from right to left, lastProcessedPos keeps going into the
	// negative, because there are no events, and eventually reaches -loopLength() when we get here. We need to have our
	// wrapping-negative-lastProcessedPos-to-positive code here at the start, so it can be correctly wrapped up to
	// exactly 0 - because various places below check if lastProcessedPos == 0.
	if (currentlyPlayingReversed) {
		// So yeah, if actually got left of zero, it's time to loop/wrap. Normally this wouldn't happen if pingponging
		// because direction changes right when we hit zero. Except the case discussed above, where actually our getting
		// left of 0 is something that happens when we start moving in reverse, regardless of whether it happened as
		// part of a pingpong.
		if (lastProcessedPos < 0) {

			// But in some cases, we might have got here and still need to pingpong (if length changed or something?),
			// so go check that. Actually wait, don't, because doing one normal pingpong from forward to reverse will
			// put us in this position, and we don't want to do a second pingpong right after, or else there's
			// effectively no proper pingpong! if (sequenceDirectionMode == SequenceDirection::PINGPONG) goto
			// doPingpongReversed;

			lastProcessedPos += played_loop_length();
			// repeatCount++;
		}
	}

	// If we've reached the end, need to call posReachedEnd() - but that just deals with stuff like extending and
	// appending Clips. It doesn't deal with the wrapping and pingponging stuff that this function is mostly concerned
	// with.
	int32_t endPos = currentlyPlayingReversed ? 0 : played_loop_length();
	if (lastProcessedPos == endPos && repeatCount >= 0) {
		posReachedEnd(modelStack); // This may alter length, changing what happens in the below if statements, which is
		                           // why we can't combine this.
		if (modelStack->getTimelineCounter() != this) {
			return; // Why exactly?
		}
	}

	int32_t ticksTilEnd;
	bool didPingpong = false;

	if (currentlyPlayingReversed) {
		// Normally we do the pingpong when we hit pos 0, so the direction will change and we'll start going right again
		// now, in time for NoteRows and stuff to know the direction as they're processed and predict what notes we're
		// going to hit next etc.
		if (!lastProcessedPos) { // Possibly only just became the case, above.
			repeatCount++;
			if (sequenceDirectionMode == SequenceDirection::PINGPONG) {
				lastProcessedPos = -lastProcessedPos; // In case it did get left of zero.
				currentlyPlayingReversed = !currentlyPlayingReversed;
				pingpongOccurred(modelStack);
				didPingpong = true;
				goto playingForwardNow;
			}
		}

		ticksTilEnd = lastProcessedPos;
		if (!ticksTilEnd) {
			ticksTilEnd = played_loop_length();
		}
	}

	else {
playingForwardNow:
		ticksTilEnd = played_loop_length() - lastProcessedPos;
		if (ticksTilEnd
		    <= 0) { // Yes, note it might not always arrive directly at the end. When (Audio) Clip length is shortened,
			// the lastProcessedPos is altered, but it could be that many swung ticks have actually passed since we last
			// processed, so there might be a big jump forward and we end up past the loop point.

			lastProcessedPos -= played_loop_length();
			repeatCount++;

			if (sequenceDirectionMode == SequenceDirection::PINGPONG) {
				// Normally we'll have hit the exact loop point, meaning lastProcessedPos will have wrapped to 0, above.
				// But just in case we went further, and need to wrap back to somewhere nearish the right-hand edge of
				// the Clip...
				if (lastProcessedPos > 0) {
					lastProcessedPos = played_loop_length() - lastProcessedPos;
				}
				currentlyPlayingReversed = !currentlyPlayingReversed;
				pingpongOccurred(modelStack);
				didPingpong = true;
			}
			ticksTilEnd += played_loop_length(); // Yes, we might not be right at the loop point - see comment above.
		}
	}

	// The players this clip's sets play from. A sound-family instance's player no switch has bound yet is bound now,
	// where it stands
	deluge::players::OwnerPlayers players = output->playersFor(*this);
	const bool soundFamily =
	    output->type == OutputType::SYNTH || output->type == OutputType::KIT || output->type == OutputType::AUDIO;
	if (soundFamily && players.instance == nullptr && output->getActiveClip() == this) {
#if ALPHA_OR_BETA_VERSION
		deluge::players::playerDemandBinds++;
#endif
		output->bindPlayer();
		players = output->playersFor(*this);
	}
	// Stepped where a player has automation to step
	if (players.has_automation()) {
		if (didPingpong) {
			players.pingponged();
		}
		const ModelStackWithThreeMainThings& stepStack =
		    *modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		const bool mayInterpolate = (output->type != OutputType::MIDI_OUT && output->type != OutputType::CV);
		if (const std::optional<int32_t> next = players.advance(deluge::players::advanceAt(
		        stepStack, ticksSinceLast, currentlyPlayingReversed, didPingpong, mayInterpolate))) {
			playbackHandler.swungTicksTilNextEvent = std::min(playbackHandler.swungTicksTilNextEvent, *next);
		}
	}

	// At least make sure we come back at the end of this Clip
	if (ticksTilEnd < playbackHandler.swungTicksTilNextEvent) {
		playbackHandler.swungTicksTilNextEvent = ticksTilEnd;
	}
}

Error Clip::appendClip(ModelStackWithTimelineCounter* /*thisModelStack*/,
                       ModelStackWithTimelineCounter* otherModelStack) {
	Clip* otherClip = (Clip*)otherModelStack->getTimelineCounter();
	setLoopLength(loopLength() + otherClip->loopLength());

	return Error::NONE;
}

RepeatArgs Clip::repeatArgs(const Clip& otherClip, int32_t offset) {
	bool pingpongingGenerally = (otherClip.sequenceDirectionMode == SequenceDirection::PINGPONG);

	bool shouldReverseThisRepeat = (pingpongingGenerally && (((uint32_t)offset / (uint32_t)otherClip.loopLength()) & 1))
	                               || (otherClip.sequenceDirectionMode == SequenceDirection::REVERSE);

	return {.offset = offset,
	        .reverseThisRepeatWithLength = shouldReverseThisRepeat ? otherClip.loopLength() : 0,
	        .pingpongingGenerally = pingpongingGenerally};
}

// Accepts any pos >= -length.
// Virtual function - gets extended by both InstrumentClip and AudioClip. They both invoke this,
// and are also required to call setPosForParamManagers() or do something equivalent - and that "something equivalent"
// allows InstrumentClip to save time by iterating through NoteRows only once.
void Clip::setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos, bool useActualPosForParamManagers) {
	deluge::playback::notePositionWrite();

	// It's a bit complex and maybe not the best way for stuff to work, but newPos may be negative because
	// Session::armClipToStartOrSoloUsingQuantization() subtracts
	// playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick() from it. And this bit of old code here deals with
	// that.
	if (newPos < 0) {
		newPos += loopLength();
		repeatCount = -1;
	}

	else {
		repeatCount = (uint32_t)newPos / (uint32_t)loopLength();
		newPos -= repeatCount * loopLength();
	}

	currentlyPlayingReversed =
	    (sequenceDirectionMode == SequenceDirection::REVERSE // Syncing pingponging with repeatCount is particularly
		                                                     // important for when resuming after
	     || (sequenceDirectionMode == SequenceDirection::PINGPONG
	         && (repeatCount & 1))); // recording a clone of this Clip from session to arranger.

	if (currentlyPlayingReversed) {
		if (newPos) {
			newPos = loopLength() - newPos;
		}
		else {
			repeatCount--; // Cos it's going to get incremented as a side effect of reversed clips starting at pos 0
			               // after which they'll immediately wrap
		}
	}

	lastProcessedPos = newPos;

	expectEvent(); // Remember, this is a virtual function call - extended in InstrumentClip
}

// Returns whether it was actually begun
bool Clip::opportunityToBeginSessionLinearRecording(ModelStackWithTimelineCounter* modelStack, bool* newOutputCreated,
                                                    int32_t buttonPressLatency) {

	*newOutputCreated = false;

	if (playbackHandler.recording != RecordingMode::OFF && wantsToBeginLinearRecording(modelStack->song)) {
		// Its undo is recorded by id where no gesture holds a step: at once on the interaction tier, else at the next
		// job's commit (the render opens no undo step)
		const bool wasPendingOverdub = isPendingOverdub;
		if (isPendingOverdub) {
			*newOutputCreated = cloneOutput(modelStack);
			// The output exists whether or not the recording begins: either way the history cannot undo it (P5-5)
			if (*newOutputCreated) {
				deluge::channel::note_recording_start(*this, deluge::channel::RecordingStart::OVERDUB_NEW_OUTPUT);
			}
		}

		originalLength = loopLength();
		isPendingOverdub = false;

		Error error = beginLinearRecording(modelStack, buttonPressLatency);
		if (error != Error::NONE) {
			deluge::base::notify::notice(error);
			return false;
		}

		if (!*newOutputCreated) {
			deluge::channel::note_recording_start(*this, wasPendingOverdub ? deluge::channel::RecordingStart::OVERDUB
			                                                               : deluge::channel::RecordingStart::CLIP);
		}
		// Its take recorded by the caller on the interaction tier (Session::giveClipOpportunityToBeginLinearRecording),
		// by the next commit on the render
		return true;
	}
	return false;
}

void Clip::setPosForParamManagers(ModelStackWithTimelineCounter* modelStack, bool useLivePos) {

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		uint32_t pos = useLivePos ? getLivePos() : lastProcessedPos;
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.setPlayPos(pos, modelStackWithThreeMainThings, currentlyPlayingReversed);
	}
}

Clip* Clip::getClipToRecordTo() {
	if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
		return output->getActiveClip();
	}
	else {
		return this;
	}
}

// Grabs automated values from current play-pos. To be called after a possible big change made to automation data, e.g.
// after an undo. This is only to be called if playbackHandler.isEitherClockActive().
void Clip::reGetParameterAutomation(ModelStackWithTimelineCounter* modelStack) {

	if (!isActiveOnOutput()) {
		return; // Definitely don't do this if we're not an active Clip!
	}

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		uint32_t actualPos = getLivePos();

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.setPlayPos(actualPos, modelStackWithThreeMainThings, currentlyPlayingReversed);
	}
}

// This gets called on the "unique" copy of the original Clip
Error Clip::resumeOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
                                            ModelStackWithTimelineCounter* modelStackClone) {
	// The original takes back over: its position, the voices and the output's active clip change together, with the
	// render held off.
	deluge::playback::MoveSection section{"Clip::resumeOriginalClipFromThisClone"};

	// Take back control!
	activeIfNoSolo = false;
	beingRecordedFromClip = nullptr; // This now just gets set by endInstancesOfActiveClips()

	Clip* originalClip = (Clip*)modelStackOriginal->getTimelineCounter();
	originalClip->activeIfNoSolo =
	    true; // Must set this before calling setPos, otherwise, ParamManagers won't know to expectEvent()

	// Deliberately leave lastProcessedPos as a pos potentially far beyond the length of the original Clip. setPos()
	// will see this and wrap the position itself - including for individual NoteRows with independent length.
	originalClip->setPos(modelStackOriginal, lastProcessedPos, true);

	transferVoicesToOriginalClipFromThisClone(modelStackOriginal, modelStackClone);

	expectNoFurtherTicks(modelStackClone->song, false);

	originalClip->resumePlayback(modelStackClone, false);

	output->setActiveClip(modelStackOriginal, PgmChangeSend::NEVER);

	return Error::NONE;
}

bool Clip::deleteSoundsWhichWontSound(Song* song) {
	return (output->isSkippingRendering() && !song->isClipActive(this)
	        && !deluge::project::edit_keep_alive().keeps_clip(id()) && this != song->live.sync_scaling_clip);
}

void Clip::beginInstance(Song* /*song*/, int32_t arrangementRecordPos) {
	// The take's instance goes into the output's working copy, closing the one before it there; the store has it at the
	// next commit
	(void)deluge::channel::begin_take_instance(*output, *this, arrangementRecordPos, loopLength());
}

void Clip::endInstance(int32_t arrangementRecordPos, bool evenIfOtherClip) {
	// evenIfOtherClip: called on the wrong Clip (same Instrument) when getClipToRecordTo() returns another because the
	// output's activeClip already changed in the same launch
	deluge::channel::end_take_instance(*output, *this, arrangementRecordPos, evenIfOtherClip);
	beingRecordedFromClip = nullptr;
}

// Returns error code
// This whole function is virtual and overridden in (and sometimes called from) InstrumentClip, so don't worry about
// MIDI / CV cases - they're dealt with there
Error Clip::undoDetachmentFromOutput(ModelStackWithTimelineCounter* modelStack) {

	const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);

	bool success = deluge::bridge::take_parked(*modelStack->song, output, *this, paramManager);

	if (!success) {
		if (ALPHA_OR_BETA_VERSION) {
			deluge::contract::fail("E245"_f);
		}
		return Error::BUG;
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(owner, &paramManager);

	paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings, false);

	return Error::NONE;
}

// ----- TimelineCounter implementation -------

int32_t Clip::getLoopLength() const {
	// If being recorded, it's auto extending, so won't loop
	if (false && beingRecordedFromClip) {
		return 2147483647;

		// Or, normal case
	}
	else {
		return loopLength();
	}
}

bool Clip::isPlayingAutomationNow() const {
	return (currentSong->isClipActive(this)
	        || (beingRecordedFromClip && currentSong->isClipActive(beingRecordedFromClip)));
}

bool Clip::backtrackingCouldLoopBackToEnd() const {
	return (repeatCount > 0);
}

int32_t Clip::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const {
	return currentPlaybackMode->getPosAtWhichClipWillCut(modelStack);
}

void Clip::getSuggestedParamManager(Clip* newClip, ParamManagerForTimeline** suggestedParamManager, Sound* sound) {
	*suggestedParamManager = &newClip->paramManager;
}

TimelineCounter* Clip::getTimelineCounterToRecordTo() {
	return getClipToRecordTo();
}

ActiveModOwner Clip::getActiveModOwner(bool /*song_or_arranger_root*/) {
	return {.timeline = this, .owner = deluge::model::owner_of(*output)};
}

void Clip::expectEvent() {
	playbackHandler.expectEvent();
}

void Clip::writeToFile(Serializer& writer, Song* song) {

	char const* xmlTag = getXMLTag();

	writer.writeOpeningTagBeginning(xmlTag, true);

	// Stable per-song id (see Clip::id). Written in the non-virtual wrapper so it's emitted exactly once for both clip
	// subtypes. Always set at construction, so no lazy mint here.
	writer.writeAttribute("id", id());

	writeDataToFile(writer, song);

	Clip::writeMidiCommandsToFile(writer, song);

	writer.writeClosingTag(xmlTag, true, true);
}

void Clip::writeDataToFile(Serializer& writer, Song* song) {

	writer.writeAttribute("isPlaying", activeIfNoSolo);
	writer.writeAttribute("isSoloing", soloingInSessionMode);
	writer.writeAttribute("isArmedForRecording", armedForRecording);
	writer.writeAttribute("length", loopLength());
	if (fields().sequence_direction != SequenceDirection::FORWARD) {
		writer.writeAttribute("sequenceDirection", deluge::project::to_string(fields().sequence_direction).data());
	}
	writer.writeAttribute("colourOffset", colourOffset());
	if (section() != 255) {
		writer.writeAttribute("section", section());
	}

	// writer.writeTag("activeModFunction", modKnobMode);

	if (getCurrentClip() == this) {
		// With no root view (a save made off the device, e.g. the upgrader's), the view the song was loaded in
		const std::optional<bool> clip_view_root = deluge::storage::save::saved_view().clip_view_root;
		if (clip_view_root.value_or(song->runtimeView.inClipMinderViewOnLoad)) {
			writer.writeAttribute("beingEdited", 1);
		}
		else {
			writer.writeAttribute("selected", 1);
		}
	}
	if (song->settings().sync_scaling.clip_id == id()) {
		writer.writeAttribute("isSyncScaleClip", 1);
	}
	if (launchStyle() != LaunchStyle::DEFAULT) {
		writer.writeAttribute("launchStyle", deluge::project::to_string(launchStyle()).data());
	}
}

void Clip::writeMidiCommandsToFile(Serializer& writer, Song* song) {
	const deluge::project::Mapping* mute = song->project.mappings.find(deluge::project::ClipMuteTarget{id()});
	if (mute != nullptr) {
		deluge::bridge::write_command(writer, "muteMidiCommand", mute->source, MIDI_MESSAGE_NOTE);
	}
}

// Every base-clip tag -- the shell (id/section/colourOffset/launchStyle/length), the plain attributes +
// selection/sync hints, and the nested muteMidiCommand -- is read in Song::readClipsFromFile. Unrecognized tags in
// the subclass readFromFile loops fall straight through to reader.exitTag().

// Reads the pure per-type view-state from the clip's Value node: the fields below have no construction/song
// coupling, so readClipsFromFile calls this right after construction and the subclass readFromFile loops do not
// handle them. Base reads the fields shared by both clip types.
void Clip::readShellFromTree(const deluge::serialization::Value& clipNode) {
	using deluge::serialization::Value;
	if (const Value* n = clipNode.find("onAutomationInstrumentClipView")) {
		onAutomationClipView = stringToInt(n->str().c_str());
	}
	int32_t fileKind = 0;
	int32_t fileId = -1;
	if (const Value* n = clipNode.find(deluge::bridge::kSelectionIdAttribute)) {
		fileId = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find(deluge::bridge::kSelectionKindAttribute)) {
		fileKind = stringToInt(n->str().c_str());
	}
	selectedParam = deluge::bridge::clipSelectionOfFile(fileKind, fileId);
	if (const Value* n = clipNode.find("lastSelectedParamShortcutX")) {
		lastSelectedParamShortcutX = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("lastSelectedParamShortcutY")) {
		lastSelectedParamShortcutY = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("lastSelectedParamArrayPosition")) {
		lastSelectedParamArrayPosition = stringToInt(n->str().c_str());
	}
}

void Clip::prepareForDestruction(ModelStackWithTimelineCounter* modelStack,
                                 InstrumentRemoval instrumentRemovalInstruction) {

	Output* oldOutput =
	    output; // There won't be an Instrument if the song is being deleted because it wasn't completely loaded

	modelStack->song->deleteBackedUpParamManagersForClip(this);

	if (output) {

		if (isActiveOnOutput() && playbackHandler.isEitherClockActive()) {
			expectNoFurtherTicks(modelStack->song); // Still necessary? Actually maybe... I can see that this would at
			                                        // least cause an AudioClip to abortRecording()...
		}

		detachFromOutput(modelStack, false);
	}

	if (oldOutput) { // One case where there won't be an Output is if the song is being deleted because it wasn't able
	                 // to be completely loaded

		if (instrumentRemovalInstruction == InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED) {
			modelStack->song->deleteOrHibernateOutputIfNoClips(oldOutput);
		}

		else if (instrumentRemovalInstruction == InstrumentRemoval::DELETE) {
			modelStack->song->deleteOutputThatIsInMainList(oldOutput);
		}
	}
}

void Clip::notify_content_changed() {
	using namespace deluge::base::notify;
	const int32_t i = currentSong ? currentSong->live.clips.session_clips.getIndexForClip(this) : -1;
	if (i >= 0) {
		raise_clip(Dirty::ClipContent, static_cast<uint16_t>(i));
	}
	else {
		// Arrangement-only (or not-yet-added) clip: no session index to name, so the coarse bit.
		raise(Dirty::ClipContent);
	}
}

// Virtual function, extended by InstrumentClip.
void Clip::posReachedEnd(ModelStackWithTimelineCounter* modelStack) {
	// If linear recording (which means it must be a loop / session playback if we reached the end)
	if (getCurrentlyRecordingLinearly()) {

		// If they exited recording mode (as in the illuminated RECORD button), don't auto extend
		if (playbackHandler.recording == RecordingMode::OFF) {
			finishLinearRecording(modelStack);
		}

		// Otherwise, do auto extend
		else {

			// The render plays on to the new length; the drain writes it into the record, in the take's step
			const int32_t length = loopLength() + originalLength;
			extend_playback(length);

			// Whichever view is showing this Clip needs to re-render, not just SessionView - e.g. in a clip view, the
			// area drawn as being past the end of the Clip just shrank.
			notify_content_changed();

			deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::CLIP_EXTENDED,
			                                        .clip = deluge::project::ClipId{id()},
			                                        .new_length = static_cast<uint32_t>(length)});
		}
	}
}

// Caller must call resumePlayback on this Clip, unless you have a good reason not to.
void Clip::lengthChanged(ModelStackWithTimelineCounter* modelStack, int32_t oldLength) {

	if (loopLength() < oldLength) {
		if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
			paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings);
		}

		// If current pos is after the new length, have to wrap that!
		if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
			if (lastProcessedPos >= loopLength()) {
				int32_t extraLengthsDone = (uint32_t)lastProcessedPos / (uint32_t)loopLength();
				lastProcessedPos -= loopLength() * extraLengthsDone;
				repeatCount += extraLengthsDone;
			}
			expectEvent();
		}
	}
}

void Clip::outputChanged(ModelStackWithTimelineCounter* modelStack, Output* newOutput) {

	// If we're currently playing and this Clip is active, we need to make it the Instrument's activeClip
	if (playbackHandler.playbackState && modelStack->song->isClipActive(this)) {
yesMakeItActive:
		newOutput->setActiveClip(modelStack);
	}

	else {
		// In any case, we want the newInstrument to have an activeClip, and if it doesn't yet have one, the supplied
		// Clip makes a perfect candidate
		if (!newOutput->getActiveClip()) {
			goto yesMakeItActive;
		}
	}
}

namespace {
/// Whether the model holds lanes for @p clip on @p output: what main's exact backup was.
bool holdsOwnLanes(Song& song, Output& output, Clip& clip) {
	const std::optional<deluge::bridge::ParamOwnerKey> key = deluge::bridge::tree_key_for(&output, &clip);
	return key && deluge::bridge::read_tree_slot(song.project, *key) != nullptr;
}
} // namespace

// Obviously don't call this for MIDI clips!
Error Clip::solicitParamManager(Song* song, ParamManager* newParamManager, Clip* favourClipForCloningParamManager) {

	// Occasionally, like for AudioClips changing their Output, they will actually have a paramManager already, so
	// everything's fine and we can return
	if (paramManager.containsAnyMainParamCollections()) {
		return Error::NONE;
	}

	if (newParamManager) {
		// A manager made for this clip (a default, a preset's): it becomes the clip's, and its lanes the model's
		paramManager.receive(*newParamManager);
		deluge::bridge::bind_clip_to_tree(song->project, *this);
	}

	if (!paramManager.containsAnyMainParamCollections()) {

		const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);

		// If they're offering a Clip to just clone the ParamManager from...
		if (favourClipForCloningParamManager) {

			// Let's first just see if there already was a *perfect* backed-up one for this *exact* Clip, that we could
			// just have. If so, great, we're done.
			if (holdsOwnLanes(*song, *output, *this)
			    && deluge::bridge::take_parked(*song, output, *this, paramManager)) {
trimFoundParamManager:
				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    setupModelStackWithThreeMainThingsButNoNoteRow(modelStackMemory, song, owner, this, &paramManager);
				paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings,
				                          false); // oldLength actually has no consequence anyway
				return Error::NONE;
			}

			// Ok, still here, let's do that cloning
			paramManager.cloneParamCollectionsFrom(&favourClipForCloningParamManager->paramManager, false, true);
			// That might not work if there was insufficient RAM - very unlikely - but we'll still try the other options
			// below
		}

		// If there wasn't one...
		if (!paramManager.containsAnyMainParamCollections()) {

			bool success = deluge::bridge::take_parked(*song, output, *this, paramManager);

			if (success) {
				goto trimFoundParamManager;
			}

			// Still no ParamManager, so copy it from another Clip
			Clip* otherClip = song->getClipWithOutput(output, false, this); // Exclude self
			if (otherClip) {

				Error error = paramManager.cloneParamCollectionsFrom(&otherClip->paramManager, false, true);

				deluge::contract::check(error == Error::NONE, "E050"_f);
			}
			// Unless I've done something wrong, there *has* to be another Clip if the Output didn't have a backed-up
			// ParamManager. But, just in case
			else {
				deluge::contract::fail("E051"_f);
			}
		}
	}

	return Error::NONE;
}

void Clip::clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
                 bool clearSequenceAndMPE) {
	// the following code iterates through all param collections and clears automation and MPE separately
	// automation only gets cleared if clearAutomation is true
	// MPE only gets cleared if clearSequenceAndMPE is true
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager.summaries;

		int32_t i = 0;

		while (summary->paramCollection) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStackWithThreeMainThings->addParamCollection(summary->paramCollection, summary);

			// Special case for MPE only - not even "mono" / Clip-level expression.
			if (i == paramManager.getExpressionParamSetOffset()) {
				if (clearSequenceAndMPE) {
					((ExpressionParamSet*)summary->paramCollection)->deleteAllAutomation(modelStackWithParamCollection);
				}
			}

			// Normal case (non MPE automation)
			else {
				if (clearAutomation) {
					summary->paramCollection->deleteAllAutomation(modelStackWithParamCollection);
				}
			}
			summary++;
			i++;
		}
	}
}

Error Clip::beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) {

	// Outside a clip view the UI makes the clip that's starting linear recording the current one.
	// todo: this should probably only happen if a single clip is recording linearly, but that's not tracked
	// With no host (a render or export with no UI) nothing is a clip view: the clip becomes current at once.
	if (deluge::base::notify::outcome_host_installed()) {
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::TakeBegan, deluge::base::notify::ClipOutcome{id()});
	}
	else {
		modelStack->song->setCurrentClip(this);
	}
	return Error::NONE;
}

bool Clip::wantsToBeginLinearRecording(Song* song) {
	return (armedForRecording && song->live.sync_scaling_clip != this);
}

void Clip::setSequenceDirectionMode(ModelStackWithTimelineCounter* modelStack, SequenceDirection newMode) {
	// The direction and position the render's tick reads, and the resume from them, with the render held off
	deluge::playback::MoveSection section{"Clip::setSequenceDirectionMode"};
	bool reversedBefore = currentlyPlayingReversed;
	setSequenceDirectionModeRaw(newMode);

	if (newMode != SequenceDirection::PINGPONG) {
		currentlyPlayingReversed = (newMode == SequenceDirection::REVERSE);

		if (reversedBefore != currentlyPlayingReversed) {
			lastProcessedPos = loopLength() - lastProcessedPos;
			if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
				resumePlayback(modelStack, true);
			}
		}
	}
}

int32_t Clip::getMaxLength() {
	return loopLength();
}

bool Clip::possiblyCloneForArrangementRecording(ModelStackWithTimelineCounter* modelStack) {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT && playbackHandler.isEitherClockActive()
	    && !isArrangementOnlyClip() && modelStack->song->isClipActive(this)) {

		if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
			modelStack->setTimelineCounter(output->getActiveClip());
		}

		else {

			if (!deluge::channel::has_made_clip_room()) {
				return false;
			}

			// The take's instance, which we expect to have already been made; if there is none (should be impossible),
			// leave everything the same, so at least nothing will crash
			const std::optional<deluge::channel::OpenTakeInstance> open = deluge::channel::open_take_instance(*output);
			if (!open) {
				return false;
			}
			// The repeats' split needs room for its instance: without it the open instance stays as it is
			if (type == ClipType::AUDIO && repeatCount >= 1 && !deluge::channel::has_take_room(*output)) {
				return false;
			}

			if (type == ClipType::AUDIO) {

				// So, we want to create a bunch of repeats. Often there'll be many at the start which just repeat with
				// untouched params, so that can all be one instance

				if (repeatCount >= 1) {
					// The repeats so far end it, and a new instance begins for the repeat we're gonna record some
					// automation on
					deluge::channel::set_open_take_instance(*output, *this, repeatCount * loopLength(), true);
					if (!deluge::channel::begin_take_instance(*output, *this, open->pos + repeatCount * loopLength(),
					                                          0)) {
						return false;
					}
				}
			}

			Error error = clone(modelStack, true); // Puts the cloned Clip into the modelStack. Flattens reversing.
			if (error != Error::NONE) {
				return false;
			}

			Clip* newClip = (Clip*)modelStack->getTimelineCounter();

			newClip->setSection(255);

			int32_t newLength = loopLength();

			if (type == ClipType::INSTRUMENT) {
				newLength *= (repeatCount + 1);
				// Yes, call this even if length is staying the same,  because there might be shorter NoteRows.
				newClip->increaseLengthWithRepeats(modelStack, newLength, IndependentNoteRowLengthIncrease::ROUND_UP,
				                                   true);
				// The take's automation covers its length; each repeat its loop end appends is appended to it at the
				// next commit (deluge::modulation::catchUpArrangementTakes())
				auto* take = static_cast<InstrumentClip*>(newClip);
				take->repeats.paramLength = newClip->loopLength();
				for (NoteRow& row : take->noteRows) {
					row.repeats.paramLength = row.loopLengthIfIndependent();
				}
				take->repeats.source.store(static_cast<InstrumentClip*>(this), std::memory_order_release);
				// Its first repeat ahead, before the model has its rows: a take may begin a tick before its loop end
				deluge::modulation::keepNoteRepeatsAhead(*modelStack->song, *take, *static_cast<InstrumentClip*>(this));
			}

			// Pending until the next commit hands it to the model. Room was checked above; on the interaction tier the
			// render may have taken the last of it since
			if (!deluge::channel::note_made_clip(*newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
			                                     deluge::channel::MadeKind::TAKE)) {
				modelStack->song->deleteClipObject(newClip, false, InstrumentRemoval::NONE);
				modelStack->setTimelineCounter(this);
				return false;
			}

			// The clone takes over from here: where this clip has played to, the clip instance, the voice and the
			// output's active clip change together, with the render held off.
			deluge::playback::MoveSection section{"Clip::possiblyCloneForArrangementRecording"};

			expectNoFurtherTicks(modelStack->song, false); // Don't sound

			deluge::channel::set_open_take_instance(*output, *newClip, newLength, false);

			newClip->activeIfNoSolo =
			    true; // Must set this before calling setPos, otherwise, ParamManagers won't know to expectEvent()

			// Sort out new play-pos. Must "flatten" reversing.
			int32_t newPlayPos = lastProcessedPos;
			if (currentlyPlayingReversed) {
				newPlayPos = -newPlayPos;
				if (newPlayPos < 0) {
					newPlayPos += loopLength();
				}
			}
			if (type == ClipType::INSTRUMENT) {
				newPlayPos += repeatCount * loopLength();
			}
			newClip->setPos(modelStack, newPlayPos, true);
			newClip->resumePlayback(modelStack, false); // Don't sound

			if (type == ClipType::AUDIO) {
				((AudioClip*)newClip)->voiceSample = ((AudioClip*)this)->voiceSample;
				((AudioClip*)this)->voiceSample = nullptr;
			}

			newClip->activeIfNoSolo = false; // And now, we want it to actually be false
			newClip->beingRecordedFromClip = this;
			output->setActiveClip(modelStack, PgmChangeSend::NEVER);
		}
		if (!deluge::memory::onRenderTier()) {
			// made by a gesture (the take's clip, made active above): the model has it at once
			deluge::channel::hand_in_made_clips(*modelStack->song, output->getActiveClip());
		}

		return true;
	}

	return false;
}

void Clip::incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks) {
	if (currentlyPlayingReversed) {
		numTicks = -numTicks;
	}
	lastProcessedPos += numTicks;
}
void Clip::setupOverdubInPlace(OverDubType type) {
	originalLength = loopLength();
	setArmState(ArmState::ON_TO_RECORD);
	// This is used to indicate a cloned overdub clip that doesn't have anything in it, not overdub in place
	isPendingOverdub = false;
	overdubNature = type;
}
