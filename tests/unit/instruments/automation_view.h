// The automation view tests' controls and readings, shared by the tests which drive the automation view: its buttons,
// pads and encoders as a user presses and turns them, the automation editor on one parameter (ParamEditor), and
// playback as the audio engine runs it (Playback).
#pragma once
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "memory/memory_allocator_interface.h"
#include "model/clip/clip_instance.h"
#include "model/model_stack.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

namespace {
namespace button = deluge::hid::button;

// The values a pad's row gives a parameter, as knob positions, from the bottom row up, and a route's.
constexpr std::array<int32_t, kDisplayHeight> kRowValues{0, 18, 37, 55, 73, 91, 110, 128};
constexpr std::array<int32_t, kDisplayHeight> kRouteRowValues{-128, -90, -60, -30, 30, 60, 90, 128};
// The shortcut pads, held with shift, which toggle interpolation and pad selection mode.
constexpr int32_t kInterpolationPadY = 6;
constexpr int32_t kPadSelectionPadY = 7;
// The synth's LPF and HPF frequencies' shortcut pads (params::patchedParamShortcuts).
constexpr std::array<int32_t, 2> kLpfPad{8, 7};
constexpr std::array<int32_t, 2> kHpfPad{9, 7};

inline void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
}
inline void release(deluge::hid::Button b) {
	Buttons::buttonAction(b, false, false);
}
inline void tap(int32_t x, int32_t y) {
	automationView.padAction(x, y, 127);
	automationView.padAction(x, y, 0);
}
// Held long enough for the gold knobs to turn it, rather than tapped.
inline void holdOn() {
	AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
}
// The grid's animations, which the pads' driver runs on its timer: a scroll moves a column a frame, and a zoom ends
// once it's had its time (PadLEDs::horizontal::renderScroll(), PadLEDs::renderZoom()). Nothing else is done until they
// end.
inline void finishAnimations() {
	while (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		PadLEDs::horizontal::renderScroll();
	}
	if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		AudioEngine::audioSampleTimer += kSampleRate;
		PadLEDs::renderZoom();
	}
}
// The horizontal encoder turned, which scrolls a page a detent; held and turned, which zooms, out to the left.
inline void scroll(int32_t offset) {
	automationView.horizontalEncoderAction(offset);
	finishAnimations();
}
inline void zoom(int32_t offset) {
	press(button::X_ENC);
	automationView.horizontalEncoderAction(offset);
	finishAnimations();
	release(button::X_ENC);
}
// Back undoes the last edit, and shift and back redo it.
inline void undo() {
	press(button::BACK);
	release(button::BACK);
	finishAnimations();
}
inline void redo() {
	press(button::SHIFT);
	press(button::BACK);
	release(button::BACK);
	release(button::SHIFT);
	finishAnimations();
}
// A route from the first global LFO to the synth's pan.
inline int32_t lfoToPan() {
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	return static_cast<int32_t>(route.data);
}
// The route from velocity to volume, which a sample drum has from the start (Sound::setupAsSample()).
inline int32_t velocityToVolume() {
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_VOLUME, PatchSource::VELOCITY);
	return static_cast<int32_t>(route.data);
}
// Depth routes: a route controlling the depth of another, its source furthest from the parameter. The first envelope
// controlling the depth of the first global LFO's route to the synth's pan; and the first global LFO controlling the
// depth of a sample drum's route from velocity to volume.
inline int32_t envelopeToLfoToPan() {
	ParamDescriptor route;
	route.setToHaveParamAndTwoSources(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1, PatchSource::ENVELOPE_1);
	return static_cast<int32_t>(route.data);
}
inline int32_t lfoToVelocityToVolume() {
	ParamDescriptor route;
	route.setToHaveParamAndTwoSources(params::LOCAL_VOLUME, PatchSource::VELOCITY, PatchSource::LFO_GLOBAL_1);
	return static_cast<int32_t>(route.data);
}

