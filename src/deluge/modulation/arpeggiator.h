/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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
#include "definitions_cxx.hpp"
#include "modulation/sync.h"
#include "project/topology/ids.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
#include "util/misc.h"
import deluge.dsp.core;
import deluge.note_devices.arp.params;

class PostArpTriggerable;
class ParamManagerForTimeline;
class UnpatchedParamSet;

constexpr uint32_t RANDOMIZER_LOCK_MAX_SAVED_VALUES = 16;
constexpr uint32_t ARP_MAX_INSTRUCTION_NOTES = 4;
/// Held notes an arpeggiator has room for from the start: a note-on (the render's, or a late start's with the render
/// held off) adds to its note lists without allocating until more are held.
constexpr size_t kArpNotesReserved = 8;
constexpr uint32_t PATTERN_MAX_BUFFER_SIZE = 16;

constexpr int16_t ARP_NOTE_NONE = 32767;

enum class ArpType : uint8_t {
	SYNTH,
	DRUM,
	KIT,
};

/// @brief An arp's settings: what its record holds, and the value a render plays. What the arp generates as it plays
///        is ArpGeneratedState's.
struct ArpSettings {
	// Main settings
	ArpPreset preset{ArpPreset::OFF};
	ArpMode mode{ArpMode::OFF};

	bool includeInKitArp{true};

	// Sequence settings
	ArpOctaveMode octaveMode{ArpOctaveMode::UP};
	ArpNoteMode noteMode{ArpNoteMode::UP};

	// Octave settings
	uint8_t numOctaves{2};

	// Number of repetitions of each step
	uint8_t numStepRepeats{1};

	// Chord type (only for kit arpeggiators)
	uint8_t chordTypeIndex{0};

	// Sync settings
	SyncLevel syncLevel{SYNC_LEVEL_NONE};
	SyncType syncType{SYNC_TYPE_EVEN};

	// Arp randomizer lock
	bool randomizerLock{false};

	// MPE settings
	ArpMpeModSource mpeVelocity{ArpMpeModSource::OFF};

	/// The arp's host values (rate, gate, rhythm, …: deluge.note_devices.arp.params) as settings, for an owner whose
	/// host values are settings (a MIDI or CV clip's arp, a MIDI or gate kit row's): what its file held or a setting
	/// edit wrote. They seed the owner's arp set; what the arp plays each block is its arpeggiator's
	/// (ArpeggiatorBase::play_by()).
	deluge::note_devices::arp::params::Values host_values =
	    deluge::note_devices::arp::params::Values::defaults(deluge::note_devices::arp::params::Owner::Clip);

	/// @brief The arp's phase increment per sample at @p arpRate, or the tempo's while it syncs.
	/// @param arpRate The rate param's final value: 1 is the base rate.
	[[nodiscard]] uint32_t getPhaseIncrement(deluge::dsp::Q<24> arpRate) const;

	bool operator==(const ArpSettings&) const = default;
};

/// @brief What an arp generates as it plays: its randomizer's locked values and its note pattern.
struct ArpGeneratedState {
	// Spread last lock
	uint32_t lastLockedNoteProbabilityParameterValue{0};
	uint32_t lastLockedBassProbabilityParameterValue{0};
	uint32_t lastLockedSwapProbabilityParameterValue{0};
	uint32_t lastLockedGlideProbabilityParameterValue{0};
	uint32_t lastLockedReverseProbabilityParameterValue{0};
	uint32_t lastLockedChordProbabilityParameterValue{0};
	uint32_t lastLockedRatchetProbabilityParameterValue{0};
	uint32_t lastLockedSpreadVelocityParameterValue{0};
	uint32_t lastLockedSpreadGateParameterValue{0};
	uint32_t lastLockedSpreadOctaveParameterValue{0};

	// Pre-calculated randomized values for each parameter
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedNoteProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedBassProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedSwapProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedGlideProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedReverseProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedChordProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedRatchetProbabilityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedSpreadVelocityValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedSpreadGateValues{};
	std::array<int8_t, RANDOMIZER_LOCK_MAX_SAVED_VALUES> lockedSpreadOctaveValues{};

	// Order for the pattern note mode
	std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> notePattern{};
	/// Whether a read found what the arp generated (a locked value or the note pattern), which its record then holds;
	/// otherwise the arp made its own, and its record holds none.
	bool generated_read{false};

