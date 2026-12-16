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

#include "plugin/clap/ext/memory.h"
#include "plugin/instrument.h"

#include <clap/ext/params.h>
#include <clap/host.h>

#include <clap/id.h>
#include <clap/version.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

/// @file
/// @brief The clap_host_t a plugin's own effects see: their memory comes from the plugin's host, with their placement.
namespace deluge::plugin::clap {

/// @brief A clap_host_t over an instrument_host H: deluge.memory forwards to H; clap.params rescans, restart and
/// callback requests are recorded for the owner to read. Not movable: the clap_host_t points back at it.
template <class H>
class EffectHost {
public:
	explicit EffectHost(H& owner) : owner_{&owner} {
		host_.host_data = this;
		host_.get_extension = [](const clap_host_t* /*h*/, const char* id) -> const void* {
			if (std::strcmp(id, kMemoryExt) == 0) {
				return &kMemory;
			}
			if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) {
				return &kParams;
			}
			return nullptr;
		};
	}
	EffectHost(const EffectHost&) = delete;
	EffectHost& operator=(const EffectHost&) = delete;
	EffectHost(EffectHost&&) = delete;
	EffectHost& operator=(EffectHost&&) = delete;
	~EffectHost() = default;

	/// @return The host the effects are created for.
	[[nodiscard]] const clap_host_t* host() const { return &host_; }
	/// @return True when an effect asked for a params rescan since the last clear().
	[[nodiscard]] bool params_changed() const { return params_changed_; }
	/// @return True when an effect asked for a restart since the last clear().
	[[nodiscard]] bool restart_requested() const { return restart_requested_; }
	/// @return True when an effect asked for its on_main_thread since the last clear().
	[[nodiscard]] bool callback_requested() const { return callback_requested_; }
	/// @brief Forgets the recorded requests.
	void clear() {
		params_changed_ = false;
		restart_requested_ = false;
		callback_requested_ = false;
	}

private:
	static EffectHost& of(const clap_host_t* h) { return *static_cast<EffectHost*>(h->host_data); }

	static constexpr DelugeMemory kMemory{
	    .allocate = [](const clap_host_t* h, std::size_t bytes, std::size_t align, uint8_t placement) -> void* {
		    return of(h).owner_->allocate(bytes, align, static_cast<Placement>(placement));
	    },
	    .free = [](const clap_host_t* h, void* p) { of(h).owner_->free(p); },
	};
	static constexpr clap_host_params_t kParams{
	    .rescan = [](const clap_host_t* h, clap_param_rescan_flags /*flags*/) { of(h).params_changed_ = true; },
	    .clear = [](const clap_host_t* /*h*/, clap_id /*id*/, clap_param_clear_flags /*flags*/) {},
	    .request_flush = [](const clap_host_t* /*h*/) {},
	};

	H* owner_;
	bool params_changed_ = false;
	bool restart_requested_ = false;
	bool callback_requested_ = false;
	clap_host_t host_{.clap_version = CLAP_VERSION,
	                  .host_data = nullptr,
	                  .name = "deluge effect host",
	                  .vendor = "Synthstrom Audible",
	                  .url = "",
	                  .version = "1",
	                  .get_extension = nullptr,
	                  .request_restart = [](const clap_host_t* h) { of(h).restart_requested_ = true; },
	                  .request_process = [](const clap_host_t* /*h*/) {},
	                  .request_callback = [](const clap_host_t* h) { of(h).callback_requested_ = true; }};
};

} // namespace deluge::plugin::clap
