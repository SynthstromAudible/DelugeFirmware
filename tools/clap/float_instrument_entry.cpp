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

/// @file
/// @brief The float instrument's CLAP entry: one plugin, the float instrument over the warp and Wavetable FM rows, made
/// by the same adapter the firmware hosts it through. Its tables (built-ins and WAV files) come from a resource
/// provider the module owns, registered as the adapter's fallback when the DAW offers no deluge.resources.

#include "instruments/float/float_instrument.h"
#include "plugin/clap/clap_host.h"
#include "plugin/clap/make_plugin.h"
#include "plugin/resources/host_seams.h"
import deluge.instruments.modern.audio.rows;
#include "plugin/resources/resource_provider.h"

#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/plugin-features.h>
#include <clap/version.h>

#include <cstring>

namespace {

template <class H>
using WarpInstrument = deluge::instruments::fp::FloatInstrument<H, deluge::instruments::modern::audio::rows::WarpRow,
                                                                deluge::instruments::modern::audio::rows::WfmRow,
                                                                deluge::instruments::modern::audio::rows::ResonatorRow>;

constexpr const char* kFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                     CLAP_PLUGIN_FEATURE_STEREO, nullptr};

const clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
                                           .id = "com.synthstrom.deluge.float-instrument",
                                           .name = "Deluge Float",
                                           .vendor = "Synthstrom Audible",
                                           .url = "https://synthstrom.com",
                                           .manual_url = "",
                                           .support_url = "",
                                           .version = "0.1.0",
                                           .description =
                                               "The Deluge's float instrument: the warp and Wavetable FM engines.",
                                           .features = kFeatures};

/// The module's tables: a worker thread, the disk (relative paths from DiskFiles::default_root()) and the heap, under
/// one provider every instance shares. Made in init, gone in deinit. Destroyed bottom up: the provider, then the runner
/// (joining its running job, dropping the rest), and only then the files and memory those jobs use.
struct Tables {
	deluge::plugin::resources::HeapMemory memory;
	deluge::plugin::resources::DiskFiles files{deluge::plugin::resources::DiskFiles::default_root()};
	deluge::plugin::resources::ThreadRunner runner;
	deluge::plugin::resources::ResourceProvider provider{runner, files, memory};
	Tables() = default;
	~Tables() = default;
	Tables(const Tables&) = delete;
	Tables& operator=(const Tables&) = delete;
	Tables(Tables&&) = delete;
	Tables& operator=(Tables&&) = delete;
};

/// The module's one Tables, from its first init to its last deinit (CLAP lets a host and a wrapper each call them).
deluge::plugin::resources::SharedOnce<Tables>& tables() {
	static deluge::plugin::resources::SharedOnce<Tables> t;
	return t;
}

const clap_plugin_factory_t kFactory{
    .get_plugin_count = [](const clap_plugin_factory_t* /*factory*/) { return 1U; },
    .get_plugin_descriptor = [](const clap_plugin_factory_t* /*factory*/,
	                            uint32_t index) { return index == 0 ? &kDescriptor : nullptr; },
    .create_plugin = [](const clap_plugin_factory_t* /*factory*/, const clap_host_t* host,
	                    const char* id) -> const clap_plugin_t* {
	    if (std::strcmp(id, kDescriptor.id) != 0) {
		    return nullptr;
	    }
	    return deluge::plugin::clap::make_plugin<WarpInstrument>(host, &kDescriptor);
    },
};

} // namespace

extern "C" {
// NOLINTNEXTLINE(readability-identifier-naming): CLAP's entry symbol
CLAP_EXPORT const clap_plugin_entry_t clap_entry{
    .clap_version = CLAP_VERSION,
    .init =
        [](const char* /*path*/) {
	        deluge::plugin::clap::resource_fallback() = &tables().acquire()->provider;
	        return true;
        },
    .deinit = [] { tables().release([] { deluge::plugin::clap::resource_fallback() = nullptr; }); },
    .get_factory = [](const char* id) -> const void* {
	    return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &kFactory : nullptr;
    },
};
}
