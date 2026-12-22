#include "gui/ui/shell_host/param_names.h"

#include "gui/l10n/param_names.h"
#include "model/fx/effects_owner.h"
#include "model/project_bridge/param_ids.h"
#include "modulation/params/param.h"
#include "processing/sound/sound.h"

import std.compat;

namespace deluge::gui::shell_host {

namespace {
/// The name an envelope's mode gives @p param of @p owner's sound, or nullopt for its usual one.
std::optional<std::string_view> envelopeParamName(const bridge::RuntimeParam& param,
                                                  const deluge::model::EffectsOwner& owner, bool brief) {
	if (owner.sound == nullptr) {
		return std::nullopt;
	}
	l10n::EnvelopeModes modes{};
	for (size_t e = 0; e < modes.size(); ++e) {
		modes[e] = owner.sound->config().envelopes[e].mode;
	}
	return l10n::envelope_param_name_at(param.kind, static_cast<uint32_t>(param.index), modes, brief);
}
} // namespace

char const* getPatchedParamShortName(uint8_t type, const deluge::model::EffectsOwner* owner) {
	if (owner == nullptr) {
		return l10n::patched_param_short_name_at(type).data();
	}
	const bridge::RuntimeParam patched{modulation::params::kPatchedParams, type};
	if (const auto name = envelopeParamName(patched, *owner, /*brief=*/true)) {
		return name->data();
	}
	const auto& filter = owner->binding->renderEffects().filter;
	return l10n::patched_param_short_name_at(type, filter.lpf_mode, filter.hpf_mode).data();
}

char const* getParamDisplayName(const bridge::RuntimeParam& param, const deluge::model::EffectsOwner* owner) {
	if (owner == nullptr) {
		return l10n::param_name_at(param.kind, static_cast<uint32_t>(param.index)).data();
	}
	if (const auto name = envelopeParamName(param, *owner, /*brief=*/false)) {
		return name->data();
	}
	const auto& filter = owner->binding->renderEffects().filter;
	return l10n::param_name_at(param.kind, static_cast<uint32_t>(param.index), filter.lpf_mode, filter.hpf_mode).data();
}

} // namespace deluge::gui::shell_host