// What's wrong with where a parameter's automation nodes are, which must run strictly up its loop from 0 to before its
// length: empty if nothing. Automation's checks freeze the firmware on nodes out of place
// (AutoParam::homogenizeRegion(), "iiii" and "E433"), and its interpolation divides by the distance between them.
inline std::string nodesMisplacedIn(const AutoParam& automation, int32_t length) {
	std::string wrong;
	for (int32_t i = 0; i < automation.nodeCount(); ++i) {
		const int32_t pos = automation.nodeAt(i)->pos;
		if (pos < 0 || pos >= length || (i > 0 && pos <= automation.nodeAt(i - 1)->pos)) {
			wrong +=
			    "node " + std::to_string(i) + " at " + std::to_string(pos) + " of " + std::to_string(length) + "; ";
		}
	}
	return wrong;
}

// The automation editor on one parameter of a clip, the clip 192 ticks unless said otherwise: the grid's sixteen pads,
// twelve to a pad, a page.
class ParamEditor {
public:
	ParamEditor(Instruments& world, Clip* clip, params::Kind kind, int32_t id, int32_t length = 192)
	    : world_(world), clip_(clip) {
		world.song->setCurrentClip(clip);
		clip->loopLength = length;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		automationView.onArrangerView = false;
		automationView.navSysId = NAVIGATION_CLIP;
		start(kind, id);
	}
	// The automation editor on one of the arrangement's parameters, the arrangement 192 ticks long.
	ParamEditor(Instruments& world, params::Kind kind, int32_t id) : world_(world), clip_(world.synth_clip) {
		world.song->setCurrentClip(world.synth_clip);
		// Reached from the arranger, which marks the song as in it, so play plays the arrangement
		// (ArrangerView::focusRegained(), PlaybackHandler::decideOnCurrentPlaybackMode()).
		world.song->lastClipInstanceEnteredStartPos = 0;
		const int32_t i = world.synth->clipInstances.insertAtKey(0);
		ClipInstance* instance = world.synth->clipInstances.getElement(i);
		instance->length = 192;
		instance->clip = world.synth_clip;
		world.song->xZoom[NAVIGATION_ARRANGEMENT] = 12;
		world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		automationView.onArrangerView = true;
		automationView.navSysId = NAVIGATION_ARRANGEMENT;
		world.song->lastSelectedParamID = id;
		world.song->lastSelectedParamKind = kind;
		start(kind, id);
	}
	~ParamEditor() {
		// The copied automation outlives the clip it came from, until the next copy.
		if (automationView.copiedParamAutomation.nodes != nullptr) {
			delugeDealloc(automationView.copiedParamAutomation.nodes);
			automationView.copiedParamAutomation = {};
		}
		view.setActiveModControllableTimelineCounter(nullptr);
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.interpolation = FlashStorage::automationInterpolate;
		automationView.onArrangerView = false;
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	ParamEditor(const ParamEditor&) = delete;
	ParamEditor& operator=(const ParamEditor&) = delete;
	ParamEditor(ParamEditor&&) = delete;
	ParamEditor& operator=(ParamEditor&&) = delete;

	// The parameter's knob position, 0 to 128 (-128 to 128 for a route), at a position, as its automation plays it.
	[[nodiscard]] int32_t at(int32_t pos) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->paramCollection->paramValueToKnobPos(param->autoParam->getValuePossiblyAtPos(pos, param), param)
		       + kKnobPosOffset;
	}
	// The knob position of each of the grid's sixteen steps, at its start, on the first page or one from a position.
	[[nodiscard]] std::array<int32_t, kDisplayWidth> steps(int32_t page_start = 0) const {
		std::array<int32_t, kDisplayWidth> values{};
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			values.at(x) = at(page_start + (x * 12));
		}
		return values;
	}
	// The parameter's knob position as it is now, which the sound plays.
	[[nodiscard]] int32_t now() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->paramCollection->paramValueToKnobPos(param->autoParam->getCurrentValue(), param) + kKnobPosOffset;
	}
	// What's wrong with where the parameter's automation nodes are, which must run strictly up the loop from 0 to
	// before its length: empty if nothing.
	[[nodiscard]] std::string nodesMisplaced() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param == nullptr ? "" : nodesMisplaced(param->getLoopLength());
	}
	// The same, before a length of one's own: for the song's, whose loop is the largest position, the longest
	// arrangement (kMaxSequenceLength).
	[[nodiscard]] std::string nodesMisplaced(int32_t length) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		if (param == nullptr || param->autoParam == nullptr) {
			return "";
		}
		return nodesMisplacedIn(*param->autoParam, length);
	}
	// The positions of the parameter's automation nodes, in order, for a trace.
	[[nodiscard]] std::string nodes() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		std::string positions;
		for (int32_t i = 0; param != nullptr && param->autoParam != nullptr && i < param->autoParam->nodeCount(); ++i) {
			positions += (i == 0 ? "" : " ") + std::to_string(param->autoParam->nodeAt(i)->pos);
		}
		return positions;
	}
	[[nodiscard]] bool automated() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->autoParam->isAutomated();
	}
	// Another of the clip's parameters, as the editor would edit it.
	[[nodiscard]] AutoParam* other(params::Kind kind, int32_t id) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		return automationView.getModelStackWithParamForClip(stack, clip_, id, kind)->autoParam;
	}

