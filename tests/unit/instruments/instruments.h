// The instrument tests' song: a synth, a kit with one sound drum, and an audio output, each with its clip, made as
// the firmware makes them, and the MIDI input and reads the tests use on them.
#pragma once
#include "CppUTest/TestHarness.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/global_effectable/global_effectable.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "util/misc.h"
#include <array>
#include <new>
#include <utility>

namespace params = deluge::modulation::params;

namespace {
class SilentCable final : public MIDICable {
public:
	void writeToFlash(uint8_t* /*memory*/) override {}
	char const* getDisplayName() override { return "test"; }
	void sendMessage(MIDIMessage /*message*/) override {}
	void sendSysex(const uint8_t* /*data*/, int32_t /*len*/) override {}
	[[nodiscard]] size_t sendBufferSpace() const override { return 0; }
	void writeReferenceAttributesToFile(Serializer& /*writer*/) override {}
};

// An object in the firmware's memory, as the firmware creates its songs, clips and drums.
template <typename T, typename... Args>
T* create(Args&&... args) {
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(T));
	CHECK(memory != nullptr);
	// The firmware's own memory, which the firmware's destruction of the song frees.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	return new (memory) T(std::forward<Args>(args)...);
}

constexpr int32_t kPan = params::UNPATCHED_START + params::UNPATCHED_PAN;
constexpr uint8_t kBend = 128;

// A song with a synth, a kit with one sound drum, and an audio output, each with a clip which is its active one.
// Each is made by the calls the firmware makes for a new one, and the song is destroyed as the firmware destroys
// one it replaces, which destroys its clips and instruments. The test runner then checks nothing of it is left
// allocated (RunAllTests.cpp).
class Instruments {
public:
	Song* song = create<Song>();
	SoundInstrument* synth = nullptr;
	InstrumentClip* synth_clip = nullptr;
	Kit* kit = nullptr;
	InstrumentClip* kit_clip = nullptr;
	SoundDrum* drum = nullptr;
	NoteRow* row = nullptr;
	AudioOutput* audio = nullptr;
	AudioClip* audio_clip = nullptr;
	SilentCable cable;
	// Another controller, on another cable.
	SilentCable other;

	Instruments() {
		// The song's own parameters and defaults, as the firmware makes a blank song (setupBlankSong()).
		CHECK(song->paramManager.setupUnpatched() == Error::NONE);
		GlobalEffectable::initParams(&song->paramManager);
		song->setupDefault();
		currentSong = song;
		// A tempo, which the firmware's clock divides by: 2,205 samples a tick.
		song->setTempoFromNumSamples(2205, false);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};

