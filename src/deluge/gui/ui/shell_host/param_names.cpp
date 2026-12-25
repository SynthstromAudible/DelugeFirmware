#include "gui/ui/shell_host/param_names.h"

#include "model/fx/effects_owner.h"
#include "model/project_bridge/param_ids.h"
#include "modulation/params/param.h"
#include "processing/sound/sound.h"
#include "ui/scenes/services/param_names.h"

import deluge.ui.l10n;

import std.compat;

namespace deluge::gui::shell_host {

namespace services = deluge::ui::scenes::services;

namespace {
/// The name an envelope's mode gives @p param of @p owner's sound, or nullopt for its usual one.
std::optional<ui::l10n::TextId> envelopeParamName(const bridge::RuntimeParam& param,
                                                  const deluge::model::EffectsOwner& owner, bool brief) {
	if (owner.sound == nullptr) {
		return std::nullopt;
	}
	services::EnvelopeModes modes{};
	for (size_t e = 0; e < modes.size(); ++e) {
		modes[e] = owner.sound->config().envelopes[e].mode;
	}
	return services::envelope_param_name_at(param.kind, static_cast<uint32_t>(param.index), modes, brief);
}
} // namespace

char const* getPatchedParamShortName(uint8_t type, const deluge::model::EffectsOwner* owner) {
	if (owner == nullptr) {
		return ui::l10n::c_str(services::patched_param_short_name_at(type));
	}
	const bridge::RuntimeParam patched{modulation::params::kPatchedParams, type};
	if (const auto name = envelopeParamName(patched, *owner, /*brief=*/true)) {
		return ui::l10n::c_str(*name);
	}
	const auto& filter = owner->binding->renderEffects().filter;
	return ui::l10n::c_str(services::patched_param_short_name_at(type, filter.lpf_mode, filter.hpf_mode));
}

char const* getParamDisplayName(const bridge::RuntimeParam& param, const deluge::model::EffectsOwner* owner) {
	if (owner == nullptr) {
		return ui::l10n::c_str(services::param_name_at(param.kind, static_cast<uint32_t>(param.index)));
	}
	if (const auto name = envelopeParamName(param, *owner, /*brief=*/false)) {
		return ui::l10n::c_str(*name);
	}
	const auto& filter = owner->binding->renderEffects().filter;
	return ui::l10n::c_str(
	    services::param_name_at(param.kind, static_cast<uint32_t>(param.index), filter.lpf_mode, filter.hpf_mode));
}

} // namespace deluge::gui::shell_host