private:
	void start(params::Kind kind, int32_t id) {
		clip_->lastSelectedParamID = id;
		clip_->lastSelectedParamKind = kind;
		// A route is chosen with its source furthest from the parameter, which names it
		// (AutomationView::handleParameterSelection()).
		if (kind == params::Kind::PATCH_CABLE) {
			ParamDescriptor route;
			route.data = static_cast<uint32_t>(id);
			clip_->lastSelectedPatchSource = route.getBottomLevelSource();
		}
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.interpolation = FlashStorage::automationInterpolate;
		deluge::gui::setRootUILowLevel(&automationView);
		// The clip's knobs, or the song's on the arrangement, are the ones the editor turns, as when it regains focus
		// (AutomationView::focusRegained()).
		if (automationView.onArrangerView) {
			currentSong->affectEntire = true;
			view.setActiveModControllableTimelineCounter(currentSong);
		}
		else {
			view.setActiveModControllableTimelineCounter(clip_);
		}
		// Shown as when chosen (AutomationView::handleParameterSelection()).
		automationView.displayAutomation(true);
	}
	ModelStackWithAutoParam* lane(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		if (automationView.onArrangerView) {
			ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
			return currentSong->getModelStackWithParam(stack, currentSong->lastSelectedParamID);
		}
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		return automationView.getModelStackWithParamForClip(stack, clip_);
	}

	Instruments& world_;
	Clip* clip_;
};
} // namespace

namespace {
// Playback on the internal clock, as pressing play starts it, for as long as this lives: one clip alone, the synth's
// unless said otherwise, or the arrangement, for the song's parameters, and no MIDI clock sent.
class Playback {
public:
	explicit Playback(Instruments& world) : Playback(world, world.synth_clip) {}
	// For nullptr, the arrangement, which plays the song's parameters.
	Playback(Instruments& world, Clip* clip)
	    : world_(world), clip_(clip), midi_clock_(playbackHandler.midiOutClockEnabled) {
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* other = world.song->sessionClips.getClipAtIndex(i);
			other->activeIfNoSolo = other == clip;
		}
		playbackHandler.midiOutClockEnabled = false;
		// The value playing, not one at a position edited in the clip view (View::setModRegion()).
		view.setModRegion();
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playback() {
		stop();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
	}
	Playback(const Playback&) = delete;
	Playback& operator=(const Playback&) = delete;
	Playback(Playback&&) = delete;
	Playback& operator=(Playback&&) = delete;

