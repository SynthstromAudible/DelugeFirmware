#include "model/edits/set_effect_setting.h"

#include "base/error.h"
#include "effects/chain.h"
#include "effects/settings.h"
#include "effects/state.h"
#include "model/edits/edit.h"
#include "model/fx/effects_owner.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/main_values.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/types/sync.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "project/fx_chain.h"

#include <algorithm>
#include <optional>
#include <string_view>

namespace deluge::edits {

Error SetEffectSetting::apply(Context& ctx) {
	if (!deluge::effects::check_effect_setting(path_, value_)) {
		return Error::UNSPECIFIED;
	}
	const deluge::project::FxChain* chain = ctx.model.resolveChain(chain_);
	const std::optional<deluge::model::EffectsOwner> owner = deluge::bridge::chainAt(chain_, ctx.song);
	const std::optional<std::string_view> effect = deluge::effects::effect_of_setting(path_);
	if (chain == nullptr || !owner || !effect) {
		return Error::UNSPECIFIED;
	}
	if (owner->view->model() != &ctx.model || owner->view->address() != chain_
	    || std::ranges::none_of(chain->slots, [&](const auto& s) { return s.effect == *effect; })) {
		return Error::UNSPECIFIED;
	}
	// The setting written into a copy of what the owner plays, then set on it: the owner plays its record's effects,
	// so this writes the record, projects the render copy and makes the chain's hand-overs. A mod FX type whose ring
	// cannot be allocated is kept and passes the audio through; the next effects edit on this owner retries.
	deluge::effects::EffectStates next = owner->effects();
	if (!deluge::effects::write_effect_setting(next, path_, value_)) {
		return Error::UNSPECIFIED;
	}
	if (deluge::bridge::typedWriteAuditOn()) {
		deluge::bridge::auditEffectWrite(
		    owner->effects(), chain->reverb_return ? deluge::effects::Home::Master : deluge::effects::Home::Track,
		    path_, value_, ctx.song.getInputTickMagnitude(), next);
	}
	deluge::model::storeEffects(*owner, next);
	// The user's value, not main's, from now: a sound keeps main's on its routing record, a host chain on its binding
	if (owner->sound != nullptr) {
		deluge::bridge::forgetMainValue(owner->sound->writeRecord().routing().extras, path_);
	}
	else {
		deluge::bridge::forgetMainValue(owner->binding->main_keys, path_);
	}
	if (deluge::effects::shapes_reverb_sidechain(path_)) {
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
	return Error::NONE;
}

} // namespace deluge::edits