	bool operator==(const ArpGeneratedState&) const = default;
};

/// @brief An arp in place: its settings, what it generated, and the restart its next render takes.
class ArpeggiatorSettings : public ArpSettings, public ArpGeneratedState {
public:
	/// @brief An arp's defaults, with a note pattern drawn from the random generator.
	ArpeggiatorSettings();

	/// The tag of the constructor that draws no note pattern.
	struct UndrawnPattern {};
	/// @brief An arp's defaults with an empty note pattern: the random generator is not drawn from, so building one to
	///        compare or copy settings from leaves what every later arp draws unchanged.
	explicit ArpeggiatorSettings(UndrawnPattern);

	/// @brief Take @p other's settings; what this arp generated stays.
	void cloneFrom(ArpeggiatorSettings const* other);

	bool readCommonTagsFromFile(Deserializer& reader, char const* tagName, Song* songToConvertSyncLevel);

	bool readNonAudioTagsFromFile(Deserializer& reader, char const* tagName);

	/// @brief Write what the arp generated as it played: the randomizer's locked values and the note pattern. Its
	/// settings are written from its record (deluge::bridge::writeArpAttributes).
	void writeGeneratedToFile(Serializer& writer) const;

	void generateNewNotePattern();

	void updatePresetFromCurrentSettings();

	void updateSettingsFromCurrentPreset();

	/// @brief An unpatched arp rate knob's final value: its exponential curve around the rate's neutral.
	/// @param knob The rate param's stored word.
	[[nodiscard]] static deluge::dsp::Q<24> rate_from_knob(deluge::dsp::Q<31> knob);

	// Temporary flags
	bool flagForceArpRestart{false};
};
enum class ArpNoteStatus : uint8_t {
	OFF,
	PENDING,
	PLAYING,
};

/// @brief Where a post-arp note went out, which its note-off goes to as well: its channel (a MIDI channel or MPE member
///        channel, a CV or gate channel, or a MIDI track's internal destination), and for a MIDI track's MPE note the
///        zone it went out in.
struct ArpNoteOutput {
	uint8_t channel{MIDI_CHANNEL_NONE};
	/// MIDI_CHANNEL_MPE_LOWER_ZONE or MIDI_CHANNEL_MPE_UPPER_ZONE for an MPE note, else MIDI_CHANNEL_NONE.
	uint8_t zone{MIDI_CHANNEL_NONE};
	/// Whether the note went out at all (a note the arpeggiator never passed on has nowhere).
	[[nodiscard]] constexpr bool sent() const { return channel != MIDI_CHANNEL_NONE; }
	constexpr bool operator==(const ArpNoteOutput&) const = default;
};

struct ArpNote {
	ArpNote() {
		outputMemberChannel.fill({});
		noteCodeOnPostArp.fill(ARP_NOTE_NONE);
		noteStatus.fill(ArpNoteStatus::OFF);
	}
	bool isPending() {
		return std::ranges::any_of(noteStatus, [](ArpNoteStatus status) { return status == ArpNoteStatus::PENDING; });
	}
	/// Whether this note is waiting to start AND actually has a note to play. Only slot 0 can be pending when the arp
	/// is off, which is the only time notes pend in the `notes` array.
	bool isStartablePending() {
		return noteStatus[0] == ArpNoteStatus::PENDING && noteCodeOnPostArp[0] != ARP_NOTE_NONE;
	}
	void resetPostArpArrays() {
		outputMemberChannel.fill({});
		noteCodeOnPostArp.fill(ARP_NOTE_NONE);
		noteStatus.fill(ArpNoteStatus::OFF);
	}
	int16_t inputCharacteristics[2]{}; // Before arpeggiation. And applying to MIDI input if that's happening. Or,
	                                   // channel might be MIDI_CHANNEL_NONE.
	int16_t mpeValues[kNumExpressionDimensions]{};
	uint8_t velocity{0};
	uint8_t baseVelocity{0};
	// Keep the stretch length with the note when its voice start is deferred to a later render.
	uint32_t sampleSyncLength{0};

