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

#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "model/clip/clip_instance_vector.h"
#include "model/sample/sample_recorder.h"
#include "modulation/params/param.h"
#include "util/d_string.h"
#include <cstdint>
#include <optional>
#include <span>

class InstrumentClip;
class Song;
class Clip;
class ParamManagerForTimeline;
class Kit;
class SoundDrum;
class Sound;
class StereoSample;
class TimelineCounter;
class ModControllable;
class GlobalEffectableForClip;
class ModelStack;
class ModelStackWithTimelineCounter;
class ModelStackWithAutoParam;
class ModelStackWithParamId;
class MIDICable;
class LearnedMIDI;
class ParamManager;
class Serializer;
class Deserializer;
class PresetSaveValues;
class ClipParamValue;
class PatchCableSet;
class PatchingReservation;
class ModelStackWithThreeMainThings;
enum class Polarity : uint8_t;

inline const char* outputTypeToString(OutputType type) {
	switch (type) {
	case OutputType::SYNTH:
		return "synth";
	case OutputType::KIT:
		return "kit";
	case OutputType::MIDI_OUT:
		return "MIDI";
	case OutputType::CV:
		return "CV";
	case OutputType::AUDIO:
		return "audio";
	default:
		return "none";
	}
}

inline OutputType buttonToOutputType(deluge::hid::Button b) {
	using namespace deluge::hid::button;
	switch (b) {
	case SYNTH:
		return OutputType::SYNTH;
	case MIDI:
		return OutputType::MIDI_OUT;
	case KIT:
		return OutputType::KIT;
	case CV:
		return OutputType::CV;
	case SELECT_ENC:
		return OutputType::AUDIO;
	default:
		return OutputType::NONE;
	}
}
class Output {
public:
	Output(OutputType newType);
	virtual ~Output();
	virtual bool matchesPreset(OutputType otherType, int32_t channel, int32_t channelSuffix, char const* otherName,
	                           char const* dirPath) = 0;