	// Plays on for some samples, as the audio engine does: each tick actioned as it falls due
	// (AudioEngine::tickSongFinalizeWindows(), which the tests don't build), and the automation interpolated through
	// each render window between them, as the render does (tickSamples()).
	void play(uint32_t samples) {
		const uint32_t end = AudioEngine::audioSampleTimer + samples;
		while (true) {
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
				break;
			}
			tickSamples(static_cast<int32_t>(window));
			AudioEngine::audioSampleTimer += window;
		}
	}
	// The play button pressed again: playback ends (PlaybackHandler::endPlayback()).
	void stop() {
		if (!stopped_) {
			playbackHandler.endPlayback();
			stopped_ = true;
		}
	}
	// What the UI timer does if it's due, as it is once a parameter of the knobs' has changed: it shows the value in
	// the automation editor, and is done (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION). Whether it was.
	static bool runAutomationTimer() {
		view.handleParamAutomationNotice();
		if (!uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION)) {
			return false;
		}
		uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
		displayAutomation();
		return true;
	}
	// What the UI timer does once the automation playing has changed a parameter of the knobs': it shows the value
	// in the automation editor (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION).
	static bool showAutomation() {
		view.handleParamAutomationNotice();
		const bool due = uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION);
		displayAutomation();
		return due;
	}

private:
	// What the UI timer refreshes (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION): the automation editor
	// while it's showing, otherwise the gold knobs' indicators.
	static void displayAutomation() {
		if ((getCurrentUI() == &automationView || deluge::gui::getRootUI() == &automationView)
		    && automationView.inAutomationEditor()) {
			automationView.displayAutomation();
		}
		else {
			view.displayAutomation();
		}
	}

	// A window's automation interpolated, as the output's render does: a synth's (SoundInstrument::renderOutput()), a
	// kit's or an audio output's (GlobalEffectableForClip::renderOutput()), with each of a kit's sound drums' rows
	// (Kit::renderGlobalEffectableForClip()), or the song's, in the arrangement (Song::renderAudio()). A MIDI or CV
	// clip's automation moves only on its ticks (Clip::processCurrentPos()).
	void tickSamples(int32_t window) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStack* stack = setupModelStackWithSong(memory.data(), world_.song);
		if (clip_ == nullptr) {
			world_.song->paramManager.tickSamples(window, world_.song->addToModelStack(stack));
			return;
		}
		if (clip_->output->type == OutputType::MIDI_OUT || clip_->output->type == OutputType::CV) {
			return;
		}
		ModelStackWithTimelineCounter* timeline_stack = stack->addTimelineCounter(clip_);
		clip_->paramManager.tickSamples(window, timeline_stack->addOtherTwoThingsButNoNoteRow(
		                                            clip_->output->toModControllable(), &clip_->paramManager));
		if (clip_->output->type != OutputType::KIT) {
			return;
		}
		auto& rows = static_cast<InstrumentClip*>(clip_)->noteRows;
		for (int32_t i = 0; i < rows.getNumElements(); ++i) {
			NoteRow* row = rows.getElement(i);
			if (row->drum != nullptr && row->drum->type == DrumType::SOUND) {
				row->paramManager.tickSamples(window, timeline_stack->addNoteRow(i, row)->addOtherTwoThings(
				                                          static_cast<SoundDrum*>(row->drum), &row->paramManager));
			}
		}
	}

	// The samples the device renders at a time.
	static constexpr uint32_t kRenderWindow = 128;
	Instruments& world_;
	Clip* clip_;
	bool midi_clock_;
	bool stopped_ = false;
};
// The samples a tick takes at the Instruments' tempo, and a step's.
constexpr uint32_t kSamplesPerTick = 2205;
constexpr uint32_t kSamplesPerStep = 12 * kSamplesPerTick;
} // namespace
