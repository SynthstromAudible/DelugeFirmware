#include "argparse.hpp"
#include "arp/element_names.h"
#include "host/chains/element_names.h"
#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/element_names.h"
#include "instruments/classic/naming.h"
#include "instruments/classic/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <span>
#include <string_view>
#include <utility>

#include <cppspec.hpp>

namespace plugin = deluge::plugin;
namespace classic = deluge::instruments::classic;
namespace chains = deluge::host::chains;

namespace {

/// Whether every row's id is in one of @p blocks, and no (group, name) repeats.
bool well_formed(std::span<const plugin::ParamElementName> names, std::span<const plugin::ParamBlock> blocks) {
	std::set<std::pair<std::string_view, std::string_view>> seen;
	return std::ranges::all_of(names, [&](const plugin::ParamElementName& row) {
		const bool stored =
		    std::ranges::any_of(blocks, [&](const plugin::ParamBlock& b) { return b.contains(row.id); });
		return stored && seen.insert({row.group, row.name}).second;
	});
}

} // namespace

// clang-format off
describe element_names("the names a param element gives each plugin's params", ${
	it("name only params the plugin stores, each name once", _ {
		expect(well_formed(classic::kElementNames, classic::kParamBlocks)).to_be_true();
		expect(well_formed(chains::kElementNames, std::span{&chains::kParamBlock, 1})).to_be_true();
	});

	it("give a sound and a host chain the same names and ids for the effects they share", _ {
		const auto shared = std::span{chains::kElementNames}.last(classic::kSharedEffectNames.size());
		expect(std::ranges::equal(shared, classic::kSharedEffectNames)).to_be_true();
	});

	it("are what each plugin's naming publishes", _ {
		expect(classic::kNaming.elements.data()).to_equal(classic::kElementNames.data());
		expect(chains::kNaming.elements.data()).to_equal(chains::kElementNames.data());
		expect(classic::kNaming.blocks.size()).to_equal(classic::kParamBlocks.size());
		expect(chains::kNaming.params.size()).to_equal(chains::kParams.size());
	});

	it("find a group's member and a flat attribute, and tell a group from a name", _ {
		expect(plugin::find_element_name(classic::kElementNames, "envelope2", "decay")->id)
		    .to_equal(classic::param::kEnv2Decay);
		expect(plugin::find_element_name(classic::kElementNames, {}, "volume")->id).to_equal(classic::param::kVolumePostFX);
		expect(plugin::find_element_name(classic::kElementNames, {}, "attack")).to_be_null();
		expect(plugin::is_element_group(chains::kElementNames, "delay")).to_be_true();
		expect(plugin::is_element_group(chains::kElementNames, "volume")).to_be_false();
	});

	it("name all sixteen of the arp's params, each once", _ {
		std::set<uint32_t> ids;
		for (const plugin::ParamElementName& row : deluge::arp::kElementNames) {
			ids.insert(row.id.value);
		}
		expect(ids.size()).to_equal(deluge::arp::kElementNames.size());
		expect(ids.size()).to_equal(std::size_t{16});
	});
});
// clang-format on

int element_names_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(element_names).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
