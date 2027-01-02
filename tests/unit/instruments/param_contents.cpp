// The values a song's or a preset's parameters hold, set apart from one another and listed, to check a file loads back
// with each as it was saved (param_contents.h).
#include "param_contents.h"
#include "CppUTest/TestHarness.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include <algorithm>
#include <array>
#include <format>
#include <iterator>

namespace param_contents {
// A value for each parameter, unlike any other in the song and unlike any default. The count wraps, in unsigned
// arithmetic, and each value is its bits as a signed one.
int32_t distinct(uint32_t& next) {
	next += 0x00A5A5A5U;
	return static_cast<int32_t>(next);
}

namespace {
// The parameters a set's owner has: a sound's unpatched set has room for an output's.
int32_t usedParams(ParamSet& set) {
	return set.getParamKind() == params::Kind::UNPATCHED_SOUND ? params::UNPATCHED_SOUND_MAX_NUM : set.getNumParams();
}

// A parameter whose own value nothing sets, so a file doesn't hold it: a sound's volumes which only routes reach,
// velocity's and the sidechain's, fixed at 0 (Sound::initParams()); and the song's tempo, which follows the song's
// (Song::setBPM()).
bool isFixed(ParamSet& set, int32_t p) {
	switch (set.getParamKind()) {
	case params::Kind::PATCHED:
		return p == params::LOCAL_VOLUME || p == params::GLOBAL_VOLUME_POST_REVERB_SEND;
	case params::Kind::UNPATCHED_GLOBAL:
		return p == params::UNPATCHED_TEMPO;
	default:
		return false;
	}
}

// A curve's current value isn't saved: a loaded one starts at what it plays at the loop start, the value of its node
// there or else of its last node, held across the loop to the first. A MIDI clip's CC instead starts at its clip value.
int32_t valueAtLoopStart(AutoParam& param) {
	const ParamNode* first = param.nodeAt(0);
	if (first->pos == 0) {
		return param.getNodeValue(first);
	}
	// Ramping into the first node, the value at the loop start would be part way between.
	CHECK_FALSE(first->interpolated);
	return param.getNodeValue(param.nodeAt(param.nodeCount() - 1));
}

// A parameter's value as saved, as a load gives it back, or as it was read.
int32_t current(AutoParam& param, bool saved) {
	return saved && param.isAutomated() ? valueAtLoopStart(param) : param.getCurrentValue();
}

std::string nodes(AutoParam& param) {
	std::string text;
	for (int32_t i = 0; i < param.nodeCount(); ++i) {
		const ParamNode* node = param.nodeAt(i);
		text += std::format(" {}:{}{}", node->pos, param.getNodeValue(node), node->interpolated ? "~" : "");
	}
	return text;
}

} // namespace

// Sets each parameter of each of a parameter manager's collections to a distinct value: its parameter sets, its
// routes' strengths and its MIDI CCs.
void setAll(ParamManager& manager, uint32_t& next) {
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM && manager.summaries[i].paramCollection != nullptr; ++i) {
		ParamCollection* collection = manager.summaries[i].paramCollection;
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE: {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				// A route's strength is within +-2^30.
				cables->patchCables[c].param.setCurrentValueBasicForSetup(distinct(next) >> 2);
			}
			break;
		}
		case params::Kind::MIDI: {
			auto* ccs = static_cast<MIDIParamCollection*>(collection);
			for (int32_t c = 0; c < ccs->params.getNumElements(); ++c) {
				ccs->params.getElement(c)->param.setCurrentValueBasicForSetup(distinct(next));
			}
			break;
		}
		default: {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t p = 0; p < usedParams(*set); ++p) {
				if (!isFixed(*set, p)) {
					set->params[p].setCurrentValueBasicForSetup(distinct(next));
				}
			}
		}
		}
	}
}

