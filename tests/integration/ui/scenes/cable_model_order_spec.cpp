// A patch cable set's model list: the clip's cables in edit order, which the set compiles from every time and never
// rewrites with the compile's order (P5-4a2c3b2, decisions 2 and 3).

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host/sound_facts.h"
#include "instruments/classic/cable_codec.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/words.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_instrument.h"
#include "project/instrument_slot.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/song.h"
#include "storage/storage_manager.h"
#include "storage/value_serializer.h"
#include "support/cable_invariant.h"

#include "support/song_fixture.h"

#include "synth/modulation/cable.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/words.h"
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "serialization/value.h"
#include "synth/modulation/cable.h"
#include "synth/modulation/patch_source.h"
#include "synth/types/synth_mode.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppspec.hpp"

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
	if (list.size() < before) {
		return list; // fewer than were there: shown whole, so the comparison says so
	}
	return {list.begin() + static_cast<std::ptrdiff_t>(before), list.end()};
}

bool set_mode(spec::SongFixture& f, deluge::instruments::classic::SynthMode mode) {
	deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
	const std::optional<deluge::serialization::Value> value = deluge::instruments::classic::canonical_setting(
	    "mode", deluge::serialization::Value::make_text(std::string(deluge::instruments::classic::to_string(mode))));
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

/// The cable's depth id, as the codec reads a saved cable back.
uint32_t depth_of(const CableRecord& record) {
	return deluge::bridge::cable_depth(record.source, record.target).value;
}

/// The first member named @p name anywhere in @p value, or null.
const deluge::serialization::Value* find_member(const deluge::serialization::Value& value, std::string_view name) {
	if (value.is_map()) {
		if (const deluge::serialization::Value* found = value.find(name)) {
			return found;
		}
		for (const auto& entry : value.entries()) {
			if (const deluge::serialization::Value* found = find_member(entry.second, name)) {
				return found;
			}
		}
	}
	if (value.is_array()) {
		for (const deluge::serialization::Value& item : value.items()) {
			if (const deluge::serialization::Value* found = find_member(item, name)) {
				return found;
			}
		}
	}
	return nullptr;
}

/// The depth ids of the cables @p pm's sound saves, in the saved order.
std::vector<uint32_t> saved_ids(ParamManager& pm, deluge::instruments::classic::SynthMode mode) {
	ValueSerializer writer(ValueSerializer::Writes::ITEMS);
	{
		ActiveWriterScope scope(writer);
		writer.writeOpeningTagBeginning("sound", true);
		Sound::writeParamsToFile(writer, &pm, true, mode);
		writer.writeClosingTag("sound", true, true);
	}
	const std::optional<deluge::serialization::Value> written = writer.finish();
	std::vector<uint32_t> ids;
	const deluge::serialization::Value* cables = written ? find_member(*written, "patchCables") : nullptr;
	if (cables == nullptr) {
		return ids;
	}
	for (const deluge::instruments::classic::CableState& cable : deluge::instruments::classic::decode_cables(
	         *cables, [](const deluge::serialization::Value&) { return true; })) {
		ids.push_back(cable.depth().value);
	}
	return ids;
}

/// The fixture's synth, as an owner address (its clip's params).
deluge::project::ParamAddress owner_of(const spec::SongFixture& f) {
	return {.owner = deluge::project::OwnerId::instrument(f.clip->output->id().value_or(0)), .clip_id = f.clip->id()};
}

/// Add @p cable to the fixture's synth in the model, and let the player follow.
bool add(spec::SongFixture& f, const CableRecord& cable) {
	const bool added = deluge::edits::cables::add(*f.song, owner_of(f), cable).has_value();
	deluge::modulation::publishDirtyLanes(true);
	return added;
}

// A: always usable. B: a local source to a global param, never usable. C: always usable.
const CableRecord kA{PatchSource::Random, just(params::LOCAL_LPF_FREQ), CablePolarity::Bipolar};
const CableRecord kB{PatchSource::Envelope1, just(params::GLOBAL_DELAY_RATE), CablePolarity::Bipolar};
const CableRecord kC{PatchSource::Random, just(params::LOCAL_PITCH_ADJUST), CablePolarity::Bipolar};
// P: usable in subtractive, not in FM. Q: always usable.
const CableRecord kP{PatchSource::Envelope1, just(params::LOCAL_OSC_A_PHASE_WIDTH), CablePolarity::Bipolar};
const CableRecord kQ{PatchSource::Random, just(params::LOCAL_LPF_RESONANCE), CablePolarity::Bipolar};
const CableRecord kD{PatchSource::Random, just(params::LOCAL_HPF_FREQ), CablePolarity::Bipolar};

/// @brief A tree slot of @p model's for owner @p owner, with no clip, made empty; and its handle.
deluge::bridge::ParamStoreHandle scratch_slot(deluge::project::Song& model, uint32_t owner) {
	const deluge::bridge::ParamOwnerKey key =
	    deluge::project::BackedParamKey{.owner = deluge::project::OwnerId::instrument(owner)};
	(void)deluge::bridge::tree_slot(model, key);
	return {.model = &model, .owner = key};
}

} // namespace