	// Make the saved values the in-memory baseline. Either every baseline is rebased or,
	// when storage cannot be prepared, none is.
	Error captureSavedPreset(Song* song, Clip* clip, PresetSaveValues& saved);
	// The same for one sound drum, after saving its kit row as a sound preset.
	Error captureSavedDrumPreset(Song* song, SoundDrum* drum, ParamManager* manager, PresetSaveValues& saved);
	// Makes value the parameter's baseline. saved, the manager whose values were saved, keeps them.
	// Every other clip, note row and backup keeps its offset and relative curve, so its value moves with
	// the baseline. A route created in one takes the polarity saved. Call preparePresetParameter() first.
	Error rebasePresetParameter(Song* song, ModControllable* owner, deluge::modulation::params::Kind kind, int32_t id,
	                            int32_t value, ParamManager* saved, std::optional<Polarity> polarity = std::nullopt);
	// Value-neutral: allocates any clip storage the rebase will need.
	Error preparePresetParameter(Song* song, ModControllable* owner, deluge::modulation::params::Kind kind, int32_t id,
	                             int32_t value);
	// A live clip deletes a route left with no offset, automation or baseline when it's notified of the change. The
	// owner's backed-up managers aren't notified, so this deletes theirs.
	static void deleteEmptyBackedUpRoutes(Song* song, ModControllable* owner, int32_t id);
	// A route created without its baseline moving isn't announced, so an active clip's sound recalculates its
	// patching to the route's destination, as it does when a route is deleted.
	void recalculateActivePatching(Song* song, ModControllable* owner, int32_t id);
	// Announces each clip value a baseline change from previous has moved. Values in preserved did not move.
	// offset_shift is the amount every other bound value's offset was shifted along with the baseline.
	Error announcePresetParameterChange(Song* song, ModControllable* owner, deluge::modulation::params::Kind kind,
	                                    int32_t id, int32_t previous, const ParamManager* preserved,
	                                    int64_t offset_shift = 0);
	ClipInstanceVector clipInstances;
	[[nodiscard]] Clip* getActiveClip() const;
	/// Where this track goes in multitrack USB instead of the main mix: 0 for none (the main mix), 1 to
	/// usb_audio::kNumTrackBuses for channels 3/4, 5/6 and 7/8 in stereo, then usb_audio::kFirstMonoRouting onwards for
	/// channel 3, 4 and so on to 8 in mono (see usb_audio::kNumRoutings). Shared by all its clips, saved with the song,
	/// and only acted on while multitrack USB audio is on
	[[nodiscard]] uint8_t getUSBBus() const { return usbBus_; }
	void setUSBBus(uint8_t bus) { usbBus_ = bus; }
	String name; // Contains the display name as the user sees it.
	             // E.g. on numeric Deluge, SYNT000 will be just "0". Definitely no leading zeros, so not "000".
	             // On OLED Deluge I thiiink SYNT000 would be "SYNT000"?
	             // Definitely does not contain the ".XML" on the end.
	Output* next;
	const OutputType type;
	bool mutedInArrangementMode;
	bool mutedInArrangementModeBeforeStemExport; // Used by stem export to restore previous state
	bool exportStem;                             // Used by stem export to flag if this output should be exported
	bool soloingInArrangementMode;
	bool inValidState;
	bool wasCreatedForAutoOverdub;
	bool armedForRecording;
	/// Whether Track Link is on: the track's knobs and parameter menus edit its shared baselines, which every clip of
	/// the track follows, rather than the clip value of the clip being edited
	[[nodiscard]] bool isTrackLinked() const { return trackLink_; }
	/// Turns Track Link on or off, as its menu does: ending the parameter edit being recorded for undo, so that one
	/// edit isn't undone across both, and showing the knobs and MIDI Follow's controllers the layer they now edit.
	/// Does nothing if it's already on, or off.
	void setTrackLink(bool on);
	/// Turns Track Link on if it's off, or off if it's on, as setTrackLink() does
	void toggleTrackLink() { setTrackLink(!trackLink_); }
	/// Takes the Track Link of the output this one replaces, which goes back to its default. The layer the knobs edit
	/// stays the same, so nothing is shown here: the caller shows the new output, which refreshes the knobs and MIDI
	/// Follow's controllers (View::setActiveModControllableTimelineCounter()).
	void takeTrackLinkFrom(Output& replaced);
	// offset_shift also moves every value bound to the baseline, for an undo record whose baseline
	// could not hold the whole of a rebase's difference.
	Error setPresetParameter(Song* song, ModControllable* owner, deluge::modulation::params::Kind kind, int32_t id,
	                         int32_t value, bool recordUndo = true, int64_t offset_shift = 0);
	// While one lives, a route a linked edit creates takes this polarity, e.g. the one a menu shows, rather than its
	// baseline's. Routes which already exist keep theirs. One made for the edited clip's route gives that route's
	// polarity, read when the edit creates routes, or else the polarity of the one made around it, if any.
	class CreatedRoutePolarity {
	public:
		explicit CreatedRoutePolarity(Polarity polarity) : outer_(active_scope), chosen_(polarity) {
			active_scope = this;
		}
		CreatedRoutePolarity(PatchCableSet* edited, int32_t id) : outer_(active_scope), edited_(edited), id_(id) {
			active_scope = this;
		}
		~CreatedRoutePolarity() { active_scope = outer_; }
		CreatedRoutePolarity(const CreatedRoutePolarity&) = delete;
		CreatedRoutePolarity& operator=(const CreatedRoutePolarity&) = delete;
		CreatedRoutePolarity(CreatedRoutePolarity&&) = delete;
		CreatedRoutePolarity& operator=(CreatedRoutePolarity&&) = delete;
		[[nodiscard]] static std::optional<Polarity> current();

	private:
		CreatedRoutePolarity* outer_;
		PatchCableSet* edited_{};
		int32_t id_{};
		std::optional<Polarity> chosen_;
		inline static CreatedRoutePolarity* active_scope = nullptr;
	};
	// While a song is written, MIDI input which would edit a parameter waits until it's written, and is then handled as
	// if it had just arrived. The write services MIDI input, so an edit applied partway would be saved or not by
	// whether what it edits was written yet, and the song wouldn't hold the state of any one moment. An edit of a
	// shared baseline would leave the clips written before it and after it disagreeing: the one which can be made, as a
	// clip begins recording, leaves the song written with the baseline as it was. Gold knobs and the other
	// controls already wait for the card routine to end. Waiting as raw messages, the input goes through every check an
	// edit makes, against the state it then meets, rather than through an imitation of them. Live expression, MIDI thru
	// and notes don't wait.
	class SongWrite {
	public:
		explicit SongWrite(Song* song);
		~SongWrite();
		SongWrite(const SongWrite&) = delete;
		SongWrite& operator=(const SongWrite&) = delete;
		SongWrite(SongWrite&&) = delete;
		SongWrite& operator=(SongWrite&&) = delete;
		[[nodiscard]] static bool writing() { return writing_song != nullptr; }

