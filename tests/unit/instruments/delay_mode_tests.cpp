// The delay's mode (DelayMode): whether its amount is also its feedback, or that has its own control.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/settings/runtime_feature_settings.h"
#include "modulation/automation/auto_param.h"
#include "song_files.h"
#include <array>
#include <string>

namespace {

constexpr int32_t kAmount = 0x10000000;
constexpr int32_t kOther = -0x20000000;
constexpr int32_t kOff = -2147483648;
constexpr int32_t kFeedback = params::UNPATCHED_DELAY_FEEDBACK;

AutoParam& amountOf(ParamManager& manager) {
	UnpatchedParamSet* unpatched = manager.getUnpatchedParamSet();
	return unpatched->getParamKind() == params::Kind::UNPATCHED_SOUND
	           ? manager.getPatchedParamSet()->params[params::GLOBAL_DELAY_FEEDBACK]
	           : unpatched->params[params::UNPATCHED_DELAY_AMOUNT];
}
// The value Reset Param Values gives the feedback back.
int32_t feedbackBaseline(ModControllableAudio& owner, ParamManager& manager) {
	return owner.getPresetValue(manager.getUnpatchedParamSet()->getParamKind(), kFeedback);
}
AutoParam& feedbackOf(ParamManager& manager) {
	return manager.getUnpatchedParamSet()->params[kFeedback];
}

// Sets the preference for new sounds, putting it back after the test.
class Preference {
public:
	explicit Preference(RuntimeFeatureStateNewDelayMode mode) {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::NewDelayMode, static_cast<uint32_t>(mode));
	}
	~Preference() {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::NewDelayMode,
		                           static_cast<uint32_t>(RuntimeFeatureStateNewDelayMode::Macro));
	}
	Preference(const Preference&) = delete;
	Preference& operator=(const Preference&) = delete;
	Preference(Preference&&) = delete;
	Preference& operator=(Preference&&) = delete;
};

// Each thing with a delay, with the output it's on and its parameters.
struct Owned {
	ModControllableAudio* owner;
	Output* output;
	ParamManager* manager;
};
std::array<Owned, 5> everyDelay(Instruments& world) {
	return {{{world.synth, world.synth, &world.synth_clip->paramManager},
	         {world.drum, world.kit, &world.row->paramManager},
	         {world.kit, world.kit, &world.kit_clip->paramManager},
	         {world.audio, world.audio, &world.audio_clip->paramManager},
	         {&world.song->globalEffectable, nullptr, &world.song->paramManager}}};
}

void setAmount(ModControllableAudio& owner, ParamManager& manager, int32_t value) {
	amountOf(manager).setCurrentValueBasicForSetup(value);
	owner.bindPresetValues(&manager);
}

} // namespace

TEST_GROUP(DelayModeTests){};

// Nobody has chosen a mode for anything new, so the amount is the feedback, and the files say nothing of a mode.
TEST(DelayModeTests, TheDefaultIsTheAmountAloneAndWritesNoMode) {
	Instruments world;
	for (Owned const& delay : everyDelay(world)) {
		CHECK(delay.owner->delay.mode == DelayMode::UNSET);
		CHECK_EQUAL(kOff, feedbackOf(*delay.manager).getCurrentValue());
	}
	setAmount(*world.kit, world.kit_clip->paramManager, kAmount);
	const Delay::State state = world.kit->createDelayWorkingState(world.kit_clip->paramManager, false, false);
	CHECK(state.delayAmount > 0);
	CHECK_EQUAL(state.delayAmount, state.delayFeedbackAmount);
	const std::string text = save(*world.song);
	CHECK_EQUAL(std::string::npos, text.find("mode=\"macro\""));
	CHECK_EQUAL(std::string::npos, text.find("mode=\"feedback\""));
}

// The feedback getting its own control changes nothing heard, whatever the delay is on: it starts as the amount. Each
// then moves alone.
TEST(DelayModeTests, TheFeedbackStartsAsTheAmount) {
	Instruments world;
	for (Owned const& delay : everyDelay(world)) {
		setAmount(*delay.owner, *delay.manager, kAmount);
		delay.owner->setDelayMode(world.song, delay.output, DelayMode::FEEDBACK);
		CHECK(delay.owner->delay.mode == DelayMode::FEEDBACK);
		CHECK_EQUAL(kAmount, amountOf(*delay.manager).getCurrentValue());
		CHECK_EQUAL(kAmount, feedbackOf(*delay.manager).getCurrentValue());
	}
	ParamManager& manager = world.kit_clip->paramManager;
	const Delay::State before = world.kit->createDelayWorkingState(manager, false, false);
	CHECK_EQUAL(before.delayAmount, before.delayFeedbackAmount);
	amountOf(manager).setCurrentValueBasicForSetup(kOther);
	const Delay::State after = world.kit->createDelayWorkingState(manager, false, false);
	CHECK(after.delayAmount < before.delayAmount);
	CHECK_EQUAL(before.delayFeedbackAmount, after.delayFeedbackAmount);
}

