// The panel's inputs and time, given to the firmware as the device gives them (panel.h).
#include "panel.h"
#include "definitions_cxx.hpp"
#include "gestures.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "hid/buttons.h"
#include "hid/encoder_input.h"
#include "hid/encoders.h"
#include "hid/matrix/matrix_driver.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "util/functions.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace button = deluge::hid::button;
namespace encoders = deluge::hid::encoders;

namespace panel {
namespace {
// The firmware's timers count 44 samples to a millisecond (UITimerManager::setTimer()).
constexpr uint32_t kSamplesPerMs = 44;
// The samples the device renders at a time.
constexpr uint32_t kRenderWindow = 128;
// The longest a grid animation takes, which settle() waits at most.
constexpr uint32_t kLongestAnimationMs = 3000;
// How often the device runs its graphics routine (UITimerManager::routine(), TimerName::GRAPHICS_ROUTINE).
constexpr int32_t kGraphicsRoutineMs = 15;

struct State {
	std::function<void(const std::string&)> log;
	uint32_t samples = 0;
	int32_t no_gaps = 0;
	std::vector<std::pair<int32_t, int32_t>> pads_held;
	std::vector<deluge::hid::Button> buttons_held;
};
State& state() {
	static State s;
	return s;
}

// What a button is called in the next branch's UI scripts.
const char* nameOf(deluge::hid::Button b) {
	static constexpr std::array<std::pair<deluge::hid::Button, const char*>, 26> kNames{{
	    {button::AFFECT_ENTIRE, "AffectEntire"},
	    {button::SESSION_VIEW, "Session"},
	    {button::CLIP_VIEW, "Clip"},
	    {button::SYNTH, "Synth"},
	    {button::KIT, "Kit"},
	    {button::MIDI, "Midi"},
	    {button::CV, "Cv"},
	    {button::KEYBOARD, "Keyboard"},
	    {button::SCALE_MODE, "Scale"},
	    {button::CROSS_SCREEN_EDIT, "CrossScreen"},
	    {button::BACK, "Back"},
	    {button::LOAD, "Load"},
	    {button::SAVE, "Save"},
	    {button::LEARN, "Learn"},
	    {button::TAP_TEMPO, "TapTempo"},
	    {button::SYNC_SCALING, "SyncScaling"},
	    {button::TRIPLETS, "Triplets"},
	    {button::PLAY, "Play"},
	    {button::RECORD, "Record"},
	    {button::SHIFT, "Shift"},
	    {button::X_ENC, "XEnc"},
	    {button::Y_ENC, "YEnc"},
	    {button::MOD_ENCODER_0, "ModEnc0"},
	    {button::MOD_ENCODER_1, "ModEnc1"},
	    {button::SELECT_ENC, "SelectEnc"},
	    {button::TEMPO_ENC, "TempoEnc"},
	}};
	for (const auto& [known, name] : kNames) {
		if (known == b) {
			return name;
		}
	}
	static constexpr std::array<const char*, kNumModButtons> kModNames{"Mod0", "Mod1", "Mod2", "Mod3",
	                                                                   "Mod4", "Mod5", "Mod6", "Mod7"};
	for (int32_t i = 0; i < kNumModButtons; ++i) {
		if (b == button::fromXY(modButtonX[i], modButtonY[i])) {
			return kModNames.at(i);
		}
	}
	return "Unknown";
}

const char* nameOf(Encoder e) {
	static constexpr std::array<const char*, 6> kNames{"Vertical", "Horizontal", "Tempo",
	                                                   "Select",   "GoldLower",  "GoldUpper"};
	return kNames.at(static_cast<size_t>(e));
}

void log(const char* format, auto... args) {
	State& s = state();
	if (!s.log) {
		return;
	}
	std::array<char, 64> line{};
	const int32_t at = snprintf(line.data(), line.size(), "%u ", s.samples / kSamplesPerMs);
	snprintf(line.data() + at, line.size() - at, format, args...);
	s.log(line.data());
}

// A window's automation interpolated, as the song's render does (Song::renderAudio()): the song's own parameters in
// the arrangement, and each output's playing clip's, a synth's (SoundInstrument::renderOutput()), a kit's or an audio
// output's (GlobalEffectableForClip::renderOutput()), with each of a kit's sound drums' rows
// (Kit::renderGlobalEffectableForClip()). A MIDI or CV clip's automation moves only on its ticks
// (Clip::processCurrentPos()).
void tickParams(int32_t window) {
	if (playbackHandler.ticksLeftInCountIn != 0) {
		return;
	}
	Song* song = currentSong;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStack* stack = setupModelStackWithSong(memory.data(), song);
	if (currentPlaybackMode == &arrangement) {
		song->paramManager.tickSamples(window, song->addToModelStack(stack));
	}
	for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
		Clip* clip = output->getActiveClip();
		if (clip == nullptr || !song->isClipActive(clip->getClipBeingRecordedFrom())
		    || output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
			continue;
		}
		ModelStackWithTimelineCounter* timeline_stack = stack->addTimelineCounter(clip);
		clip->paramManager.tickSamples(
		    window, timeline_stack->addOtherTwoThingsButNoNoteRow(output->toModControllable(), &clip->paramManager));
		if (output->type != OutputType::KIT || clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		auto& rows = static_cast<InstrumentClip*>(clip)->noteRows;
		for (int32_t i = 0; i < rows.getNumElements(); ++i) {
			NoteRow* row = rows.getElement(i);
			if (row->drum != nullptr && row->drum->type == DrumType::SOUND) {
				row->paramManager.tickSamples(window, timeline_stack->addNoteRow(i, row)->addOtherTwoThings(
				                                          static_cast<SoundDrum*>(row->drum), &row->paramManager));
			}
		}
	}
}

// Samples going by, as the audio engine spends them: while the internal clock plays, each tick actioned as it falls
// due (AudioEngine::tickSongFinalizeWindows(), which the tests don't build) and the parameters interpolated through
// each render window between them.
void advance(uint32_t samples) {
	state().samples += samples;
	const uint32_t end = AudioEngine::audioSampleTimer + samples;
	while (playbackHandler.isInternalClockActive()) {
		auto next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
		bool swung = false;
		if (playbackHandler.swungTickScheduled
		    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
			next = playbackHandler.scheduledSwungTickTime;
			swung = true;
		}
		if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) <= 0) {
			if (swung) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick();
			}
			else {
				playbackHandler.actionTimerTick();
			}
			continue;
		}
		const auto window = std::min<uint32_t>(
		    {next - AudioEngine::audioSampleTimer, end - AudioEngine::audioSampleTimer, kRenderWindow});
		if (window == 0) {
			return;
		}
		tickParams(static_cast<int32_t>(window));
		AudioEngine::audioSampleTimer += window;
	}
	AudioEngine::audioSampleTimer = end;
}

