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

#include "bench/serialization_cases.h"

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/param_address.h"
#include "serialization/parse_json.h"

import std.compat;

namespace deluge::bench {

namespace {

namespace proj = deluge::project;

/// The firmware the documents' headers name.
constexpr std::string_view kFirmware = "c2.0.0-bench";

/// The most bytes a document may take.
constexpr std::size_t kCapacity = 16384;

/// A document's bytes, in on-chip SRAM (the bench image's .bss).
struct Document {
	std::array<char, kCapacity> bytes{};
	std::size_t size{0};

	[[nodiscard]] std::string_view text() const { return {bytes.data(), size}; }
};

std::array<Document, 2> g_documents;

/// The mappings file: 64 bindings on three devices' channels, CCs and a program change in every eight, one in four a
/// global command and the rest params, sound and global by turns.
proj::MidiMappings bench_mappings() {
	constexpr std::size_t kBindings = 64;
	constexpr uint8_t kChannels = 3;
	constexpr uint8_t kCommands = 12;
	proj::MidiMappings mappings;
	mappings.bindings.reserve(kBindings);
	for (uint8_t i = 0; i < kBindings; ++i) {
		const bool program = i % 8 == 7;
		proj::MidiControl control{.type = program ? proj::MidiControlType::ProgramChange : proj::MidiControlType::Cc,
		                          .channel = static_cast<uint8_t>(i % kChannels),
		                          .number = program ? std::nullopt : std::optional<uint8_t>{i},
		                          .extras = {}};
		proj::BindingTarget target =
		    i % 4 == 0
		        ? proj::BindingTarget{proj::CommandBindingTarget{static_cast<proj::GlobalCommand>((i / 4) % kCommands)}}
		        : proj::BindingTarget{proj::ParamBindingTarget{.param = proj::engine_target(i),
		                                                       .scope = i % 2 == 0 ? proj::ParamScope::Global
		                                                                           : proj::ParamScope::Sound}};
		mappings.bindings.push_back({.control = std::move(control), .target = std::move(target), .extras = {}});
	}
	return mappings;
}

/// The device file: a USB device away from its defaults, its zones set, three maps stacked.
proj::MidiDeviceSettings bench_device() {
	return {.device = proj::MidiUsbUpstream{.port = 3},
	        .connection = {.send_clock = false, .velocity_to_level = 100},
	        .zones = {.in = {.lower_members = 7}},
	        .mappings = {"Commands", "Mixer", "Drums"},
	        .extras = {}};
}

/// @brief @p file's record type.
template <SettingsFile F>
using RecordOf = std::conditional_t<F == SettingsFile::Mappings, proj::MidiMappings, proj::MidiDeviceSettings>;

/// @brief @p record written as its document.
template <SettingsFile F>
std::string encoded(const RecordOf<F>& record) {
	if constexpr (F == SettingsFile::Mappings) {
		return proj::encode_midi_mappings_json(record, kFirmware);
	}
	else {
		return proj::encode_midi_device_json(record, kFirmware);
	}
}

/// @brief One decode of @p text on backend @p B: the record, or nothing when it fails.
template <SettingsFile F, SettingsBackend B>
std::optional<RecordOf<F>> decode_once(std::string_view text) {
	const auto take = [](auto loaded) -> std::optional<RecordOf<F>> {
		if (!loaded) {
			return std::nullopt;
		}
		return std::move(loaded->value);
	};
	if constexpr (B == SettingsBackend::Stream) {
		if constexpr (F == SettingsFile::Mappings) {
			return take(proj::decode_midi_mappings_json(text));
		}
		else {
			return take(proj::decode_midi_device_json(text));
		}
	}
	else {
		const auto root = serialization::parse_json(text);
		if (!root) {
			return std::nullopt;
		}
		if constexpr (F == SettingsFile::Mappings) {
			return take(proj::decode_midi_mappings(*root));
		}
		else {
			return take(proj::decode_midi_device(*root));
		}
	}
}

/// @brief The last record case @p F, @p B decoded.
template <SettingsFile F, SettingsBackend B>
std::optional<RecordOf<F>>& last_record() {
	static std::optional<RecordOf<F>> last;
	return last;
}

} // namespace

std::string_view settings_document(SettingsFile file) {
	Document& document = g_documents[static_cast<std::size_t>(file)];
	if (document.size == 0) {
		const std::string text = file == SettingsFile::Mappings ? encoded<SettingsFile::Mappings>(bench_mappings())
		                                                        : encoded<SettingsFile::Device>(bench_device());
		document.size = std::min(text.size(), kCapacity);
		std::ranges::copy_n(text.begin(), static_cast<std::ptrdiff_t>(document.size), document.bytes.begin());
	}
	return document.text();
}

template <SettingsFile F, SettingsBackend B>
void SettingsDecodeCase<F, B>::setup(std::size_t /*n*/) {
	(void)settings_document(F);
}

template <SettingsFile F, SettingsBackend B>
void SettingsDecodeCase<F, B>::block(std::size_t n) {
	const std::string_view text = settings_document(F);
	for (std::size_t i = 0; i < n; ++i) {
		last_record<F, B>() = decode_once<F, B>(text);
	}
}

template <SettingsFile F, SettingsBackend B>
std::string SettingsDecodeCase<F, B>::last_decoded() const {
	const auto& last = last_record<F, B>();
	return last ? encoded<F>(*last) : std::string{};
}

template class SettingsDecodeCase<SettingsFile::Mappings, SettingsBackend::Tree>;
template class SettingsDecodeCase<SettingsFile::Mappings, SettingsBackend::Stream>;
template class SettingsDecodeCase<SettingsFile::Device, SettingsBackend::Tree>;
template class SettingsDecodeCase<SettingsFile::Device, SettingsBackend::Stream>;

} // namespace deluge::bench