		// A message whose parameter edits wait, as received.
		enum class Input : uint8_t { CC, PITCH_BEND };
		struct WaitingInput {
			MIDICable* cable;
			Input kind;
			uint8_t channel;
			uint8_t data1;
			uint8_t data2;
		};
		// A handler about to edit a parameter of timelineCounter from MIDI input asks this first. While a song is
		// written it notes that the message is wanted and returns true: the handler stops there, as if it had used the
		// message. Live expression the message carries is handled as it arrives. An edit recording automation into
		// timelineCounter doesn't wait, as it needs the position it's made at: it stays in that clip, which writes it
		// from a copy taken before its first write, or goes to the clone arrangement recording makes of it
		// (addArrangementOnlyClip()). The message keeps the clips which recorded it, and when it comes back for the
		// handlers which waited, those are passed over, whether or not they record by then. Before a clip records,
		// the edits of earlier messages which waited for it are made, in order, as they would have been before it
		// recorded: an edit made during a count-in comes before the automation recorded after it.
		[[nodiscard]] static bool waitForParameterInput(TimelineCounter const* timelineCounter);
		// Whether MIDI Follow's feedback filter takes the message being handled for an echo of the value it sent:
		// echo_now, its verdict as the message arrives, which is kept with a message which waits and used when it
		// comes back. By then the echo's time may have run out.
		[[nodiscard]] static bool feedbackEchoAsReceived(bool echo_now);
		// The MIDI dispatch brackets each message it hands the handlers, keeping it if one of them wanted it.
		static void beginInput();
		static void endInput(const WaitingInput& input);
		// Handling the input which waited, once the song is written: only the parameter handlers run, as everything
		// else was handled as it arrived, and none of them records automation, as an edit which recorded didn't wait.
		// Undo records are taken under the save screen too.
		[[nodiscard]] static bool replaying() { return replaying_; }
		// Adds a clip which is only in the arrangement. While the song is written its clips have the indexes their
		// instances are written with (Song::setupClipIndexesForSaving()), so one added then, e.g. cloned by
		// arrangement recording, goes after them and takes the next index rather than moving them all up one.
		static void addArrangementOnlyClip(Song* song, Clip* clip);
		// MIDI input being handled while a song is written: what acts on it then is an edit recording automation.
		[[nodiscard]] static bool recordingInput() { return writing() && handling_input_; }
		// Stores a baseline's old value before a held edit changes it while a song is being saved.
		// - The case: with Track Link on, a knob turned during a record count-in while a song saves waits until the
		//   clip starts recording, then edits the track's baseline (makeHeldEditsFor()).
		// - The song is still saved as it was when the save began: baselineToSave() and clipValueToSave() read the
		//   value stored here.
		// - Returns false, refusing the edit, for any other edit during a save, or once 32 baselines are stored.
		[[nodiscard]] static bool keepBaselineBeforeChange(const int32_t* preset);
		// The baseline stored at preset as the song is written: as it was when the write began.
		[[nodiscard]] static int32_t baselineToSave(const int32_t* preset);
		// The unclamped clip value the song is written with for clip: its offset from its baseline as the write
		// began. The clip whose held edit changed that baseline as it began recording, or the take arrangement
		// recording made of it, recorded its curve against the new one, so it's written with the value it plays.
		[[nodiscard]] static int64_t clipValueToSave(const ClipParamValue& clip);
		// Names the clip whose parameters are being written, for clipValueToSave(), while it exists.
		class ClipBeingWritten {
		public:
			explicit ClipBeingWritten(Clip const* clip) : outer_(writing_clip) { writing_clip = clip; }
			~ClipBeingWritten() { writing_clip = outer_; }
			ClipBeingWritten(const ClipBeingWritten&) = delete;
			ClipBeingWritten& operator=(const ClipBeingWritten&) = delete;
			ClipBeingWritten(ClipBeingWritten&&) = delete;
			ClipBeingWritten& operator=(ClipBeingWritten&&) = delete;

		private:
			Clip const* outer_;
		};