	// For note-ons
	std::array<ArpNoteStatus, ARP_MAX_INSTRUCTION_NOTES> noteStatus{};
	std::array<ArpNoteOutput, ARP_MAX_INSTRUCTION_NOTES> outputMemberChannel{};
	std::array<int16_t, ARP_MAX_INSTRUCTION_NOTES> noteCodeOnPostArp{};
	/// For a kit's arpeggiator: the lane the note was played on. Its code is that lane's row's place in the kit's
	/// active clip, derived (ArpeggiatorForKit::rederive); none for a synth's note.
	std::optional<deluge::project::KitRowId> lane;
};

struct ArpJustNoteCode {
	int16_t noteCode; // Before arpeggiation
};

/// Mirrors OrderedResizeableArray::search(noteCode, GREATER_OR_EQUAL) on the old sorted arp notes array:
/// returns the index of the first note whose noteCode is >= the one given.
inline int32_t searchArpNotes(deluge::fast_vector<ArpNote> const& notes, int32_t noteCode) {
	auto it = std::lower_bound(notes.begin(), notes.end(), noteCode, [](ArpNote const& note, int32_t code) {
		return note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)] < code;
	});
	return static_cast<int32_t>(it - notes.begin());
}

class ArpReturnInstruction {
public:
	ArpReturnInstruction() {
		sampleSyncLengthOn = 0;
		invertReversed = false;
		arpNoteOn = nullptr;
		outputMIDIChannelOff.fill({});
		noteCodeOffPostArp.fill(ARP_NOTE_NONE);
		glideOutputMIDIChannelOff.fill({});
		glideNoteCodeOffPostArp.fill(ARP_NOTE_NONE);
	}

	// These are only valid if doing a note-on, or when releasing the most recently played with the arp off when other
	// notes are still playing (e.g. for mono note priority)
	uint32_t sampleSyncLengthOn; // This defaults to zero, or may be overwritten by the caller to the Arp - and then
	                             // the Arp itself may override that.

	// If set to true by the arpeggiator, the reverse SAMPLE flag will be inverted for the next voices to be played
	// and restored back to normal afterwards
	bool invertReversed;

	ArpNote* arpNoteOn;

	// And these are only valid if doing a note-off
	std::array<ArpNoteOutput, ARP_MAX_INSTRUCTION_NOTES> outputMIDIChannelOff{}; // where each note went out
	std::array<int16_t, ARP_MAX_INSTRUCTION_NOTES> noteCodeOffPostArp{};
	std::array<ArpNoteOutput, ARP_MAX_INSTRUCTION_NOTES> glideOutputMIDIChannelOff{}; // where each glided note went out
	std::array<int16_t, ARP_MAX_INSTRUCTION_NOTES> glideNoteCodeOffPostArp{};
};

class ArpeggiatorBase {
public:
	virtual ~ArpeggiatorBase() = default;
	ArpeggiatorBase() {
		glideNoteCodeCurrentlyOnPostArp.fill(ARP_NOTE_NONE);
		outputMIDIChannelForGlideNoteCurrentlyOnPostArp.fill({});
	}

	virtual void noteOn(ArpeggiatorSettings* settings, int32_t noteCode, int32_t velocity,
	                    ArpReturnInstruction* instruction, int32_t fromMIDIChannel, int16_t const* mpeValues) = 0;
	virtual void noteOff(ArpeggiatorSettings* settings, int32_t noteCodePreArp, ArpReturnInstruction* instruction) = 0;
	/// Looks for pending notes and sets arp return to the pending note if found
	/// Returns true if it sets the arp return note
	virtual bool handlePendingNotes(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction);
	/// Whether a note is waiting to start because it couldn't get a voice yet. handlePendingNotes() only runs from
	/// Sound::render(), so a Sound must keep rendering while this is true or the note will never start.
	virtual bool hasPendingNotes(ArpeggiatorSettings* settings);
	void render(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction, int32_t numSamples,
	            uint32_t gateThreshold, uint32_t phaseIncrement);
	int32_t doTickForward(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction, uint32_t ClipCurrentPos,
	                      bool currentlyPlayingReversed);
	void calculateRandomizerAmounts(ArpeggiatorSettings* settings);
	virtual bool hasAnyInputNotesActive() = 0;
	virtual void reset() = 0;
	virtual ArpType getArpType() = 0;
	/// A null settings means no arpeggiation, same as ArpMode::OFF. Everything that branches on "is the arp on" must
	/// agree on this, or notes pend in one place and get looked for in another.
	static bool arpIsOff(ArpeggiatorSettings* settings) {
		return (settings == nullptr) || settings->mode == ArpMode::OFF;
	}
	/// @brief [render] Play by @p values from now on: its owner's arp set's, as the owner resolves them for this
	///        block. The arp keeps them until the owner gives it new ones.
	void play_by(const deluge::note_devices::arp::params::Values& values) { values_ = values; }
	/// @brief The values the arp plays by (see play_by()).
	[[nodiscard]] const deluge::note_devices::arp::params::Values& values() const { return values_; }
	ArpNote active_note; // For the currently active note.

