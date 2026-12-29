#include "ui/scenes/bind/ports/param_info.h"

#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/param_address.h"

import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace deluge::ui::scenes::bind {

const plugin::ParamInfo* deluge_param_info(plugin::PluginId plugin, const project::ParamTarget& target) {
	if (target.space == project::ParamSpace::ARP) {
		return plugin::find_param(note_devices::arp::params::kParamInfos,
		                          target.id); // an arp param's row, on any owner
	}
	if (target.space != project::ParamSpace::ENGINE) {
		return nullptr;
	}
	if (plugin == plugin::kDelugeInstrument) {
		return plugin::find_param(instruments::classic::params::kParams, target.id);
	}
	return plugin == plugin::kGlobalEffectable ? plugin::find_param(host::chains::kParams, target.id) : nullptr;
}

} // namespace deluge::ui::scenes::bind
