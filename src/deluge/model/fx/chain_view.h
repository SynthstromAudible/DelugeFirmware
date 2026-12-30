/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "definitions_cxx.hpp"
#include "model/edits/write_recorder.h"
#include "project/chain_writer.h"
#include "project/fx_chain.h"
#include "project/song.h"
#include "util/misc.h"
import std.compat;

namespace deluge::model {

/// @brief Which value a host chain's mod FX knob and which filter its filter knobs edit: in the chain's record while
/// one is bound, else here. A bound view names its chain by address and finds it in its model at each read.
class ChainView {
public:
	/// @return Which value the mod FX knob edits.
	[[nodiscard]] ModFXParam modFXParam() const {
		const project::FxChain* chain = bound();
		return chain != nullptr ? static_cast<ModFXParam>(std::min<int32_t>(chain->mod_fx_param, kNumModFXParams - 1))
		                        : param_;
	}

	/// @return Which filter the filter knobs edit.
	[[nodiscard]] FilterType filterType() const {
		const project::FxChain* chain = bound();
		return chain != nullptr ? static_cast<FilterType>(std::min<int32_t>(chain->filter_type, kNumFilterTypes - 1))
		                        : type_;
	}

	/// @brief Sets which mod FX value and filter the knobs edit, in the bound record (through its owner's write) while
	/// there is one.
	/// @param param Which mod FX value.
	/// @param type  Which filter.
	void write(ModFXParam param, FilterType type) {
		if (std::optional<project::ChainWriter> chain = writeChain()) {
			chain->chain().mod_fx_param = static_cast<uint8_t>(util::to_underlying(param));
			chain->chain().filter_type = static_cast<uint8_t>(util::to_underlying(type));
		}
		else {
			param_ = param;
			type_ = type;
		}
	}

	/// @brief Keeps the view in the chain @p address names in @p model, which takes the view held now.
	/// @param model   The model holding the chain; it outlives the binding (unbind() runs before it goes).
	/// @param address The chain's address.
	void bind(project::Song& model, project::ChainAddress address) {
		const ModFXParam param = modFXParam();
		const FilterType type = filterType();
		model_ = &model;
		address_ = address;
		if (std::optional<project::ChainWriter> chain = writeChain()) {
			chain->chain().mod_fx_param = static_cast<uint8_t>(util::to_underlying(param));
			chain->chain().filter_type = static_cast<uint8_t>(util::to_underlying(type));
		}
	}

	/// @brief Takes the bound record's view back; nothing when unbound.
	void unbind() {
		if (model_ == nullptr) {
			return;
		}
		param_ = modFXParam();
		type_ = filterType();
		model_ = nullptr;
	}

	/// @return The record this view is kept in, to read, or null when it is kept here (or the record holds no chain).
	[[nodiscard]] const project::FxChain* bound() const {
		return model_ != nullptr ? model_->resolveChain(address_) : nullptr;
	}
	/// @return The model the view is bound into, or null.
	[[nodiscard]] project::Song* model() const { return model_; }
	/// @return The bound chain's address; meaningful while model() is set.
	[[nodiscard]] project::ChainAddress address() const { return address_; }
	/// @return The bound chain, to write through its owner's record, or nullopt when unbound.
	[[nodiscard]] std::optional<project::ChainWriter> writeChain() {
		return model_ != nullptr ? model_->write_chain(address_, deluge::edits::recorder()) : std::nullopt;
	}

private:
	ModFXParam param_{ModFXParam::Feedback};
	FilterType type_{FilterType::Lpf};
	project::Song* model_{nullptr};
	project::ChainAddress address_{};
};

} // namespace deluge::model
