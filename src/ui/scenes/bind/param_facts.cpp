#include "ui/scenes/bind/param_facts.h"

#include "host/chains/params.h"
#include "host/params/rows.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"

import deluge.instruments.classic.params;
import deluge.note_devices.arp.params;

namespace deluge::ui::scenes::bind {

namespace {

bool is_engine(const project::PluginParam& p) {
	return p.target.space == project::ParamSpace::ENGINE;
}

bool is_chain(const project::PluginParam& p) {
	return p.plugin == project::OwnerPlugin::GLOBAL_EFFECTABLE;
}

} // namespace

const plugin::ParamInfo* info_of(const project::PluginParam& p) {
	if (p.target.space == project::ParamSpace::ARP) {
		return plugin::find_param(note_devices::arp::params::kParamInfos,
		                          p.target.id); // an arp param's row, on any owner
	}
	if (!is_engine(p) || is_cable(p)) {
		return nullptr;
	}
	return is_chain(p) ? plugin::find_param(host::chains::kParams, p.target.id)
	                   : plugin::find_param(instruments::classic::params::kParams, p.target.id);
}

bool is_cable(const project::PluginParam& p) {
	return is_engine(p) && !is_chain(p) && instruments::classic::is_cable_depth(p.target.id);
}

bool is_patched(const project::PluginParam& p) {
	return is_engine(p) && !is_chain(p) && instruments::classic::params::is_patched(p.target.id);
}

bool is_bipolar(const project::PluginParam& p) {
	switch (p.target.space) {
	case project::ParamSpace::MIDI_CC:
	case project::ParamSpace::ARP:
		return false;
	case project::ParamSpace::EXPRESSION:
		return p.target.id == deluge::host::params::kExpressionPitchBend;
	case project::ParamSpace::ENGINE:
		break;
	}
	if (is_cable(p)) {
		return true;
	}
	return is_chain(p) ? host::chains::is_bipolar(p.target.id) : instruments::classic::params::is_bipolar(p.target.id);
}

bool is_stutter_rate(const project::PluginParam& p) {
	if (!is_engine(p) || is_cable(p)) {
		return false;
	}
	return is_chain(p) ? host::chains::is_stutter_rate(p.target.id)
	                   : instruments::classic::params::is_stutter_rate(p.target.id);
}

bool is_arp_rhythm(const project::PluginParam& p) {
	return p.target.space == project::ParamSpace::ARP && note_devices::arp::params::is_rhythm(p.target.id);
}

} // namespace deluge::ui::scenes::bind