// Everything a parameter manager holds, a line for each parameter: its value and its automation's nodes. Saved, an
// automated parameter's value is the one a load gives it.
namespace {
// The value a parameter is listed at: as it plays, or, for the song's, its own value. A song loads into session
// playback, which plays the song's own values, so a load leaves its automation to arrangement playback
// (Song::readFromFile()).
enum class Value { PLAYED, OWN };
int32_t listed(AutoParam& param, bool saved, Value value) {
	return value == Value::OWN ? param.getClipValue() : current(param, saved);
}

std::vector<std::string> contentsOf(std::string const& owner, ParamManager& manager, bool saved, params::Kind skip,
                                    Value value) {
	std::vector<std::string> lines;
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM && manager.summaries[i].paramCollection != nullptr; ++i) {
		ParamCollection* collection = manager.summaries[i].paramCollection;
		if (collection->getParamKind() == skip) {
			continue;
		}
		const auto kind = static_cast<int32_t>(collection->getParamKind());
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE: {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				PatchCable& cable = cables->patchCables[c];
				lines.push_back(std::format("{} route {}->{:x} {} {}{}", owner, static_cast<int32_t>(cable.from),
				                            cable.destinationParamDescriptor.data,
				                            static_cast<int32_t>(Polarity{cable.polarity}),
				                            listed(cable.param, saved, value), nodes(cable.param)));
			}
			break;
		}
		case params::Kind::MIDI: {
			auto* ccs = static_cast<MIDIParamCollection*>(collection);
			for (int32_t c = 0; c < ccs->params.getNumElements(); ++c) {
				MIDIParam* cc = ccs->params.getElement(c);
				lines.push_back(
				    std::format("{} CC {} {}{}", owner, cc->cc, cc->param.getCurrentValue(), nodes(cc->param)));
			}
			break;
		}
		default: {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t p = 0; p < usedParams(*set); ++p) {
				lines.push_back(std::format("{} kind {} param {} {}{}", owner, kind, p,
				                            listed(set->params[p], saved, value), nodes(set->params[p])));
			}
		}
		}
	}
	return lines;
}

// Everything the song's parameter managers hold: the song's, each clip's in the order the song has them, and each of a
// kit clip's rows'.
} // namespace

std::vector<std::string> contents(std::string const& owner, ParamManager& manager, bool saved, params::Kind skip) {
	return contentsOf(owner, manager, saved, skip, Value::PLAYED);
}

std::vector<std::string> contents(Song& song, bool saved) {
	std::vector<std::string> lines = contentsOf("song", song.paramManager, saved, params::Kind::NONE, Value::OWN);
	for (int32_t c = 0; c < song.sessionClips.getNumElements(); ++c) {
		Clip* clip = song.sessionClips.getClipAtIndex(c);
		std::string owner = std::format("clip {}", c);
		std::ranges::copy(contents(owner, clip->paramManager, saved), std::back_inserter(lines));
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				std::ranges::copy(contents(std::format("{} row {}", owner, r),
				                           instrument_clip->noteRows.getElement(r)->paramManager, saved),
				                  std::back_inserter(lines));
			}
		}
	}
	// A sound's routes load in the order the file lists them, not the order they were made.
	std::ranges::sort(lines);
	return lines;
}

// Adds a route to a sound's patch cables.
void addRoute(ParamManager& manager, PatchSource source, int32_t param) {
	ParamDescriptor destination;
	destination.setToHaveParamOnly(param);
	CHECK(manager.getPatchCableSet()->getPatchCableIndex(source, destination, nullptr, true) != 255);
}

// Automates a parameter over a step of a clip, as the automation editor writes a pad's step.
void automate(ModelStackWithAutoParam* stack, int32_t value, int32_t pos) {
	if (stack->autoParam == nullptr) {
		FAIL("no parameter to automate");
		return;
	}
	stack->autoParam->setLiveValuePossiblyForRegion(value, stack, pos, 12);
}

