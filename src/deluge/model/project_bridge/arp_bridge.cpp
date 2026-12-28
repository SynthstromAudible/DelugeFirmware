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

#include "model/project_bridge/arp_bridge.h"

import deluge.note_devices.arp.params;

#include "definitions_cxx.hpp"
#include "modulation/arpeggiator.h"
#include "modulation/sync.h"
#include "plugin/types/arp.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "project/arp_codec.h"
#include "project/arp_record.h"
#include "storage/storage_manager.h"
#include "util/misc.h"

import std.compat;

namespace deluge::bridge {

namespace {

static_assert(project::kArpLockedValueCount == RANDOMIZER_LOCK_MAX_SAVED_VALUES);
static_assert(project::kArpNotePatternLength == PATTERN_MAX_BUFFER_SIZE);

/// Each randomizer set of @p settings (last locked value, locked values), in the order its file holds them.
template <class Settings>
auto locked_sets(Settings& settings) {
	return std::array{
	    std::pair{&settings.lastLockedNoteProbabilityParameterValue, &settings.lockedNoteProbabilityValues},
	    std::pair{&settings.lastLockedBassProbabilityParameterValue, &settings.lockedBassProbabilityValues},
	    std::pair{&settings.lastLockedSwapProbabilityParameterValue, &settings.lockedSwapProbabilityValues},
	    std::pair{&settings.lastLockedGlideProbabilityParameterValue, &settings.lockedGlideProbabilityValues},
	    std::pair{&settings.lastLockedReverseProbabilityParameterValue, &settings.lockedReverseProbabilityValues},
	    std::pair{&settings.lastLockedChordProbabilityParameterValue, &settings.lockedChordProbabilityValues},
	    std::pair{&settings.lastLockedRatchetProbabilityParameterValue, &settings.lockedRatchetProbabilityValues},
	    std::pair{&settings.lastLockedSpreadVelocityParameterValue, &settings.lockedSpreadVelocityValues},
	    std::pair{&settings.lastLockedSpreadGateParameterValue, &settings.lockedSpreadGateValues},
	    std::pair{&settings.lastLockedSpreadOctaveParameterValue, &settings.lockedSpreadOctaveValues},
	};
}
static_assert(std::tuple_size_v<decltype(locked_sets(std::declval<ArpeggiatorSettings&>()))>
              == project::kArpLockedSetCount);

} // namespace

project::ArpGenerated generatedOf(const ArpeggiatorSettings& settings) {
	project::ArpGenerated generated;
	const auto sets = locked_sets(settings);
	for (std::size_t i = 0; i < sets.size(); ++i) {
		generated.last_locked[i] = *sets[i].first;
		generated.locked[i] = *sets[i].second;
	}
	generated.note_pattern = settings.notePattern;
	return generated;
}

project::ArpRecord arpRecordOf(const ArpeggiatorSettings& settings, bool hostValues) {
	project::ArpRecord record{
	    .mode = static_cast<uint8_t>(util::to_underlying(settings.mode)),
	    .octave_mode = static_cast<uint8_t>(util::to_underlying(settings.octaveMode)),
	    .note_mode = static_cast<uint8_t>(util::to_underlying(settings.noteMode)),
	    .mpe_velocity = static_cast<uint8_t>(util::to_underlying(settings.mpeVelocity)),
	    .num_octaves = settings.numOctaves,
	    .step_repeat = settings.numStepRepeats,
	    .chord_type = settings.chordTypeIndex,
	    .sync_level = static_cast<uint8_t>(plugin::index_of(settings.syncLevel)),
	    .sync_type = static_cast<uint8_t>(std::to_underlying(settings.syncType)),
	    .randomizer_lock = settings.randomizerLock,
	    .kit_arp = settings.includeInKitArp,
	};
	if (settings.generated_read) {
		record.generated = generatedOf(settings);
	}
	if (hostValues) {
		// The host values are the engine's numbers: word + 2^31 for every value but the gate and the rate.
		for (const note_devices::arp::params::Param& p : note_devices::arp::params::kParams) {
			project::set_host_value(
			    record, std::string{"arpeggiator/"} + std::string{p.setting_name},
			    note_devices::arp::params::field_of_word(p.info.id, settings.host_values[p.info.id]));
		}
	}
	return record;
}

void applyArpRecord(ArpeggiatorSettings& settings, const project::ArpRecord& record, bool hostValues) {
	settings.mode = static_cast<ArpMode>(record.mode);
	settings.octaveMode = static_cast<ArpOctaveMode>(record.octave_mode);
	settings.noteMode = static_cast<ArpNoteMode>(record.note_mode);
	settings.mpeVelocity = static_cast<ArpMpeModSource>(record.mpe_velocity);
	settings.numOctaves = record.num_octaves;
	settings.numStepRepeats = record.step_repeat;
	settings.chordTypeIndex = record.chord_type;
	settings.syncLevel = plugin::sync_level_from_index(record.sync_level);
	settings.syncType = static_cast<SyncType>(record.sync_type);
	settings.randomizerLock = record.randomizer_lock;
	settings.includeInKitArp = record.kit_arp;
	settings.updatePresetFromCurrentSettings();
	if (record.generated) {
		const auto sets = locked_sets(settings);
		for (std::size_t i = 0; i < sets.size(); ++i) {
			*sets[i].first = record.generated->last_locked[i];
			*sets[i].second = record.generated->locked[i];
		}
		settings.notePattern = record.generated->note_pattern;
		settings.generated_read = true;
	}
	if (hostValues) {
		for (const note_devices::arp::params::Param& p : note_devices::arp::params::kParams) {
			if (const std::optional<int32_t> field =
			        project::host_value(record, std::string{"arpeggiator/"} + std::string{p.setting_name})) {
				settings.host_values.set(p.info.id, note_devices::arp::params::word_of_field(p.info.id, *field));
			}
		}
	}
}

void seedArpRecord(std::optional<project::ArpRecord>& record, const ArpeggiatorSettings& settings, bool hostValues) {
	if (!record) {
		record = arpRecordOf(settings, hostValues);
		return;
	}
	if (hostValues) {
		const project::ArpRecord engine = arpRecordOf(settings, true);
		for (const plugin::SettingInfo& row : plugin::kArpHostRows) {
			if (!project::host_value(*record, row.path)) {
				project::set_host_value(*record, row.path, project::host_value(engine, row.path));
			}
		}
	}
}

void writeArpAttributes(Serializer& writer, const ArpeggiatorSettings& settings, const project::ArpRecord* record,
                        bool hostValues, std::optional<int32_t> tickMagnitude) {
	project::ArpRecord written = record != nullptr ? *record : arpRecordOf(settings, hostValues);
	if (hostValues) {
		const project::ArpRecord engine = arpRecordOf(settings, true);
		for (const plugin::SettingInfo& row : plugin::kArpHostRows) {
			if (!project::host_value(written, row.path)) {
				project::set_host_value(written, row.path, project::host_value(engine, row.path));
			}
		}
	}
	writer.writeValue(project::encode_settings(written, tickMagnitude));
	settings.writeGeneratedToFile(writer);
	if (hostValues) {
		writer.writeValue(project::encode_host(written));
	}
}

} // namespace deluge::bridge