void unsetTimers() {
	for (int32_t i = 0; i < static_cast<int32_t>(TimerName::NUM_TIMERS); ++i) {
		uiTimerManager.unsetTimer(static_cast<TimerName>(i));
	}
}

// The time after an input before the next: none while the firmware is in the middle of handling one.
void gap() {
	if (state().no_gaps == 0) {
		wait(inputGap());
	}
}
} // namespace

void begin(std::function<void(const std::string&)> log) {
	State& s = state();
	s = State{};
	s.log = std::move(log);
	std::memset(static_cast<void*>(matrixDriver.padStates), 0, sizeof(matrixDriver.padStates));
	// No turn left over, and the gold knobs free to turn, as at boot.
	for (encoders::DetentedEncoder* detented :
	     {&encoders::scrollY, &encoders::scrollX, &encoders::tempo, &encoders::select}) {
		detented->take();
	}
	for (size_t i = 0; i < encoders::kNumModEncoders; ++i) {
		encoders::modEncoderAt(i).take();
		encoders::modEncoderAt(i).clearCenterHold();
	}
	unsetTimers();
	// Started at boot, and set again each time it runs (deluge.cpp).
	uiTimerManager.setTimer(TimerName::GRAPHICS_ROUTINE, kGraphicsRoutineMs);
}