// Every clip of the output keeps its own delay, automation included, not just the one shown.
TEST(DelayModeTests, EachClipsFeedbackStartsAsItsOwnAmount) {
	Instruments world;
	setAmount(*world.synth, world.synth_clip->paramManager, kAmount);
	InstrumentClip* other = world.addArrangementClip();
	amountOf(other->paramManager).setCurrentValueBasicForSetup(kOther);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory)
	                                    ->addTimelineCounter(other)
	                                    ->addOtherTwoThingsButNoNoteRow(world.synth, &other->paramManager)
	                                    ->getPatchedAutoParamFromId(params::GLOBAL_DELAY_FEEDBACK);
	lane->autoParam->setLiveValuePossiblyForRegion(kAmount, lane, 24, 12);

	world.synth->setDelayMode(world.song, world.synth, DelayMode::FEEDBACK);

	CHECK_EQUAL(kAmount, feedbackOf(world.synth_clip->paramManager).getCurrentValue());
	CHECK_FALSE(feedbackOf(world.synth_clip->paramManager).isAutomated());
	AutoParam& amount = amountOf(other->paramManager);
	AutoParam& feedback = feedbackOf(other->paramManager);
	CHECK(amount.isAutomated());
	CHECK_EQUAL(amount.nodeCount(), feedback.nodeCount());
	for (int32_t i = 0; i < amount.nodeCount(); ++i) {
		CHECK_EQUAL(amount.nodeAt(i)->pos, feedback.nodeAt(i)->pos);
		CHECK_EQUAL(amount.getNodeValue(amount.nodeAt(i)), feedback.getNodeValue(feedback.nodeAt(i)));
	}
	CHECK_EQUAL(amount.getCurrentValue(), feedback.getCurrentValue());
}

// Automation drawn on the feedback before it was in use gives way to the amount's, leaving nothing allocated (which the
// test runner checks).
TEST(DelayModeTests, TheAmountReplacesAutomationDrawnOnAnUnusedFeedback) {
	Instruments world;
	ParamManager& manager = world.synth_clip->paramManager;
	setAmount(*world.synth, manager, kAmount);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory)
	                                    ->addTimelineCounter(world.synth_clip)
	                                    ->addOtherTwoThingsButNoNoteRow(world.synth, &manager)
	                                    ->getUnpatchedAutoParamFromId(kFeedback);
	lane->autoParam->setLiveValuePossiblyForRegion(kOther, lane, 24, 12);
	CHECK(feedbackOf(manager).isAutomated());
	world.synth->setDelayMode(world.song, world.synth, DelayMode::FEEDBACK);
	CHECK_FALSE(feedbackOf(manager).isAutomated());
	CHECK_EQUAL(kAmount, feedbackOf(manager).getCurrentValue());
}

// The baseline goes with the clips, so Reset Param Values gives each back a feedback matching the amount it gives back.
TEST(DelayModeTests, TheFeedbacksBaselineStartsAsTheAmounts) {
	Instruments world;
	*world.kit->getPresetValueStorage(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT) = kOther;
	*world.synth->getPresetValueStorage(params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK) = kOther;
	world.kit->setDelayMode(world.song, world.kit, DelayMode::FEEDBACK);
	world.synth->setDelayMode(world.song, world.synth, DelayMode::FEEDBACK);
	CHECK_EQUAL(kOther, feedbackBaseline(*world.kit, world.kit_clip->paramManager));
	CHECK_EQUAL(kOther, feedbackBaseline(*world.synth, world.synth_clip->paramManager));
}

// A delay that's off gets a feedback which repeats, so turning its amount up is heard as a delay.
TEST(DelayModeTests, ADelayThatsOffGetsSomeFeedback) {
	Instruments world;
	setAmount(*world.synth, world.synth_clip->paramManager, kOff);
	world.synth->setDelayMode(world.song, world.synth, DelayMode::FEEDBACK);
	CHECK_EQUAL(kOff, amountOf(world.synth_clip->paramManager).getCurrentValue());
	CHECK(feedbackOf(world.synth_clip->paramManager).getCurrentValue() > kOff);
}

