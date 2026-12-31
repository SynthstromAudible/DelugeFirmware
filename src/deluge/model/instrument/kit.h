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

#pragma once

import std.compat;
import deluge.midi.device;

#include "definitions_cxx.hpp"
#include "model/fx/effects_owner.h"
#include "model/fx/reverb_candidate.h"
#include "model/fx/track_channel.h"
#include "model/instrument/drum_pool.h"
#include "model/instrument/instrument.h"
#include "model/instrument/rendering_drums.h"
#include "model/output.h"
#include "modulation/arpeggiator.h"
#include "processing/players/binding.h"
#include "processing/players/player_block.h"
#include "processing/players/row_player.h"
#include "processing/players/sound_player.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/while_recording.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
import deluge.dsp.core;
class InstrumentClip;
class Drum;
class Sound;
class SoundDrum;
class NoteRow;
class GateDrum;
class ModelStack;
class ModelStackWithNoteRow;
enum class MIDIMatchType;
namespace deluge::model {
void reconcile_kit(::Song& song, ::Kit& kit);
void release_kit_rows(::Song& song, ::Kit& kit);
} // namespace deluge::model
namespace deluge::project {
struct Kit;
}
namespace deluge::model {
deluge::project::Kit* kit_record(::Song& song, const ::Kit& kit);
std::optional<deluge::project::TrackId> seed_kit_rows(::Song& song, const ::Kit& kit);
} // namespace deluge::model

class Kit final : public Instrument {
public:
	Kit();
	/// @brief The track's channel strip: its chain, the chain's settings and its view.
	/// @return The channel.
	[[nodiscard]] deluge::model::TrackChannel& channel() { return channel_; }
	[[nodiscard]] const deluge::model::TrackChannel& channel() const { return channel_; }
	[[nodiscard]] std::optional<deluge::model::EffectsOwner> effectsOwner() { return channel_.asEffectsOwner(); }

