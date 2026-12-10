// A patch cable set's model list: the clip's cables in edit order, which the set compiles from every time and never
// rewrites with the compile's order (P5-4a2c3b2, decisions 2 and 3).

#include "instruments/classic/settings.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/mod_matrix_host.h"
#include "processing/sound/sound_instrument.h"
#include "project/instrument_slot.h"
#include "project/param_automation.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

using namespace deluge::ui::scenes;
namespace params = deluge::modulation::params;
using deluge::project::DocCable;
using deluge::synth::CablePolarity;
using deluge::synth::CableRecord;
using deluge::synth::CableTarget;

namespace {

CableTarget just(int32_t param) {
	return CableTarget::param(static_cast<uint8_t>(param));
}

/// The cable as the model's list holds it.
DocCable doc_cable(const CableRecord& record) {
	return {.depth = {static_cast<uint32_t>(PatchCableSet::getParamId(record.target, record.source))},
	        .polarity = static_cast<uint8_t>(record.polarity)};
}

/// The depth ids of @p cables, in order.
std::vector<uint32_t> ids_of(std::span<const DocCable> cables) {
	std::vector<uint32_t> ids;
	for (const DocCable& cable : cables) {
		ids.push_back(cable.depth.value);
	}
	return ids;
}

/// The depth ids of the set's compiled cables, in the compile's order.
std::vector<uint32_t> compiled_ids(const PatchCableSet& set) {
	std::vector<uint32_t> ids;
	for (const CableRecord& record : set.records().records()) {
		ids.push_back(doc_cable(record).depth.value);
	}
	return ids;
}

/// The ids of @p list without the cables that were there before the spec added any.
std::vector<uint32_t> added(std::vector<uint32_t> list, size_t before) {
	return {list.begin() + static_cast<std::ptrdiff_t>(before), list.end()};
}

bool set_mode(spec::SongFixture& f, deluge::instruments::classic::SynthMode mode) {
	deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
	const std::optional<deluge::serialization::Value> value = deluge::instruments::classic::canonical_setting(
	    "mode", deluge::serialization::Value::makeScalar(std::string(deluge::instruments::classic::to_string(mode))));
	if (!value) {
		return false;
	}
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::SetEngineSetting edit{slot, "mode", *value};
	return deluge::edits::apply(ctx, edit) == Error::NONE;
}

SoundInstrument& synth_of(spec::SongFixture& f) {
	return *static_cast<SoundInstrument*>(f.instrument);
}

// A: always usable. B: a local source to a global param, never usable. C: always usable.
const CableRecord kA{PatchSource::Random, just(params::LOCAL_LPF_FREQ), CablePolarity::Bipolar};
const CableRecord kB{PatchSource::Envelope1, just(params::GLOBAL_DELAY_RATE), CablePolarity::Bipolar};
const CableRecord kC{PatchSource::Random, just(params::LOCAL_PITCH_ADJUST), CablePolarity::Bipolar};
// P: usable in subtractive, not in FM. Q: always usable.
const CableRecord kP{PatchSource::Envelope1, just(params::LOCAL_OSC_A_PHASE_WIDTH), CablePolarity::Bipolar};
const CableRecord kQ{PatchSource::Random, just(params::LOCAL_LPF_RESONANCE), CablePolarity::Bipolar};

} // namespace

// clang-format off
describe cable_model_order("a patch cable set's model list", ${
	it("keeps edit order in the model while the compile reorders the player", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		const size_t before = set.cableList().size();
		ModMatrixHost matrix{synth_of(f), f.clip->paramManager};
		expect(matrix.addCable(kA).has_value()).to_be_true();
		expect(matrix.addCable(kB).has_value()).to_be_true();
		expect(matrix.addCable(kC).has_value()).to_be_true();
		const std::vector<uint32_t> edit_order{doc_cable(kA).depth.value, doc_cable(kB).depth.value,
		                                       doc_cable(kC).depth.value};
		expect(added(ids_of(set.cableList()), before)).to_equal(edit_order);
		// B can't be patched: the compile moves it to the unusable end, behind C.
		std::vector<uint32_t> ours;
		for (const uint32_t id : compiled_ids(set)) {
			if (std::ranges::find(edit_order, id) != edit_order.end()) {
				ours.push_back(id);
			}
		}
		expect(ours).to_equal(std::vector<uint32_t>{doc_cable(kA).depth.value, doc_cable(kC).depth.value,
		                                            doc_cable(kB).depth.value});
		expect(static_cast<size_t>(set.numUsablePatchCables)).to_equal(compiled_ids(set).size() - 1);
	});

	it("compiles from the model order every time, not from the last compile", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		ModMatrixHost matrix{synth_of(f), f.clip->paramManager};
		expect(matrix.addCable(kP).has_value()).to_be_true();
		expect(matrix.addCable(kQ).has_value()).to_be_true();
		const std::vector<uint32_t> subtractive = compiled_ids(set);
		const std::vector<uint32_t> list = ids_of(set.cableList());
		// In FM, P can't be patched, so the compile puts Q ahead of it.
		expect(set_mode(f, deluge::instruments::classic::SynthMode::Fm)).to_be_true();
		set.setupPatching(synth_of(f), f.clip->paramManager);
		expect(compiled_ids(set)).not_().to_equal(subtractive);
		// Back in subtractive, both are usable: the compile starts from the model's order again.
		expect(set_mode(f, deluge::instruments::classic::SynthMode::Subtractive)).to_be_true();
		set.setupPatching(synth_of(f), f.clip->paramManager);
		expect(compiled_ids(set)).to_equal(subtractive);
		expect(ids_of(set.cableList())).to_equal(list); // no compile reorders the model
	});

	it("hands a set's own list to an empty slot on its first bind", _ {
		ParamManagerForTimeline pm;
		expect(pm.setupWithPatching()).to_equal(Error::NONE);
		PatchCableSet& set = *pm.getPatchCableSet();
		set.appendCable(kA);
		set.appendCable(kC);
		std::vector<DocCable> slot;
		set.bindCables(slot);
		expect(ids_of(slot)).to_equal(std::vector<uint32_t>{doc_cable(kA).depth.value, doc_cable(kC).depth.value});
		expect(ids_of(set.cableList())).to_equal(ids_of(slot));
	});

	it("builds from a slot that already holds a list: the model's list wins", _ {
		ParamManagerForTimeline pm;
		expect(pm.setupWithPatching()).to_equal(Error::NONE);
		PatchCableSet& set = *pm.getPatchCableSet();
		set.appendCable(kA);
		std::vector<DocCable> slot{doc_cable(kC), doc_cable(kA)};
		set.bindCables(slot);
		const std::vector<uint32_t> model{doc_cable(kC).depth.value, doc_cable(kA).depth.value};
		expect(ids_of(slot)).to_equal(model);
		expect(ids_of(set.cableList())).to_equal(model);
		expect(compiled_ids(set)).to_equal(model);
	});
});

CPPSPEC_SPEC(cable_model_order)