	private:
		// Handles the held message at index again, for only that clip if it's given.
		static void replay(int32_t index, TimelineCounter const* only);
		// Makes the edits held messages waited for timelineCounter to make, before it records.
		static void makeHeldEditsFor(TimelineCounter const* timelineCounter);
		inline static Song* writing_song = nullptr;
		inline static bool wanted_ = false;
		inline static bool replaying_ = false;
		inline static bool handling_input_ = false;
		inline static Clip const* writing_clip = nullptr;
	};
	// Makes value the baseline stored at preset and announces it, creating no parameters and recording no undo.
	Error applyPresetParameter(Song* song, ModControllable* owner, deluge::modulation::params::Kind kind, int32_t id,
	                           int32_t* preset, int32_t value, int64_t offset_shift);
	// Whether a control's edit of the patch route or MIDI CC it addresses goes to the linked baseline while this clip
	// lacks it. The setter then creates it in every clip sharing the output once all of them have room, unless the
	// edit clears a route, so the control mustn't create it first. An edit of a region stays in its clip.
	static bool linkedEditCreatesRoute(ModelStackWithParamId const* modelStack, bool region);
	// A control recalling a linked route's shared strength, e.g. a MIDI knob sent its position, creates the route
	// in clips lacking it, at the full strength the position approximates.
	static Error recallLinkedRoute(ModelStackWithParamId const* modelStack);
	// Whether linked edits, as a sound template makes, can create each of the routes ids in every clip and backup
	// sharing the edited clip's output which lacks it, reserving the patching of each. The routes of emptied, the
	// edited clip's cables, are deleted first, so it needs room for all of them. Each route also needs a slot in the
	// owner's table of shared strengths. Every clip and backup is bound to the baselines first, even for no routes,
	// so the template's linked edits can't then fail for memory. TOO_MANY_PATCH_CABLES without a cable or shared
	// strength slot, INSUFFICIENT_RAM without memory, and NONE without Track Link.
	static Error linkedRoutesFit(ModelStackWithThreeMainThings const* modelStack, std::span<const int32_t> ids,
	                             PatchCableSet const* emptied, PatchingReservation& reservation);
	// A preset save moved this baseline by difference. Undo records hold absolute baselines, so shift
	// those for this parameter by the same amount: undoing a linked edit then still moves the baseline
	// as much as the edit did. A record keeps any part its baseline can't hold as an offset shift.
	void rebasePresetHistory(ModControllable* owner, deluge::modulation::params::Kind kind, int32_t id,
	                         int64_t difference);
	// Adds shift to every clip, note row and backup value bound to preset, keeping its curve relative.
	static void shiftPresetOffsets(Song* song, deluge::modulation::params::Kind kind, int32_t id, const int32_t* preset,
	                               int64_t shift);
	int16_t colour{0};

	uint8_t modKnobMode;

	// Temp stuff for doLaunch()
	bool alreadyGotItsNewClip{false};
	bool isGettingSoloingClip{false};

	bool nextClipFoundShouldGetArmed; // Temp thing for Session::armClipsToStartOrSoloWithQuantization

	// reverbAmountAdjust has "1" as 67108864
	// Only gets called if there's an activeClip
	virtual void renderOutput(ModelStack* modelStack, std::span<StereoSample> outputBuffer, int32_t* reverbBuffer,
	                          int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
	                          bool isClipActive) = 0;

	virtual void setupWithoutActiveClip(ModelStack* modelStack);
	virtual bool setActiveClip(
	    ModelStackWithTimelineCounter* modelStack,
	    PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE); // Will have no effect if it already had that Clip
	void pickAnActiveClipForArrangementPos(ModelStack* modelStack, int32_t arrangementPos,
	                                       PgmChangeSend maySendMIDIPGMs);
	void pickAnActiveClipIfPossible(ModelStack* modelStack, bool searchSessionClipsIfNeeded = true,
	                                PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE,
	                                bool setupWithoutActiveClipIfNeeded = true);
	void detachActiveClip(Song* currentSong);

	virtual ModControllable* toModControllable() { return nullptr; }
	virtual bool isSkippingRendering() { return true; } // Not valid for Kits
	bool clipHasInstance(Clip* clip);
	void deleteAnyInstancesOfClip(Clip* clip);
	bool isEmpty(bool displayPopup = true);
	void clipLengthChanged(Clip* clip, int32_t oldLength);
	virtual void cutAllSound() {}
	virtual void getThingWithMostReverb(Sound** soundWithMostReverb, ParamManager** paramManagerWithMostReverb,
	                                    GlobalEffectableForClip** globalEffectableWithMostReverb,
	                                    int32_t* highestReverbAmountFound) {}
	/// If there's a clip matching the name on this output, returns it.
	Clip* getClipFromName(std::string_view name);