	std::array<int16_t, ARP_MAX_INSTRUCTION_NOTES> glideNoteCodeCurrentlyOnPostArp{};
	std::array<ArpNoteOutput, ARP_MAX_INSTRUCTION_NOTES> outputMIDIChannelForGlideNoteCurrentlyOnPostArp{};
	uint32_t gatePos = 0;
	uint8_t lastVelocity = 0;

protected:
	/// What the arp plays by: the render's, given each block by play_by().
	deluge::note_devices::arp::params::Values values_ =
	    deluge::note_devices::arp::params::Values::defaults(deluge::note_devices::arp::params::Owner::Clip);

	void calculateNextNoteAndOrOctave(ArpeggiatorSettings* settings, uint8_t numActiveNotes);
	void setInitialNoteAndOctave(ArpeggiatorSettings* settings, uint8_t numActiveNotes);
	void resetBase();
	void resetRatchet();
	void executeArpStep(ArpeggiatorSettings* settings, uint8_t numActiveNotes, bool isRatchet,
	                    uint32_t maxSequenceLength, uint32_t rhythm, bool* shouldCarryOnRhythmNote,
	                    bool* shouldPlayNote, bool* shouldPlayBassNote, bool* shouldPlayRandomStep,
	                    bool* shouldPlayReverseNote, bool* shouldPlayChordNote);
	void increasePatternIndexes(uint8_t numStepRepeats);
	void increaseSequenceIndexes(uint32_t maxSequenceLength, uint32_t rhythm);
	void maybeSetupNewRatchet(ArpeggiatorSettings* settings);
	bool evaluateRhythm(uint32_t rhythm, bool isRatchet);
	bool evaluateNoteProbability(bool isRatchet);
	bool evaluateBassProbability(bool isRatchet);
	bool evaluateSwapProbability(bool isRatchet);
	bool evaluateReverseProbability(bool isRatchet);
	bool evaluateChordProbability(bool isRatchet);
	uint32_t calculateSpreadVelocity(uint8_t velocity, int32_t spreadVelocityForCurrentStep);
	int32_t getOctaveDirection(ArpeggiatorSettings* settings);
	virtual void switchNoteOn(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction, bool isRatchet) = 0;
	void switchAnyNoteOff(ArpReturnInstruction* instruction);
	bool getRandomProbabilityResult(uint32_t value);
	int8_t getRandomBipolarProbabilityAmount(uint32_t value);
	int8_t getRandomWeighted2BitsAmount(uint32_t value);

	bool gateCurrentlyActive = false;

	bool playedFirstArpeggiatedNoteYet = false;

	// Playing state
	uint32_t notesPlayedFromSequence = 0;
	uint32_t randomNotesPlayedFromOctave = 0;

	// Sequence state
	int16_t whichNoteCurrentlyOnPostArp{}; // As in, the index within our list
	int8_t currentOctave = 0;
	int8_t currentDirection = 1;
	int8_t currentOctaveDirection = 1;

	// Rhythm state
	uint32_t notesPlayedFromRhythm = 0;
	uint32_t lastNormalNotePlayedFromRhythm = 0;

	// Locked randomizer state
	uint32_t notesPlayedFromLockedRandomizer = 0;

	// Note probability state
	bool lastNormalNotePlayedFromNoteProbability = true;

	// Bass probability state
	bool lastNormalNotePlayedFromBassProbability = false;

	// Swap probability state
	bool lastNormalNotePlayedFromSwapProbability = false;

	// Reverse probability state
	bool lastNormalNotePlayedFromReverseProbability = false;

	// Chord probability state
	bool lastNormalNotePlayedFromChordProbability = false;

	// Step repeat state
	int32_t stepRepeatIndex = 0;

	// Ratcheting state
	uint32_t ratchetNotesIndex = 0;
	uint32_t ratchetNotesMultiplier = 0;
	uint32_t ratchetNotesCount = 0;
	bool isRatcheting = false;

