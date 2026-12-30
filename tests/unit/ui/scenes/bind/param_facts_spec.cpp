// The facts the UI reads about a param it names by plugin and target, held against the runtime numbering's
// kind-keyed answers for every row of both tables.

#include "host/chains/params.h"
#include "host/params/rows.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/scenes/bind/param_facts.h"

#include <cstdint>
#include <optional>

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.note_devices.arp.params;

using namespace deluge;
using plugin::ParamId;
using plugin::ParamKind;
using project::OwnerPlugin;
using project::ParamSpace;
using project::PluginParam;
namespace classic = instruments::classic;
namespace chains = host::chains;
namespace bind = ui::scenes::bind;

namespace {
PluginParam engine(OwnerPlugin plugin, ParamId id) {
	return {.plugin = plugin, .target = {.space = ParamSpace::ENGINE, .id = id}};
}
} // namespace

// clang-format off
describe param_facts("a param's facts by plugin and id", ${
	it("answers every instrument param as its kind-keyed lookup does", _ {
		for (const plugin::ParamInfo& row : classic::params::kParams) {
			const std::optional<classic::params::RuntimeSlot> slot = classic::params::runtime_slot(row.id);
			expect(slot.has_value()).to_be_true();
			const ParamKind kind = slot->set == classic::params::RuntimeSet::Patched ? ParamKind::Patched : ParamKind::UnpatchedSound;
			const PluginParam p = engine(OwnerPlugin::INSTRUMENT, row.id);
			expect(bind::is_patched(p)).to_equal(kind == ParamKind::Patched);
			expect(bind::is_cable(p)).to_be_false();
			expect(bind::is_bipolar(p)).to_equal(deluge::host::params::is_bipolar_at(kind, slot->index));
			expect(bind::is_stutter_rate(p)).to_equal(deluge::host::params::is_stutter_rate_at(kind, slot->index));
			expect(bind::is_arp_rhythm(p)).to_be_false(); // the rhythm is the arp's own param
			expect(bind::info_of(p)).to_equal(deluge::host::params::param_row_at(kind, slot->index));
		}
	});
	it("answers every chain param as its kind-keyed lookup does", _ {
		for (const plugin::ParamInfo& row : chains::kParams) {
			const std::optional<uint8_t> index = chains::find_runtime_index(row.id);
			expect(index.has_value()).to_be_true();
			const PluginParam p = engine(OwnerPlugin::GLOBAL_EFFECTABLE, row.id);
			expect(bind::is_patched(p)).to_be_false();
			expect(bind::is_cable(p)).to_be_false();
			expect(bind::is_bipolar(p)).to_equal(deluge::host::params::is_bipolar_at(ParamKind::UnpatchedGlobal, *index));
			expect(bind::is_stutter_rate(p)).to_equal(deluge::host::params::is_stutter_rate_at(ParamKind::UnpatchedGlobal, *index));
			expect(bind::is_arp_rhythm(p)).to_be_false();
			expect(bind::info_of(p)).to_equal(deluge::host::params::param_row_at(ParamKind::UnpatchedGlobal, *index));
		}
	});
	it("answers an arp param on either owner from the arp's table", _ {
		for (const OwnerPlugin owner : {OwnerPlugin::INSTRUMENT, OwnerPlugin::GLOBAL_EFFECTABLE}) {
			for (const deluge::note_devices::arp::params::Param& row : deluge::note_devices::arp::params::kParams) {
				const PluginParam p{.plugin = owner, .target = {.space = ParamSpace::ARP, .id = row.info.id}};
				expect(bind::info_of(p)).to_equal(&deluge::note_devices::arp::params::kParamInfos[row.info.id.value]);
				expect(bind::is_arp_rhythm(p)).to_equal(row.info.id == deluge::note_devices::arp::params::kRhythm);
				expect(bind::is_patched(p)).to_be_false();
				expect(bind::is_cable(p)).to_be_false();
				expect(bind::is_bipolar(p)).to_be_false();
			}
		}
	});
	it("holds a cable's depth bipolar, unpatched and rowless", _ {
		const ParamId depth = classic::cable_depth_of(instruments::classic::patch::PatchSource::LfoGlobal1,
		                                              classic::cable_target_of(classic::params::kLpfFrequency));
		const PluginParam p = engine(OwnerPlugin::INSTRUMENT, depth);
		expect(bind::is_cable(p)).to_be_true();
		expect(bind::is_bipolar(p)).to_be_true();
		expect(bind::is_patched(p)).to_be_false();
		expect(bind::info_of(p)).to_be_null();
		expect(deluge::host::params::is_bipolar_at(ParamKind::PatchCable, classic::cable_word_of(depth))).to_be_true();
	});
	it("names a cable onto a patched param by the param's runtime index", _ {
		for (uint32_t i = 0; i < classic::params::kParamBlocks[0].count; i++) {
			const uint8_t index = classic::params::runtime_slot(ParamId{i})->index;
			expect(classic::cable_target_of(ParamId{i}).word).to_equal(instruments::classic::patch::CableTarget::param(index).word);
		}
	});
	it("holds the expression axes and a CC to the kind-keyed answers", _ {
		for (uint32_t axis = 0; axis < 3; axis++) {
			const PluginParam p{.plugin = OwnerPlugin::INSTRUMENT, .target = {.space = ParamSpace::EXPRESSION, .id = ParamId{axis}}};
			expect(bind::is_bipolar(p)).to_equal(deluge::host::params::is_bipolar_at(ParamKind::Expression, axis));
			expect(bind::info_of(p)).to_be_null();
			expect(bind::is_patched(p)).to_be_false();
		}
		const PluginParam cc{.plugin = OwnerPlugin::INSTRUMENT, .target = {.space = ParamSpace::MIDI_CC, .id = ParamId{74}}};
		expect(bind::is_bipolar(cc)).to_be_false();
		expect(bind::info_of(cc)).to_be_null();
		expect(bind::is_cable(cc)).to_be_false();
	});
	it("reads an address in its owner's plugin", _ {
		const project::ParamAddress address = project::ParamAddress::of(project::OwnerId::song(), project::engine_target(chains::param::kStutterRate.value));
		const PluginParam p = bind::plugin_param_of(OwnerPlugin::GLOBAL_EFFECTABLE, address);
		expect(p.plugin).to_equal(OwnerPlugin::GLOBAL_EFFECTABLE);
		expect(p.target.id).to_equal(chains::param::kStutterRate);
		expect(bind::is_stutter_rate(p)).to_be_true();
	});
});
// clang-format on

CPPSPEC_SPEC(param_facts)