namespace {
// Automates one parameter after another: from the start, then a ramp to a node a third of the way, then a step two
// thirds of the way, each node's place moved along a little for each parameter.
class Automator {
public:
	Automator(ModelStackWithThreeMainThings* stack, int32_t length) : stack_(stack), length_(length) {}

	void automate(ParamCollection* collection, ParamCollectionSummary* summary, int32_t id,
	              std::array<int32_t, 3> values) {
		ModelStackWithAutoParam* param =
		    collection->getAutoParamFromId(stack_->addParamCollectionAndId(collection, summary, id), true);
		if (param == nullptr || param->autoParam == nullptr) {
			FAIL("no parameter to automate");
			return;
		}
		const int32_t old_value = param->autoParam->getCurrentValue();
		const int32_t shift = step_++ % (length_ / 6);
		CHECK(param->autoParam->setNodeAtPos(0, values[0], false) >= 0);
		CHECK(param->autoParam->setNodeAtPos((length_ / 3) + shift, values[1], true) >= 0);
		CHECK(param->autoParam->setNodeAtPos((2 * length_ / 3) + shift, values[2], false) >= 0);
		collection->notifyParamModifiedInSomeWay(param, old_value, true, false, true);
	}

	// Automates every parameter of a set that isn't fixed.
	void automateSet(ParamCollection* collection, ParamCollectionSummary* summary, uint32_t& next) {
		auto* set = static_cast<ParamSet*>(collection);
		for (int32_t p = 0; p < usedParams(*set); ++p) {
			// The song's tempo is automated in hundredths of a BPM (playback/tempo.h).
			if (set->getParamKind() == params::Kind::UNPATCHED_GLOBAL && p == params::UNPATCHED_TEMPO) {
				if (stack_->modControllable == &stack_->song->globalEffectable) {
					automate(collection, summary, p, {12000, 13725, 9050});
				}
			}
			else if (!isFixed(*set, p)) {
				automate(collection, summary, p, {distinct(next), distinct(next), distinct(next)});
			}
		}
	}

private:
	ModelStackWithThreeMainThings* stack_;
	int32_t length_;
	int32_t step_ = 0;
};
} // namespace

void automateAll(ModelStackWithThreeMainThings* stack, uint32_t& next, int32_t length) {
	Automator automator(stack, length);
	ParamManager* manager = stack->paramManager;
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM && manager->summaries[i].paramCollection != nullptr; ++i) {
		ParamCollectionSummary* summary = &manager->summaries[i];
		ParamCollection* collection = summary->paramCollection;
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE: {
			auto* cables = static_cast<PatchCableSet*>(collection);
			for (int32_t c = 0; c < cables->numPatchCables; ++c) {
				PatchCable& cable = cables->patchCables[c];
				CHECK(cable.destinationParamDescriptor.isJustAParam());
				ParamDescriptor route;
				route.setToHaveParamAndSource(cable.destinationParamDescriptor.getJustTheParam(), cable.from);
				// A route's strength is within +-2^30.
				automator.automate(collection, summary, static_cast<int32_t>(route.data),
				                   {distinct(next) >> 2, distinct(next) >> 2, distinct(next) >> 2});
			}
			break;
		}
		case params::Kind::MIDI:
			for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
				automator.automate(collection, summary, cc, {distinct(next), distinct(next), distinct(next)});
			}
			break;
		default:
			automator.automateSet(collection, summary, next);
		}
	}
}

std::string differences(std::vector<std::string> const& saved, std::vector<std::string> const& read) {
	std::vector<std::string> lost;
	std::ranges::set_difference(saved, read, std::back_inserter(lost));
	std::vector<std::string> gained;
	std::ranges::set_difference(read, saved, std::back_inserter(gained));
	std::string text;
	for (std::string const& line : lost) {
		text += "saved " + line + "\n";
	}
	for (std::string const& line : gained) {
		text += " read " + line + "\n";
	}
	return text;
}
} // namespace param_contents