	// Glide state
	bool glideOnNextNoteOff = false;

	// Calculated randomizer values
	bool isPlayNoteForCurrentStep = true;
	bool isPlayBassForCurrentStep = false;
	bool isPlayRandomStepForCurrentStep = false;
	bool isPlayReverseForCurrentStep = false;
	bool isPlayChordForCurrentStep = false;
	bool isPlayRatchetForCurrentStep = false;
	bool isPlayGlideForCurrentStep = false;
	int32_t spreadVelocityForCurrentStep = 0;
	int32_t spreadGateForCurrentStep = 0;
	int32_t spreadOctaveForCurrentStep = 0;
	bool resetLockedRandomizerValuesNextTime = false;
};

class ArpeggiatorForDrum : public ArpeggiatorBase {
public:
	~ArpeggiatorForDrum() override = default;
	ArpeggiatorForDrum();
	void noteOn(ArpeggiatorSettings* settings, int32_t noteCode, int32_t velocity, ArpReturnInstruction* instruction,
	            int32_t fromMIDIChannel, int16_t const* mpeValues) override;
	void noteOff(ArpeggiatorSettings* settings, int32_t noteCodePreArp, ArpReturnInstruction* instruction) override;
	void reset() override;
	ArpType getArpType() override { return ArpType::DRUM; }
	int16_t noteForDrum{0};

	bool invertReversedFromKitArp{false};

protected:
	void switchNoteOn(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction, bool isRatchet) override;
	bool hasAnyInputNotesActive() override;
};

class Arpeggiator : public ArpeggiatorBase {
public:
	virtual ~Arpeggiator() = default;
	Arpeggiator();

	void reset() override;
	ArpType getArpType() override { return ArpType::SYNTH; }

	void noteOn(ArpeggiatorSettings* settings, int32_t noteCode, int32_t velocity, ArpReturnInstruction* instruction,
	            int32_t fromMIDIChannel, int16_t const* mpeValues) override;
	void noteOff(ArpeggiatorSettings* settings, int32_t noteCodePreArp, ArpReturnInstruction* instruction) override;
	bool handlePendingNotes(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction) override;
	bool hasPendingNotes(ArpeggiatorSettings* settings) override;
	bool hasAnyInputNotesActive() override;
	// This array tracks the notes ordered (ascending) by noteCode
	deluge::fast_vector<ArpNote> notes{};
	// This array tracks the notes as they were played by the user
	deluge::fast_vector<ArpJustNoteCode> notesAsPlayed{};
	// This array tracks the notes as ordered by the Pattern note mode
	deluge::fast_vector<ArpJustNoteCode> notesByPattern{};

protected:
	void rearrangePatterntArpNotes(ArpeggiatorSettings* settings);
	void rebuildNotesByPatternIfStale();
	void switchNoteOn(ArpeggiatorSettings* settings, ArpReturnInstruction* instruction, bool isRatchet) override;
	bool anyPending{false};
	// notesByPattern is only read by switchNoteOn() in PATTERN note mode, so rearrangePatterntArpNotes() just marks it
	// stale and switchNoteOn() rebuilds it when it needs it. A rebuild is one insert per held note, and it used to
	// happen on every note-on and note-off, arp on or off: 20 inserts per note for a 20-row kit, on every step. The
	// pattern is copied when the rebuild is requested, so the result is an immediate rebuild's even if the settings'
	// pattern (or the settings object) changes in between.
	bool notesByPatternStale{false};
	std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> notePatternForRebuild{};
};

class ArpeggiatorForKit : public Arpeggiator {
public:
	ArpeggiatorForKit() = default;
	ArpType getArpType() override { return ArpType::KIT; }

	/// @brief Notes the lane the note just played at @p code was played on, so its code can be derived again.
	/// @param code The note's code: its lane's row's place in the kit's active clip.
	/// @param lane The lane.
	void hold_lane(int32_t code, deluge::project::KitRowId lane);