void end() {
	State& s = state();
	// What's done from here on takes no time.
	++s.no_gaps;
	while (!s.pads_held.empty()) {
		const auto [x, y] = s.pads_held.back();
		pad(x, y, false);
	}
	while (!s.buttons_held.empty()) {
		button(s.buttons_held.back(), false);
	}
	unsetTimers();
	s.log = {};
}

void pad(int32_t x, int32_t y, bool down) {
	State& s = state();
	log("pad %d %d %s", x, y, down ? "down" : "up");
	std::erase(s.pads_held, std::pair{x, y});
	if (down) {
		s.pads_held.emplace_back(x, y);
	}
	// As deluge.cpp's sendPadOrButton() sends it.
	matrixDriver.padAction(x, y, down ? USE_DEFAULT_VELOCITY : 0);
	if (down) {
		Buttons::ignoreCurrentShiftForSticky();
	}
	gap();
}

void button(deluge::hid::Button b, bool down) {
	State& s = state();
	log("button %s %s", nameOf(b), down ? "down" : "up");
	std::erase(s.buttons_held, b);
	if (down) {
		s.buttons_held.push_back(b);
	}
	Buttons::buttonAction(b, down, false);
	gap();
}

void modButton(int32_t mode, bool down) {
	button(button::fromXY(modButtonX[mode], modButtonY[mode]), down);
}

void turn(Encoder encoder, int32_t amount) {
	if (amount == 0) {
		return;
	}
	if (encoder == Encoder::GOLD_LOWER || encoder == Encoder::GOLD_UPPER) {
		const int32_t edges = std::clamp<int32_t>(amount, -127, 127);
		log("encoder %s %+d", nameOf(encoder), edges);
		encoders::modEncoderAt(encoder == Encoder::GOLD_LOWER ? 0 : 1).apply_edges(static_cast<int8_t>(edges));
		encoders::interpretEncoders(false);
		gap();
		return;
	}
	static const std::array<encoders::DetentedEncoder*, 4> kDetented{&encoders::scrollY, &encoders::scrollX,
	                                                                 &encoders::tempo, &encoders::select};
	const int32_t click = amount > 0 ? 1 : -1;
	for (int32_t i = 0; i < std::abs(amount); ++i) {
		log("encoder %s %+d", nameOf(encoder), click);
		kDetented.at(static_cast<size_t>(encoder))->restore(click);
		encoders::interpretEncoders(false);
		gap();
	}
}

void wait(uint32_t ms) {
	if (state().no_gaps != 0) {
		return;
	}
	uiTimerManager.routine();
	for (uint32_t i = 0; i < ms; ++i) {
		advance(kSamplesPerMs);
		uiTimerManager.routine();
	}
}

void settle() {
	auto animating = [] {
		return isUIModeActive(UI_MODE_HORIZONTAL_SCROLL) || isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)
		       || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING)
		       || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING)
		       || isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING)
		       || isUIModeActive(UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING) || isUIModeActive(UI_MODE_EXPLODE_ANIMATION)
		       || isUIModeActive(UI_MODE_IMPLODE_ANIMATION) || isUIModeActive(UI_MODE_ANIMATION_FADE);
	};
	for (uint32_t waited = 0; waited < kLongestAnimationMs && animating(); waited += 10) {
		wait(10);
	}
}

uint32_t inputGap() {
	static const uint32_t ms = gestures::fromEnvironment("DELUGE_GESTURES_INPUT_MS", 20);
	return ms;
}

uint32_t now() {
	return state().samples / kSamplesPerMs;
}

NoGaps::NoGaps() {
	++state().no_gaps;
}
NoGaps::~NoGaps() {
	--state().no_gaps;
}

void tapPad(int32_t x, int32_t y) {
	pad(x, y, true);
	pad(x, y, false);
}

void pressButton(deluge::hid::Button b) {
	button(b, true);
	button(b, false);
}

} // namespace panel