	ArpeggiatorForKit arpeggiator;
	ArpeggiatorSettings defaultArpSettings;

	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	void addDrum(Drum* newDrum, Song* adoptSong = nullptr);
	Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) override;
	Drum* getFirstUnassignedDrum(InstrumentClip* clip);
	~Kit() override;
	/// @brief The row whose id is @p id.
	/// @param id A row's id.
	/// @return The row, or nullptr when the kit has none with that id.
	[[nodiscard]] Drum* drumWithId(uint32_t id) const;

	deluge::storage::Walk walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) override;
	void cutAllSound() override;
	void renderOutput(ModelStack* modelStack, std::span<StereoSample> buffer, deluge::dsp::Q<31>* reverbBuffer,
	                  int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
	                  bool isClipActive) override;

	void offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                     uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru) override;
	void receivedCCForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                      MIDIMatchType match, uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru,
	                      Clip* clip);

	void offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                            deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
	                            bool* doingMidiThru) override;
	void receivedPitchBendForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
	                              uint8_t data1, uint8_t data2, MIDIMatchType match, uint8_t channel,
	                              bool* doingMidiThru);
	void receivedPitchBendForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                             deluge::midi::GroupRef from, MIDIMatchType match, uint8_t channel, uint8_t data1,
	                             uint8_t data2, bool* doingMidiThru);

	// drums don't receive other CCs
	void receivedMPEYForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
	                         MIDIMatchType match, uint8_t channel, uint8_t value);

	void offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                             deluge::midi::GroupRef from, int32_t channel, int32_t value, int32_t noteCode,
	                             bool* doingMidiThru) override;

	void receivedAftertouchForDrum(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Drum* thisDrum,
	                               MIDIMatchType match, uint8_t channel, uint8_t value);

	void receivedAftertouchForKit(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                              deluge::midi::GroupRef from, MIDIMatchType match, int32_t channel, int32_t value,
	                              int32_t noteCode, bool* doingMidiThru);

	void offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                       bool on, int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                       bool* doingMidiThru) override;
	void receivedNoteForDrum(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
	                         int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                         bool* doingMidiThru, Drum* thisDrum);
	void receivedNoteForKit(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
	                        int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                        bool* doingMidiThru, InstrumentClip* clip);

	void processParamFromInputMIDIChannel(int32_t cc, int32_t newValue, ModelStackWithTimelineCounter* modelStack,
	                                      deluge::project::WhileRecording whileRecording) override {}

	void beenEdited(bool shouldMoveToEmptySlot = true) override;
	void choke();
	void resyncLFOs(bool reset_state = false) override;
	void removeDrum(Drum* drum);
	Drum* getDrumFromName(std::string_view name, bool onlyIfNoNoteRow = false);
	Error makeDrumNameUnique(std::string* name, int32_t startAtNumber);
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) override;
	void setupPatching(ModelStackWithTimelineCounter* modelStack) override;
	void deleteBackedUpParamManagers(Song* song) override;
	void prepareForHibernationOrDeletion() override;
	int32_t doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) override;
	deluge::storage::Walk walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) override;
	GateDrum* getGateDrumForChannel(int32_t gateChannel);
	void resetDrumTempValues();
	void setupWithoutActiveClip(ModelStack* modelStack) override;
	/// @brief The switch routine for the kit's own player and each sound drum's (see Output::bindPlayer).
	void bindPlayer() override;
	/// @brief The kit's own player's part of the switch routine.
	void bindTrack();
	/// @brief What this output's own chain plays, held for the render.
	[[nodiscard]] deluge::players::TrackPlayer& track_player() { return track_player_; }
	[[nodiscard]] const deluge::players::TrackPlayer* trackPlayer() const override { return &track_player_; }
	/// @brief @p drum's part of the switch routine: bound to its row in the active clip, else its clipless set (none
	///        while the clip has no row for it), its patching from its player.
	void bindDrum(SoundDrum& drum);
	/// @brief The params @p drum plays: its row's in the active clip (on the render, where it plays the clip's rows as
	///        published, its row player's box: model::RowParams); none with an active clip and no row (or no row
	///        player); a sound drum's clipless set with no active clip.
	[[nodiscard]] ParamManagerForTimeline* played_params(Drum& drum) noexcept;
	/// @brief [render] The sound drum's player of the kit row @p row plays as published, where it plays the row's
	///        params; null for any other row.
	[[nodiscard]] deluge::players::Binding* drum_player_of(const deluge::players::RowPlayer& row);
	/// @brief [render] The kit's own player where it plays @p clip's sets, and the clip player.
	[[nodiscard]] deluge::players::OwnerPlayers playersFor(Clip& clip) override;
	/// @brief [render] The row's sound drum's player where it plays @p row's sets, and the clip player's of the row.
	[[nodiscard]] deluge::players::OwnerPlayers playersFor(InstrumentClip& clip, NoteRow& row) override;
	[[nodiscard]] deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best) override;

	bool isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) override;
	bool allowNoteTails(NoteRow* noteRow);
	void stopAnyAuditioning(ModelStack* modelStack) override;
	bool isAnyAuditioningHappening() override;
	/// @brief Starts auditioning lane @p lane: its drum plays through the kit's arpeggiator, unless its row in @p clip
	/// is
	///        droning a sequenced note.
	/// @param song The song.
	/// @param clip The clip the audition plays in, normally the kit's active clip (a clip being recorded into when
	///             that is a clone of it); null when the kit has none.
	/// @param lane The lane.
	/// @param velocity The note's velocity.
	/// @param mpe The note's MPE values, one per expression dimension.
	/// @param from_channel The MIDI channel the note came in on, or MIDI_CHANNEL_NONE.
	void audition_on(Song& song, InstrumentClip* clip, deluge::project::KitRowId lane, int32_t velocity,
	                 const int16_t* mpe, int32_t from_channel = MIDI_CHANNEL_NONE);
	/// @brief Ends auditioning lane @p lane, whether or not it is marked auditioned, so no note is left stuck; a row
	///        in @p clip droning a sequenced note keeps sounding. The note ends at the default lift, whatever lift
	///        ended the audition, as main's `endAuditioningForDrum` ends it.
	/// @param song The song.
	/// @param clip As audition_on's.
	/// @param lane The lane.
	void audition_off(Song& song, InstrumentClip* clip, deluge::project::KitRowId lane);
	void offerBendRangeUpdate(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
	                          int32_t whichBendRange, int32_t bendSemitones) override;

	char const* getXMLTag() override { return "kit"; }

	/// @brief The selected row's drum, or nullptr.
	[[nodiscard]] Drum* selected_drum() const { return selected_drum_; }
	/// @brief Select @p drum's row (nullptr for none): the kit's record holds the selection by the drum's id.
	/// @param drum The drum, one of this kit's, or nullptr.
	void select_drum(Drum* drum);
	/// @brief Posts @p drum as the row the kit's MIDI input selected (the latest wins) and raises
	///        `Dirty::SelectedDrum`; the UI applies it at its next drain. Safe on any tier.
	void post_midi_selection(Drum* drum);
	/// @return The posted drum, clearing the post; nullptr when none.
	[[nodiscard]] Drum* take_midi_selection() { return midi_selection_.exchange(nullptr, std::memory_order_acq_rel); }
	/// @brief The kit's own rows record: its rows while no track's record holds them (a preset read, a hibernating or
	///        replaced kit, a kit with no id), and what a track's record takes them from when the kit joins it.
	[[nodiscard]] const deluge::project::Kit& own_rows() const noexcept { return own_rows_; }
	/// @brief The kit's drum with id @p id, or nullptr.
	[[nodiscard]] Drum* drum(deluge::project::KitRowId id) const noexcept { return pool_.find(id); }
	/// @brief The kit's drums, by id and in no order (a walk that needs none: let-go, teardown).
	[[nodiscard]] const deluge::model::DrumPool& pool() const noexcept { return pool_; }
	/// @brief The kit's rows as they stand, created nowhere (a reader on a hot path or the render): its song's track's
	///        record when one holds them, else the kit's own.
	[[nodiscard]] const deluge::project::Kit& rows_view() const;
	/// @brief The kit's drums in its rows' order (rows_view()), each from the pool.
	[[nodiscard]] deluge::model::RowDrums drums() const { return deluge::model::RowDrums{*this}; }
	/// @brief How many rows the kit has (rows_view()).
	[[nodiscard]] int32_t row_count() const;
	/// @brief [interaction] Calls @p fn(Drum&) for each row's drum, in row order (a row whose drum is not built yet
	///        skipped).
	template <class Fn>
	void for_each_drum(Fn&& fn) {
		for (Drum* drum : drums()) {
			fn(*drum);
		}
	}
	/// @brief [interaction] The drum of the row at @p index, or nullptr past the rows or for a row with none.
	[[nodiscard]] Drum* drum_at(int32_t index) const;
	/// @brief Whether @p drum is one of the kit's. Compares the pointer alone, never reading through it: a drum freed
	///        since a MIDI post named it may be asked about.
	[[nodiscard]] bool holds(const Drum* drum) const noexcept;
	/// @brief [interaction] The place of @p drum's row, or nullopt when the kit holds no row for it.
	[[nodiscard]] std::optional<int32_t> index_of(const Drum* drum) const;
	/// @brief Select the drum the kit's record names, as the drums stand now (after they were rebuilt or reloaded).
	void resolve_selected_drum();
	/// @copydoc Output::projectRecord
	/// The selected drum is the record's; the effects play the record's chain.
	void projectRecord(Song& song) override;

	RenderingDrums renderingDrums; ///< the drums rendering now: the render walks them every block

	Drum* getDrumFromNoteCode(InstrumentClip* clip, int32_t noteCode);

	/// @brief Plays lane @p lane of @p clip through the kit's arpeggiator: a note from outside the engine (a pad, a
	///        MIDI note, the shell host).
	/// @param song The song.
	/// @param clip The clip the lane's row is in.
	/// @param lane The lane.
	/// @param velocity The note's velocity.
	/// @param mpe The note's MPE values, one per expression dimension.
	/// @param from_channel The MIDI channel the note came in on, or MIDI_CHANNEL_NONE.
	/// @param sample_sync_length A sample's stretch length to keep with the note.
	/// @param ticks_late How many ticks late the note starts.
	/// @param samples_late How many samples late the note starts.
	void note_on_pre_arp(Song& song, InstrumentClip& clip, deluge::project::KitRowId lane, int32_t velocity,
	                     const int16_t* mpe, int32_t from_channel = MIDI_CHANNEL_NONE, uint32_t sample_sync_length = 0,
	                     int32_t ticks_late = 0, uint32_t samples_late = 0);
	/// @brief Ends lane @p lane's note in @p clip through the kit's arpeggiator.
	/// @param song The song.
	/// @param clip The clip the lane's row is in.
	/// @param lane The lane.
	/// @param velocity The lift velocity.
	void note_off_pre_arp(Song& song, InstrumentClip& clip, deluge::project::KitRowId lane,
	                      int32_t velocity = kDefaultLiftValue);

	/// @brief The engine's own note-on through the arpeggiator: a row's playback, which holds its stack.
	void noteOnPreKitArp(ModelStackWithThreeMainThings* modelStack, Drum* drum, uint8_t velocity,
	                     int16_t const* mpeValues, int32_t fromMIDIChannel = MIDI_CHANNEL_NONE,
	                     uint32_t sampleSyncLength = 0, int32_t ticksLate = 0, uint32_t samplesLate = 0);
	/// @brief The engine's own note-off through the arpeggiator: a row's playback, which holds its stack.
	void noteOffPreKitArp(ModelStackWithThreeMainThings* modelStack, Drum* drum, int32_t velocity = kDefaultLiftValue);

	/// @brief Brings the kit arpeggiator's held notes up to date with the active clip's rows
	///        (ArpeggiatorForKit::rederive), reading the rows' own drums, as the render does. Every use of the
	///        arpeggiator (a note-on or note-off, the render's and the tick's step) does this first.
	void rederive_arp();
	/// @brief [interaction] @p clip's rows changed (a row deleted, or its drum changed): where it is the active clip,
	///        its held arp notes are derived again from the rows, the render held off, so a note whose row went ends
	///        (the render, which plays the rows as published, cannot tell a row gone from one it has yet to take).
	void rederive_arp_after_rows(const InstrumentClip& clip);

	/// @return The code the kit arpeggiator plays @p drum's row by: on the render, playing the active clip's rows as
	///         published, the row's slot in the clip's player; else its place in the clip's row list. -1: the active
	///         clip has no row for it. Held notes keep their lanes, so a code from either tier is made right again
	///         at the arpeggiator's next use (rederive_arp()).
	/// @param hint A stack whose row may be the drum's (the sequencer's and auditioning's), found without a search.
	[[nodiscard]] int32_t arp_code_of(const Drum& drum, const ModelStackWithNoteRow* hint = nullptr);