// Trying the one-knob delay again and coming back doesn't lose the feedback set.
TEST(DelayModeTests, TheFeedbackSetIsKeptThroughMacro) {
	Instruments world;
	setAmount(*world.kit, world.kit_clip->paramManager, kAmount);
	world.kit->setDelayMode(world.song, world.kit, DelayMode::FEEDBACK);
	feedbackOf(world.kit_clip->paramManager).setCurrentValueBasicForSetup(kOther);
	world.kit->setDelayMode(world.song, world.kit, DelayMode::MACRO);
	const Delay::State macro = world.kit->createDelayWorkingState(world.kit_clip->paramManager, false, false);
	CHECK_EQUAL(macro.delayAmount, macro.delayFeedbackAmount);
	world.kit->setDelayMode(world.song, world.kit, DelayMode::FEEDBACK);
	CHECK_EQUAL(kOther, feedbackOf(world.kit_clip->paramManager).getCurrentValue());
}

// The modes load back with a song, and one saved without any isn't given the preference's.
TEST(DelayModeTests, ASongLoadsBackTheModesItWasSavedWith) {
	Instruments world;
	world.synth->setDelayMode(world.song, world.synth, DelayMode::FEEDBACK);
	world.kit->setDelayMode(world.song, world.kit, DelayMode::MACRO);
	std::string text = save(*world.song);

	Preference preference(RuntimeFeatureStateNewDelayMode::Feedback);
	Song* loaded = load(text);
	std::array<DelayMode, 3> modes{};
	for (int32_t i = 0; i < loaded->sessionClips.getNumElements(); ++i) {
		Output* output = loaded->sessionClips.getClipAtIndex(i)->output;
		const DelayMode mode = static_cast<ModControllableAudio*>(output->toModControllable())->delay.mode;
		if (output->type == OutputType::SYNTH) {
			modes[0] = mode;
		}
		else if (output->type == OutputType::KIT) {
			modes[1] = mode;
		}
		else if (output->type == OutputType::AUDIO) {
			modes[2] = mode;
		}
	}
	const DelayMode ofSong = loaded->globalEffectable.delay.mode;
	loaded->~Song();
	delugeDealloc(loaded);

	CHECK(modes[0] == DelayMode::FEEDBACK);
	CHECK(modes[1] == DelayMode::MACRO);
	CHECK(modes[2] == DelayMode::UNSET);
	CHECK(ofSong == DelayMode::UNSET);
}

// With the preference on Feedback, everything new has its own feedback, which repeats.
TEST(DelayModeTests, ThePreferenceIsForEverythingNew) {
	Preference preference(RuntimeFeatureStateNewDelayMode::Feedback);
	Instruments world;
	for (Owned const& delay : everyDelay(world)) {
		CHECK(delay.owner->delay.mode == DelayMode::FEEDBACK);
		CHECK(feedbackOf(*delay.manager).getCurrentValue() > kOff);
	}
}

// A preset saved without a mode takes the preference's too, sounding the same, unless something modulates its amount:
// that would no longer move its feedback.
TEST(DelayModeTests, APresetWithoutAModeTakesThePreferenceUnlessItsAmountIsModulated) {
	for (const bool modulated : {false, true}) {
		Instruments world;
		Preference preference(RuntimeFeatureStateNewDelayMode::Feedback);
		ParamManagerForTimeline manager;
		CHECK(manager.setupWithPatching() == Error::NONE);
		Sound::initParams(&manager);
		amountOf(manager).setCurrentValueBasicForSetup(kAmount);
		if (modulated) {
			ParamDescriptor amount;
			amount.setToHaveParamOnly(params::GLOBAL_DELAY_FEEDBACK);
			CHECK(manager.getPatchCableSet()->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, amount, nullptr, true)
			      != 255);
		}
		// Read from its file, its parameters are backed up until a clip takes them.
		auto* preset = create<SoundDrum>();
		world.kit->addDrum(preset);
		world.song->backUpParamManager(preset, world.kit_clip, &manager, true);
		world.song->setLoadedPresetDelayMode(preset);

		CHECK(preset->delay.mode == (modulated ? DelayMode::UNSET : DelayMode::FEEDBACK));
		ParamManager* read = world.song->getBackedUpParamManagerPreferablyWithClip(preset, world.kit_clip);
		CHECK(read != nullptr);
		CHECK_EQUAL(modulated ? kOff : kAmount, feedbackOf(*read).getCurrentValue());
		CHECK_EQUAL(modulated ? kOff : kAmount, feedbackBaseline(*preset, *read));
	}
}
