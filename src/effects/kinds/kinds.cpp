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

#include "effects/kinds/kinds.h"

#include "effects/kinds/ladder.h"
#include "effects/kinds/modal.h"
#include "effects/kinds/string.h"
#include "effects/kinds/svf.h"
#include "effects/kinds/sympathetic.h"
#include "plugin/clap/clap_host.h"
#include "plugin/clap/make_plugin.h"
#include "plugin/instrument.h"
#include <array>
#include <clap/host.h>
#include <clap/plugin.h>
#include <clap/version.h>
#include <cstddef>
#include <span>
#include <string_view>

namespace deluge::effects::kinds {

namespace {

// NOLINTNEXTLINE(*-avoid-c-arrays): CLAP's null-terminated list
constexpr const char* kFilterFeatures[] = {"audio-effect", "filter", "stereo", nullptr};
// NOLINTNEXTLINE(*-avoid-c-arrays): CLAP's null-terminated list
constexpr const char* kResonatorFeatures[] = {"audio-effect", "stereo", nullptr};

constexpr clap_plugin_descriptor_t make_descriptor(const char* id, const char* name, const char* description,
                                                   const char* const* features) {
	return {.clap_version = CLAP_VERSION,
	        .id = id,
	        .name = name,
	        .vendor = "Synthstrom Audible",
	        .url = "https://synthstrom.com",
	        .manual_url = "",
	        .support_url = "",
	        .version = "0.1.0",
	        .description = description,
	        .features = features};
}

constexpr std::array<clap_plugin_descriptor_t, kKindIds.size()> kDescriptors{
    make_descriptor("deluge.fx.svf", "Deluge SVF", "A state-variable filter: low-pass, band-pass, high-pass, notch.",
                    kFilterFeatures),
    make_descriptor("deluge.fx.ladder", "Deluge Ladder", "A four-pole ladder filter, clean or driven.",
                    kFilterFeatures),
    make_descriptor("deluge.fx.string", "Deluge String", "A Karplus-Strong string excited by its input.",
                    kResonatorFeatures),
    make_descriptor("deluge.fx.modal", "Deluge Modal", "A 64-mode resonator excited by its input.", kResonatorFeatures),
    make_descriptor("deluge.fx.sympathetic", "Deluge Sympathetic",
                    "Eight sympathetic strings, tuned by a root and a set, ringing with everything played.",
                    kResonatorFeatures),
};

} // namespace

const clap_plugin_descriptor_t* descriptor(std::size_t index) {
	return index < kDescriptors.size() ? &kDescriptors[index] : nullptr;
}

const clap_plugin_t* create_kind(const clap_host_t* host, std::string_view id) {
	std::size_t index = 0;
	while (index < kKindIds.size() && kKindIds[index] != id) {
		++index;
	}
	switch (index) {
	case 0:
		return plugin::clap::make_plugin<SvfFx>(host, kDescriptors.data());
	case 1:
		return plugin::clap::make_plugin<LadderFx>(host, &kDescriptors[1]);
	case 2:
		return plugin::clap::make_plugin<StringFx>(host, &kDescriptors[2]);
	case 3:
		return plugin::clap::make_plugin<ModalFx>(host, &kDescriptors[3]);
	case 4:
		return plugin::clap::make_plugin<SympatheticFx>(host, &kDescriptors[4]);
	default:
		return nullptr;
	}
}

std::span<const plugin::FloatParam> kind_params(std::string_view id) {
	using Host = plugin::clap::ClapHost;
	if (id == kKindIds[0]) {
		return SvfFx<Host>::params();
	}
	if (id == kKindIds[1]) {
		return LadderFx<Host>::params();
	}
	if (id == kKindIds[2]) {
		return StringFx<Host>::params();
	}
	if (id == kKindIds[3]) {
		return ModalFx<Host>::params();
	}
	if (id == kKindIds[4]) {
		return SympatheticFx<Host>::params();
	}
	return {};
}

} // namespace deluge::effects::kinds