	/// Pitch bend is available in the mod matrix as X and shouldn't be learned to params anymore (post 4.0)
	virtual bool offerReceivedPitchBendToLearnedParams(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                                   ModelStackWithTimelineCounter* modelStack) {
		return false;
	} // A TimelineCounter is required
	virtual void offerReceivedCCToLearnedParams(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
	                                            ModelStackWithTimelineCounter* modelStack) {
	} // A TimelineCounter is required
	virtual int32_t doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) { return 2147483647; }
	void endAnyArrangementRecording(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	virtual bool wantsToBeginArrangementRecording() { return armedForRecording; }

	// FIXME:I think that supplying clip here is only a hangover from old pre-2.0 files...
	virtual Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos);

	virtual bool readTagFromFile(Deserializer& reader, char const* tagName);
	void writeToFile(Clip* clipForSavingOutputOnly, Song* song);
	virtual bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly,
	                             Song* song); // Returns true if it's ended the opening tag and gone into the sub-tags

	virtual Error loadAllAudioFiles(bool mayActuallyReadFiles) { return Error::NONE; }
	virtual void loadCrucialAudioFilesOnly() {} // Caller must check that there is an activeClip.

	// No activeClip needed. Call anytime the Instrument comes into existence on the main list thing
	virtual void resyncLFOs(bool reset_state = false) {};

	virtual void sendMIDIPGM() {};
	virtual void deleteBackedUpParamManagers(Song* song) {}
	virtual void prepareForHibernationOrDeletion() {}

	virtual char const* getXMLTag() = 0;
	virtual ParamManager* getParamManager(Song* song);

	virtual char const* getNameXMLTag() { return "name"; }

	virtual void offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
	                               bool on, int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                               bool* doingMidiThru) {}
	virtual void offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
	                                    uint8_t channel, uint8_t data1, uint8_t data2, bool* doingMidiThru) {}
	virtual void offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
	                             uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru) {}
	virtual void offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, MIDICable& cable,
	                                     int32_t channel, int32_t value, int32_t noteCode, bool* doingMidiThru) {}

	virtual void stopAnyAuditioning(ModelStack* modelStack) {}
	virtual void offerBendRangeUpdate(ModelStack* modelStack, MIDICable& cable, int32_t channelOrZone,
	                                  int32_t whichBendRange, int32_t bendSemitones) {}

	// Arrangement stuff
	Error possiblyBeginArrangementRecording(Song* song, int32_t newPos);
	void endArrangementPlayback(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	bool recordingInArrangement;

	// Looking up a route or MIDI CC the clip lacks creates nothing unless allowCreation: only an edit creates one.
	virtual ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithTimelineCounter* modelStack, Clip* clip,
	                                                        int32_t paramID, deluge::modulation::params::Kind paramKind,
	                                                        bool affectEntire, bool useMenuStack,
	                                                        bool allowCreation = false) = 0;
	virtual bool needsEarlyPlayback() const { return false; }
	bool hasRecorder() { return recorder; }
	bool shouldRenderInSong() { return !(recorderIsEchoing); }

	/// disable rendering to the song buffer if this clip is the input to an audio output that's monitoring
	void setRenderingToAudioOutput(bool monitoring, Output* output) {
		recorderIsEchoing = monitoring;
		outputRecordingThisOutput = output;
	}
	bool addRecorder(SampleRecorder* newRecorder) {
		if (recorder) {
			return false;
		}
		recorder = newRecorder;
		return true;
	}
	// returns whether a recorder was removed
	bool removeRecorder() {
		if (recorder) {
			recorder->removeFromOutput();
			recorder = nullptr;
			return true;
		}
		return false;
	}
	Output* getOutputRecordingThis() { return outputRecordingThisOutput; }
	// only for audio outputs, will be used for instruments when I implement routing notes between clips
	virtual void clearRecordingFrom() {}
	/// Which output this one records from, or nullptr. Only audio outputs ever record from another output.
	virtual Output* getOutputRecordingFrom() { return nullptr; }

protected:
	virtual Clip* createNewClipForArrangementRecording(ModelStack* modelStack) = 0;
	bool recorderIsEchoing{false};
	// for clearing pointers when this output is deleted
	Output* outputRecordingThisOutput{nullptr};
	Clip* activeClip{nullptr};
	SampleRecorder* recorder{nullptr};

private:
	static constexpr bool kTrackLinkByDefault = true;
	uint8_t usbBus_{0};
	bool trackLink_{kTrackLinkByDefault};
};

// Handles MIDI input which waited for a song's write (Output::SongWrite) as if it had just arrived, through the
// parameter handlers only. In the playback handler, which dispatches MIDI input.
void replayParameterInput(const Output::SongWrite::WaitingInput& input);
