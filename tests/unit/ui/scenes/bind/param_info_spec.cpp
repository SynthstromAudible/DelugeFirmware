#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/param_info.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;

using namespace deluge;

// clang-format off
describe param_info("the descriptor rows a Deluge host's owners have", ${
	it("finds a sound's param in the instrument's rows and a kit's in the chain's", _ {
		const project::ParamTarget volume{.space = project::ParamSpace::ENGINE, .id = instruments::classic::params::kVolume};
		const plugin::ParamInfo* sound_row = ui::scenes::bind::deluge_param_info(plugin::kDelugeInstrument, volume);
		expect(sound_row).not_().to_be_null();
		expect(sound_row->id).to_equal(instruments::classic::params::kVolume);
		const project::ParamTarget chain_first{.space = project::ParamSpace::ENGINE, .id = host::chains::kParams[0].id};
		const plugin::ParamInfo* chain_row = ui::scenes::bind::deluge_param_info(plugin::kGlobalEffectable, chain_first);
		expect(chain_row).not_().to_be_null();
		expect(chain_row->id).to_equal(host::chains::kParams[0].id);
	});
	it("has no row for an id the plugin does not have", _ {
		const project::ParamTarget unknown{.space = project::ParamSpace::ENGINE, .id = plugin::ParamId{0xFFFF}};
		expect(ui::scenes::bind::deluge_param_info(plugin::kDelugeInstrument, unknown)).to_be_null();
		expect(ui::scenes::bind::deluge_param_info(plugin::kGlobalEffectable, unknown)).to_be_null();
	});
	it("has no row for a non-engine param or another plugin", _ {
		const project::ParamTarget expression{.space = project::ParamSpace::EXPRESSION, .id = instruments::classic::params::kVolume};
		expect(ui::scenes::bind::deluge_param_info(plugin::kDelugeInstrument, expression)).to_be_null();
		const project::ParamTarget volume{.space = project::ParamSpace::ENGINE, .id = instruments::classic::params::kVolume};
		expect(ui::scenes::bind::deluge_param_info(plugin::kDelugeEffects, volume)).to_be_null();
	});
});

CPPSPEC_SPEC(param_info)