private:
	/// What a kit arpeggiator code plays: its row's drum and params, and its model row where the tier walks the rows.
	struct ArpRow {
		Drum* drum;
		ParamManagerForTimeline* params;
		NoteRow* row;
	};
	/// @return The row the code @p code names, as arp_code_of() codes it; none past the rows.
	[[nodiscard]] std::optional<ArpRow> arp_row_at(int32_t code);
	/// @brief Renders the kit's drums into its channel's buffer, each through its own effects.
	/// @param modelStack The kit's model stack; its timeline counter may be null.
	/// @param buffer The channel's buffer, zeroed; the drums add into it.
	/// @param bufferToTransferTo Unused by a kit (null).
	/// @param reverbBuffer The song's reverb send buffer.
	/// @param adjustments The kit's pitch adjust, applied to every drum, and the drums' reverb send scaling; read
	/// only if a drum renders.
	/// @param sideChainHitPending The sidechain hit pending this block, Q31; 0 for none.
	/// @param shouldLimitDelayFeedback Whether the drums' delay feedback is capped below self-oscillation.
	/// @param isClipActive Whether the kit's active clip plays.
	/// @param amplitudeAtStart Unused by a kit.
	/// @param amplitudeAtEnd Unused by a kit.
	/// @return Whether any drum rendered.
	bool renderContent(ModelStackWithTimelineCounter* modelStack, std::span<StereoSample> buffer,
	                   int32_t* bufferToTransferTo, deluge::dsp::Q<31>* reverbBuffer,
	                   deluge::model::RenderAdjustments& adjustments, int32_t sideChainHitPending,
	                   bool shouldLimitDelayFeedback, bool isClipActive, int32_t amplitudeAtStart,
	                   int32_t amplitudeAtEnd);
	/// The kit's channel strip: the chain its drums render into, its settings and view.
	deluge::model::TrackChannel channel_;
	Error readDrumFromFile(Deserializer& reader, Song* song, Clip* clip, DrumType drumType,
	                       int32_t readAutomationUpToPos);
	void writeDrumToFile(Serializer& writer, Drum* thisDrum, ParamManager* paramManagerForDrum, bool savingSong,
	                     int32_t* selectedDrumIndex, int32_t* drumIndex, Song* song);
	/// @brief Take @p drum out of the pool and the kit's own rows (a kit no track's record holds).
	void remove_from_pool(Drum* drum);
	void drumRemoved(Drum* drum);
	/// @brief Make the kit's pool exactly @p drums (the kit-row reconciler's alone: the records say what it holds).
	/// @param drums The drums, each with `kit` this kit.
	/// @param song  The song the kit is part of.
	void relink_drums(std::span<Drum* const> drums, const Song& song);
	friend void deluge::model::reconcile_kit(::Song& song, ::Kit& kit);
	friend void deluge::model::release_kit_rows(::Song& song, ::Kit& kit);
	friend deluge::project::Kit* deluge::model::kit_record(::Song& song, const ::Kit& kit);
	friend std::optional<deluge::project::TrackId> deluge::model::seed_kit_rows(::Song& song, const ::Kit& kit);

	// Kit Arp
	void setupAndRenderArpPreOutput(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                ParamManager* paramManager, std::span<StereoSample> output);
	ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr);
	void renderNonAudioArpPostOutput(std::span<StereoSample> output);

	/// The selected row's drum, as the kit's record names it (`DocOutput::selected_drum`).
	Drum* selected_drum_{nullptr};
	/// The row MIDI input selected, waiting for the UI's drain; null when none. A drum leaving the kit clears it.
	std::atomic<Drum*> midi_selection_{nullptr};
	/// The kit's rows while no track's record holds them; a stale copy, never read, while one does.
	deluge::project::Kit own_rows_;
	/// The song whose track's record holds the kit's rows (kit_record found them there); null while the kit holds them.
	friend class deluge::model::RowDrums; // the render tier reads the published rows of the kit's song
	mutable Song* rows_song_{nullptr};
	deluge::model::DrumPool pool_; ///< the kit's drums, owned, by id

private:
	deluge::players::TrackPlayer track_player_{*this}; ///< see track_player()
};