// clang-format off
describe cable_model_order("a patch cable set's model list", ${
	it("keeps edit order in the model while the compile reorders the player", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		const size_t before = set.cableList().size();
		expect(add(f, kA)).to_be_true();
		expect(add(f, kB)).to_be_true();
		expect(add(f, kC)).to_be_true();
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
		expect(add(f, kP)).to_be_true();
		expect(add(f, kQ)).to_be_true();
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
		deluge::project::Song model;
		const deluge::bridge::ParamStoreHandle at = scratch_slot(model, 1);
		set.bindCables(at);
		const std::vector<DocCable>& slot = *at.cables();
		expect(ids_of(slot)).to_equal(std::vector<uint32_t>{doc_cable(kA).depth.value, doc_cable(kC).depth.value});
		expect(ids_of(set.cableList())).to_equal(ids_of(slot));
	});

	it("hands the set's list to a slot that holds another on a bind, as the depths are", _ {
		ParamManagerForTimeline pm;
		expect(pm.setupWithPatching()).to_equal(Error::NONE);
		PatchCableSet& set = *pm.getPatchCableSet();
		set.appendCable(kA);
		deluge::project::Song model;
		const deluge::bridge::ParamStoreHandle at = scratch_slot(model, 1);
		*at.cables() = {doc_cable(kC), doc_cable(kA)};
		set.bindCables(at);
		const std::vector<uint32_t> held{doc_cable(kA).depth.value};
		expect(ids_of(*at.cables())).to_equal(held);
		expect(ids_of(set.cableList())).to_equal(held);
		expect(compiled_ids(set)).to_equal(held);
	});

	it("binds a compiled set whose compile reordered its list without touching its routing", _ {
		ParamManagerForTimeline pm;
		expect(pm.setupWithPatching()).to_equal(Error::NONE);
		PatchCableSet& set = *pm.getPatchCableSet();
		set.appendCable(kA);
		set.appendCable(kB);
		set.appendCable(kC);
		// B unusable: the compile moves it behind C, the list keeps it second.
		set.setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{}.set(0).set(2));
		const std::vector<uint32_t> compiled = compiled_ids(set);
		expect(deluge::test::cables_follow_list(set)).to_be_true();
		deluge::project::Song model;
		set.bindCables(scratch_slot(model, 1));
		expect(compiled_ids(set)).to_equal(compiled);
		expect(deluge::test::cables_follow_list(set)).to_be_true();
		// Bound again, to an empty slot: the list goes with it, and the cables stay.
		const deluge::bridge::ParamStoreHandle other = scratch_slot(model, 2);
		set.bindCables(other);
		expect(ids_of(*other.cables())).to_equal(std::vector<uint32_t>{doc_cable(kA).depth.value, doc_cable(kB).depth.value,
		                                                      doc_cable(kC).depth.value});
		expect(compiled_ids(set)).to_equal(compiled);
		expect(deluge::test::cables_follow_list(set)).to_be_true();
	});

	it("edits the list the set reads, even where the model holds another slot for its owner", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		deluge::project::Song elsewhere;
		set.bindCables(scratch_slot(elsewhere, 1)); // the set's list leaves the owner's tree slot
		expect(add(f, kA)).to_be_true();
		expect(deluge::edits::cables::index_in(set.cableList(), kA.source, kA.target).has_value()).to_be_true();
		expect(set.getPatchCableIndex(kA.source, kA.target)).not_().to_equal(uint8_t{255});
		expect(deluge::test::cables_follow_list(set)).to_be_true();
	});
	it("saves cables in edit order", _ {
		spec::SongFixture f = spec::make_synth_song();
		const size_t before = f.clip->paramManager.getPatchCableSet()->cableList().size();
		expect(add(f, kA)).to_be_true();
		expect(add(f, kB)).to_be_true();
		expect(add(f, kC)).to_be_true();
		expect(added(saved_ids(f.clip->paramManager, synth_of(f).getSynthMode()), before))
		    .to_equal(std::vector<uint32_t>{depth_of(kA), depth_of(kB), depth_of(kC)});
	});

	it("saves an add after a removal of an earlier cable at the end", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		const size_t before = set.cableList().size();
		expect(add(f, kA)).to_be_true();
		expect(add(f, kB)).to_be_true();
		expect(add(f, kQ)).to_be_true();
		expect(add(f, kC)).to_be_true();
		const std::optional<size_t> a = deluge::edits::cables::index_in(set.cableList(), kA.source, kA.target);
		expect(a.has_value()).to_be_true();
		expect(deluge::edits::cables::remove(*f.song, owner_of(f), a.value_or(0)).has_value()).to_be_true();
		deluge::modulation::publishDirtyLanes(true);
		expect(add(f, kD)).to_be_true();
		expect(added(saved_ids(f.clip->paramManager, synth_of(f).getSynthMode()), before))
		    .to_equal(std::vector<uint32_t>{depth_of(kB), depth_of(kQ), depth_of(kC), depth_of(kD)});
	});

	it("saves an unbound manager's own list in edit order, and reads it back in that order", _ {
		ParamManagerForTimeline pm;
		expect(pm.setupWithPatching()).to_equal(Error::NONE);
		PatchCableSet& set = *pm.getPatchCableSet();
		set.appendCable(kA);
		set.appendCable(kB);
		set.appendCable(kC);
		// Compiled with B unusable: the compile puts it last, the list keeps it second.
		set.setupPatching(*pm.getPatchCableSetSummary(), std::bitset<kMaxNumPatchCables>{}.set(0).set(2));
		const std::vector<uint32_t> order{depth_of(kA), depth_of(kB), depth_of(kC)};
		expect(saved_ids(pm, deluge::instruments::classic::SynthMode::Subtractive)).to_equal(order);
	});

	it("duplicates a clip's cables whole, the unusable ones included", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		expect(add(f, kA)).to_be_true();
		expect(add(f, kP)).to_be_true();
		// In FM, P can't be patched.
		expect(set_mode(f, deluge::instruments::classic::SynthMode::Fm)).to_be_true();
		set.setupPatching(synth_of(f), f.clip->paramManager);
		ParamCollection* cloned = nullptr;
		expect(set.clone(cloned, true)).to_equal(Error::NONE);
		if (cloned != nullptr) {
			auto* copy = static_cast<PatchCableSet*>(cloned);
			expect(ids_of(copy->cableList())).to_equal(ids_of(set.cableList()));
			expect(copy->getPatchCableIndex(kP.source, kP.target)).not_().to_equal(uint8_t{255});
			copy->~PatchCableSet();
			delugeDealloc(cloned);
		}
	});
	it("lists the menu's cables in the model's order, before and after edits", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		const auto menu = [&] {
			std::vector<uint32_t> ids;
			for (const auto& cable : deluge::gui::shell_host::sound_facts().cables(owner_of(f))) {
				ids.push_back(cable.depth.value);
			}
			return ids;
		};
		const auto depths = [](std::span<const DocCable> cables) {
			std::vector<uint32_t> ids;
			for (const CableRecord& record : deluge::edits::cables::records_of(cables).records()) {
				ids.push_back(depth_of(record));
			}
			return ids;
		};
		expect(menu()).to_equal(depths(set.cableList()));
		expect(add(f, kA)).to_be_true();
		expect(add(f, kB)).to_be_true();
		expect(add(f, kC)).to_be_true();
		expect(menu()).to_equal(depths(deluge::edits::cables::list_at(*f.song, owner_of(f))));
	});
});

CPPSPEC_SPEC(cable_model_order)