		// A synth, as a new song's first clip gets (Song::ensureAtLeastOneSessionClip()). Its clip takes it with its
		// patching set up, so its routes reach what it renders.
		ParamManagerForTimeline synth_params;
		synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &synth_params));
		CHECK(synth != nullptr);
		synth->setupAsBlankSynth(&synth_params);
		// The tests turn these from where they start, so they start in range whatever the init patch sets them to
		PatchedParamSet* patched = synth_params.getPatchedParamSet();
		patched->params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(0x47AE1457);
		patched->params[params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_LPF_FREQ, 40));
		patched->params[params::LOCAL_LPF_RESONANCE].setCurrentValueBasicForSetup(0);
		synth_clip = create<InstrumentClip>(song);
		synth_clip->loopLength = 96;
		CHECK(song->sessionClips.insertClipAtIndex(synth_clip, 0) == Error::NONE);
		CHECK(synth_clip->setAudioInstrument(synth, song, true, &synth_params) == Error::NONE);
		song->addOutput(synth);
		synth->setActiveClip(stack(memory)->addTimelineCounter(synth_clip), PgmChangeSend::NEVER);

		// A kit, and a row with a sound drum, as loading a sample to a new row makes one (the sample browser). The
		// kit's clip takes it with its patching set up, as a new kit clip does (setPresetOrNextUnlaunchedOne()), and
		// the row sets up its drum's.
		ParamManagerForTimeline kit_params;
		kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &kit_params));
		CHECK(kit != nullptr);
		kit_clip = create<InstrumentClip>(song);
		kit_clip->loopLength = 96;
		CHECK(song->sessionClips.insertClipAtIndex(kit_clip, 1) == Error::NONE);
		CHECK(kit_clip->setAudioInstrument(kit, song, true, &kit_params) == Error::NONE);
		song->addOutput(kit);
		ParamManagerForTimeline drum_params;
		CHECK(drum_params.setupWithPatching() == Error::NONE);
		drum = create<SoundDrum>();
		Sound::initParams(&drum_params);
		kit->addDrum(drum);
		drum->setupAsSample(&drum_params);
		row = kit_clip->noteRows.insertNoteRowAtIndex(0);
		CHECK(row != nullptr);
		auto* kit_stack = stack(memory)->addTimelineCounter(kit_clip);
		row->setDrum(drum, kit, kit_stack->addNoteRow(0, row), nullptr, &drum_params);
		kit->setActiveClip(kit_stack, PgmChangeSend::NEVER);

		// An audio output and its clip, as a new audio clip gets (SessionView::createNewAudioClip()).
		audio = song->createNewAudioOutput(nullptr);
		CHECK(audio != nullptr);
		audio_clip = create<AudioClip>();
		audio_clip->loopLength = 96;
		CHECK(audio_clip->setOutput(stack(memory)->addTimelineCounter(audio_clip), audio) == Error::NONE);
		CHECK(song->sessionClips.insertClipAtIndex(audio_clip, 2) == Error::NONE);
		audio->setActiveClip(stack(memory)->addTimelineCounter(audio_clip), PgmChangeSend::NEVER);
	}
	~Instruments() {
		for (auto& channel : midiEngine.midiFollowChannelType) {
			channel.clear();
		}
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		// As the firmware replaces a song: the undo history goes first, then the song (LoadSongUI, Clear Song).
		actionLogger.deleteAllLogs();
		song->~Song();
		delugeDealloc(song);
		currentSong = nullptr;
	}
	Instruments(const Instruments&) = delete;
	Instruments& operator=(const Instruments&) = delete;
	Instruments(Instruments&&) = delete;
	Instruments& operator=(Instruments&&) = delete;

	ModelStack* stack(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		return setupModelStackWithSong(memory.data(), song);
	}

	// A MIDI clip, on a MIDI output, as the session view makes a new one
	// (SessionView::createNewTrackForInstrumentClip()), after the song's other clips.
	InstrumentClip* addMidiClip() {
		auto* clip = create<InstrumentClip>(song);
		clip->loopLength = 96;
		bool already_in_song = false;
		auto* midi = static_cast<MIDIInstrument*>(song->getNonAudioInstrumentToSwitchTo(
		    OutputType::MIDI_OUT, Availability::INSTRUMENT_UNUSED, 0, -1, &already_in_song));
		CHECK(midi != nullptr);
		clip->output = midi;
		CHECK(clip->setNonAudioInstrument(midi, song) == Error::NONE);
		CHECK(song->sessionClips.insertClipAtIndex(clip, song->sessionClips.getNumElements()) == Error::NONE);
		song->addOutput(midi);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		midi->setActiveClip(stack(memory)->addTimelineCounter(clip), PgmChangeSend::NEVER);
		return clip;
	}

	// A CV clip, on a CV output, as the session view makes a new one, after the song's other clips.
	InstrumentClip* addCvClip() {
		auto* clip = create<InstrumentClip>(song);
		clip->loopLength = 96;
		bool already_in_song = false;
		Instrument* cv = song->getNonAudioInstrumentToSwitchTo(OutputType::CV, Availability::INSTRUMENT_UNUSED, 0, -1,
		                                                       &already_in_song);
		CHECK(cv != nullptr);
		clip->output = cv;
		CHECK(clip->setNonAudioInstrument(cv, song) == Error::NONE);
		CHECK(song->sessionClips.insertClipAtIndex(clip, song->sessionClips.getNumElements()) == Error::NONE);
		song->addOutput(cv);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		cv->setActiveClip(stack(memory)->addTimelineCounter(clip), PgmChangeSend::NEVER);
		return clip;
	}

	// MIDI input as the MIDI engine hands it to the firmware.
	void cc(uint8_t number, uint8_t value, uint8_t channel = 0) { ccFrom(cable, number, value, channel); }
	static void ccFrom(MIDICable& from, uint8_t number, uint8_t value, uint8_t channel) {
		bool thru = false;
		playbackHandler.midiCCReceived(from, channel, number, value, &thru);
	}
	void bend(uint8_t lsb, uint8_t msb, uint8_t channel = 0) {
		bool thru = false;
		playbackHandler.pitchBendReceived(cable, channel, lsb, msb, &thru);
	}
	// The value a pitch bend sets a parameter to.
	static int32_t bent(uint8_t lsb, uint8_t msb) {
		return static_cast<int32_t>((((static_cast<uint32_t>(msb) << 7) | lsb) << 18) - 2147483648U);
	}

	// Learns a CC, or pitch bend as kBend, to a parameter of a synth, a drum, a kit or an audio output, by the
	// firmware's learnKnob(). The firmware guesses a new knob is relative until a CC says otherwise; the tests'
	// controllers are known.
	void learn(ModControllableAudio& to, uint8_t number, int32_t param, bool relative = false, uint8_t channel = 0) {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamOnly(param);
		CHECK(to.learnKnob(&cable, descriptor, number, 0, channel, song));
		if (number != kBend) {
			to.midi_knobs.back().relative = relative;
		}
	}

	[[nodiscard]] int32_t ofSynth(int32_t patched) const {
		return synth_clip->paramManager.getPatchedParamSet()->params[patched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofDrum(int32_t patched) const {
		return row->paramManager.getPatchedParamSet()->params[patched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofKit(int32_t unpatched) const {
		return kit_clip->paramManager.getUnpatchedParamSet()->params[unpatched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofAudio(int32_t unpatched) const {
		return audio_clip->paramManager.getUnpatchedParamSet()->params[unpatched].getCurrentValue();
	}
	// The synth's mod wheel: the expression its own use of CC 1 sets (MelodicInstrument::receivedCC()), which isn't
	// an edit of a parameter and so doesn't wait for a song's write.
	[[nodiscard]] int32_t modWheel() const {
		ExpressionParamSet* expression = synth_clip->paramManager.getExpressionParamSet();
		return expression != nullptr ? expression->params[1].getCurrentValue() : 0;
	}
	static int32_t wheelAt(uint8_t value) { return static_cast<int32_t>(value) << 24; }
	// A clip of the synth only in the arrangement, added as arrangement recording adds its clones
	// (Output::SongWrite::addArrangementOnlyClip()). Its parameters are cloned from the synth's other clip
	// (Clip::solicitParamManager()).
	InstrumentClip* addArrangementClip() {
		auto* clip = create<InstrumentClip>(song);
		clip->loopLength = 96;
		CHECK(clip->setInstrument(synth, song, nullptr) == Error::NONE);
		Output::SongWrite::addArrangementOnlyClip(song, clip);
		return clip;
	}
	// What a knob on a patched parameter shows: the value a control reads, with Track Link on or off.
	[[nodiscard]] int32_t shown(Clip* clip, ModControllable* owner, ParamManager& manager, int32_t patched) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane = stack(memory)
		                                    ->addTimelineCounter(clip)
		                                    ->addOtherTwoThingsButNoNoteRow(owner, &manager)
		                                    ->getPatchedAutoParamFromId(patched);
		return lane->paramCollection->getValueForControl(lane);
	}
	[[nodiscard]] int32_t shownBySynth(InstrumentClip* clip, int32_t patched) const {
		return shown(clip, synth, clip->paramManager, patched);
	}
	[[nodiscard]] int32_t shownByDrum(int32_t patched) const {
		return shown(kit_clip, drum, row->paramManager, patched);
	}
	// Another clip of the synth, as the song view makes one for an instrument which has clips already: its
	// parameters come from the song's backups, or else are cloned from another of the instrument's clips
	// (Clip::solicitParamManager()).
	InstrumentClip* addSynthClip() {
		auto* clip = create<InstrumentClip>(song);
		clip->loopLength = 96;
		CHECK(song->sessionClips.insertClipAtIndex(clip, song->sessionClips.getNumElements()) == Error::NONE);
		CHECK(clip->setInstrument(synth, song, nullptr) == Error::NONE);
		return clip;
	}
	// The knob's clip: the synth's active one.
	void activate(InstrumentClip* clip) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		synth->setActiveClip(stack(memory)->addTimelineCounter(clip), PgmChangeSend::NEVER);
	}
	[[nodiscard]] int32_t backups() const { return song->backedUpParamManagers.getNumElements(); }
	// Whether every set of parameters in the song's backups is bound to its owner's baselines, by the firmware's
	// own check. One which isn't would miss a linked edit made while it's there.
	[[nodiscard]] bool backupsAreBound() const {
		for (int32_t i = 0; i < backups(); ++i) {
			auto* backup = static_cast<BackedUpParamManager*>(song->backedUpParamManagers.getElementAddress(i));
			if (!backup->modControllable->isBoundToPresetValues(&backup->paramManager)) {
				return false;
			}
		}
		return true;
	}
	// The four pans one CC is learned to in several tests: the synth's, the drum's, the kit's and the audio output's.
	[[nodiscard]] std::array<int32_t, 4> pans() const {
		return {ofSynth(params::LOCAL_PAN), ofDrum(params::LOCAL_PAN), ofKit(params::UNPATCHED_PAN),
		        ofAudio(params::UNPATCHED_PAN)};
	}
	void learnPans(uint8_t number, bool relative) {
		learn(*synth, number, params::LOCAL_PAN, relative);
		learn(*drum, number, params::LOCAL_PAN, relative);
		learn(*kit, number, kPan, relative);
		learn(*audio, number, kPan, relative);
	}
	// MIDI Follow's channel A, B or C, or a Track channel, set to a MIDI channel of the tests' controller.
	void follow(int32_t which, uint8_t channel) {
		midiEngine.midiFollowChannelType[which].cable = &cable;
		midiEngine.midiFollowChannelType[which].channelOrZone = channel;
	}
};
constexpr int32_t kFollowA = util::to_underlying(MIDIFollowChannelType::A);

// MIDI Follow's mapping of a CC to a sound's parameter, for a test, as the user's mapping file sets one.
class FollowMapping {
public:
	FollowMapping(uint8_t cc, uint8_t param) : cc_(cc), before_(midiFollow.ccToSoundParam.at(cc)) {
		midiFollow.ccToSoundParam.at(cc) = param;
	}
	~FollowMapping() { midiFollow.ccToSoundParam.at(cc_) = before_; }
	FollowMapping(const FollowMapping&) = delete;
	FollowMapping& operator=(const FollowMapping&) = delete;
	FollowMapping(FollowMapping&&) = delete;
	FollowMapping& operator=(FollowMapping&&) = delete;

private:
	uint8_t cc_;
	uint8_t before_;
};
} // namespace