	/// @brief Brings the held notes' codes up to date with the clip's rows. A held note's code is its lane's row's
	///        place in the kit's active clip; when some note's code no longer names its lane's row (a row inserted,
	///        removed or moved, or a row's drum changed), every code is derived again from its lane, a note whose lane
	///        has no row is ended, and the notes sort by their new codes. Codes of notes sounding now that a held note
	///        had move with it; one no held note had stays, as main leaves it. The step goes on from the note it was
	///        on.
	/// @param settings The kit's arpeggiator settings, whose pattern order is rebuilt from the new codes.
	/// @param lane_at The lane the row at a place plays (a callable `std::optional<KitRowId>(int32_t)`); none past the
	///                last row, or for a row with no drum.
	/// @param place_of The place of a lane's row (a callable `int32_t(KitRowId)`); -1 when the clip has none, or
	///                 kUnplaced when the caller does not know it yet (the render, for a row its taken table lacks):
	///                 such a note keeps sounding under a code past every row's (kUnplacedCodes on), and is placed
	///                 again at the next derive that knows its row.
	/// @return Whether anything was derived again.
	template <class LaneAt, class PlaceOf>
	bool rederive(ArpeggiatorSettings* settings, LaneAt lane_at, PlaceOf place_of);

	/// A place_of() answer: the lane's row is not known to the caller yet.
	static constexpr int32_t kUnplaced = -2;
	/// The first code of a held note whose row is unplaced: past every row's place.
	static constexpr int16_t kUnplacedCodes = 16384;

private:
	static int16_t& code_of(ArpNote& note) {
		return note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)];
	}
	static int16_t code_of(const ArpNote& note) {
		return note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)];
	}
	/// @brief Every place a code is kept that changes with @p from: the held notes, the order played, and the codes
	///        sounding now.
	/// @param from The code before.
	/// @param to The code after.
	void recode(int16_t from, int16_t to);
};

template <class LaneAt, class PlaceOf>
bool ArpeggiatorForKit::rederive(ArpeggiatorSettings* settings, LaneAt lane_at, PlaceOf place_of) {
	const bool current = std::ranges::all_of(
	    notes, [&](const ArpNote& note) { return !note.lane || lane_at(code_of(note)) == note.lane; });
	if (current) {
		return false;
	}
	// The note the step is on, found again by its lane once the notes have their new order.
	const std::optional<deluge::project::KitRowId> stepping =
	    whichNoteCurrentlyOnPostArp >= 0 && whichNoteCurrentlyOnPostArp < std::ssize(notes)
	        ? notes[whichNoteCurrentlyOnPostArp].lane
	        : std::nullopt;
	// Each held note's code goes to its new place, encoded below -1 so no code is moved twice; -1 for a lane with no
	// row, whose note ends; a code past every row's for one whose row is not known yet, which keeps sounding.
	int16_t unplaced = kUnplacedCodes;
	for (ArpNote& note : notes) {
		if (!note.lane) {
			continue;
		}
		const int32_t place = place_of(*note.lane);
		const int32_t to = place >= 0 ? place : place == kUnplaced ? unplaced++ : -1;
		recode(code_of(note), static_cast<int16_t>(to >= 0 ? -(to + 2) : -1));
	}
	std::erase_if(notes, [](const ArpNote& note) { return code_of(note) == -1; });
	std::erase_if(notesAsPlayed, [](const ArpJustNoteCode& played) { return played.noteCode == -1; });
	const auto decode = [](int16_t& code) {
		if (code <= -2) {
			code = static_cast<int16_t>(-code - 2);
		}
		else if (code == -1) {
			code = ARP_NOTE_NONE;
		}
	};
	for (ArpNote& note : notes) {
		decode(code_of(note));
		std::ranges::for_each(note.noteCodeOnPostArp, decode);
	}
	for (ArpJustNoteCode& played : notesAsPlayed) {
		decode(played.noteCode);
	}
	decode(code_of(active_note));
	std::ranges::for_each(active_note.noteCodeOnPostArp, decode);
	std::ranges::for_each(glideNoteCodeCurrentlyOnPostArp, decode);
	std::ranges::sort(notes, {}, [](const ArpNote& note) { return code_of(note); });
	if (const auto still = std::ranges::find(notes, stepping, &ArpNote::lane); stepping && still != notes.end()) {
		whichNoteCurrentlyOnPostArp = static_cast<int16_t>(still - notes.begin());
	}
	else if (!notes.empty() && whichNoteCurrentlyOnPostArp >= std::ssize(notes)) {
		whichNoteCurrentlyOnPostArp = static_cast<int16_t>(std::ssize(notes) - 1);
	}
	rearrangePatterntArpNotes(settings);
	return true;
}
