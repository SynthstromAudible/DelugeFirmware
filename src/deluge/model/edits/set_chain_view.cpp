#include "model/edits/set_chain_view.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "effects/chain.h"
#include "model/edits/edit.h"
#include "model/fx/effects_owner.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/song/song.h"
#include "project/fx_chain.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::edits {

Error SetChainView::apply(Context& ctx) {
	const deluge::project::FxChain* chain = ctx.model.resolveChain(chain_);
	const std::optional<deluge::model::EffectsOwner> owner = deluge::bridge::chainAt(chain_, ctx.song);
	if (chain == nullptr || !owner || owner->view->model() != &ctx.model || owner->view->address() != chain_
	    || !value_.isScalar()) {
		return Error::UNSPECIFIED;
	}
	// A word is taken only when it names a value.
	const std::string_view word = value_.str();
	const auto index_of = [&](std::span<const std::string_view> words) -> std::optional<size_t> {
		const auto found = std::ranges::find(words, word);
		return found != words.end() ? std::optional{static_cast<size_t>(found - words.begin())} : std::nullopt;
	};
	if (key_ == "modFXCurrentParam") {
		const std::optional<size_t> index = index_of(deluge::effects::kModFxParamWords);
		if (!index) {
			return Error::UNSPECIFIED;
		}
		deluge::model::setChainView(*owner, static_cast<ModFXParam>(*index), owner->view->filterType());
	}
	else if (key_ == "currentFilterType") {
		const std::optional<size_t> index = index_of(deluge::effects::kFilterTypeWords);
		if (!index) {
			return Error::UNSPECIFIED;
		}
		deluge::model::setChainView(*owner, owner->view->modFXParam(), static_cast<FilterType>(*index));
	}
	else {
		return Error::UNSPECIFIED;
	}
	return Error::NONE; // the owner plays its record's view, so this wrote the record
}

} // namespace deluge::edits
