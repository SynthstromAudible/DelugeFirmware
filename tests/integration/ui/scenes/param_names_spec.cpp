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

// The param display names, keyed by the neutral kinds and ids: the words the knob popups, the patch-cable menu and the
// knob-push labels show.

#include "effects/words.h"
#include "host/chains/params.h"
#include "host/params/rows.h"
#include "ui/scenes/services/param_names.h"

#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "project/owner_plugin.h"

#include <cstdint>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import deluge.instruments.classic.state;
import deluge.instruments.classic.params;

using namespace deluge;
using plugin::ParamKind;
namespace services = deluge::ui::scenes::services;

namespace {
std::string text_of(std::string_view view) {
	return std::string{view};
}

std::string text_of(ui::l10n::TextId id) {
	return std::string{ui::l10n::text(id)};
}
} // namespace

// clang-format off
describe param_names_cases("param display names", ${
	it("names a patched param in the current language", _ {
		expect(text_of(services::param_name(ParamKind::Patched, instruments::classic::params::kLpfFrequency))).to_equal("LPF frequency");
	});
	it("names every instrument param by plugin as by its kind", _ {
		for (const plugin::ParamInfo& row : instruments::classic::params::kParams) {
			const auto slot = instruments::classic::params::runtime_slot(row.id);
			const ParamKind kind = slot->set == instruments::classic::params::RuntimeSet::Patched ? ParamKind::Patched : ParamKind::UnpatchedSound;
			expect(text_of(services::param_name(project::OwnerPlugin::INSTRUMENT, row.id))).to_equal(text_of(services::param_name_at(kind, slot->index)));
			for (const effects::LpfMode lpf : {effects::LpfMode::Transistor24dB, effects::LpfMode::SvfBand}) {
				for (const effects::HpfMode hpf : {effects::HpfMode::HpLadder, effects::HpfMode::SvfNotch}) {
					expect(text_of(services::param_name(project::OwnerPlugin::INSTRUMENT, row.id, lpf, hpf)))
					    .to_equal(text_of(services::param_name_at(kind, slot->index, lpf, hpf)));
				}
			}
		}
	});
	it("names every chain param by plugin as by its kind", _ {
		for (const plugin::ParamInfo& row : host::chains::kParams) {
			const auto index = host::chains::find_runtime_index(row.id);
			expect(text_of(services::param_name(project::OwnerPlugin::GLOBAL_EFFECTABLE, row.id))).to_equal(text_of(services::param_name_at(ParamKind::UnpatchedGlobal, *index)));
			for (const effects::LpfMode lpf : {effects::LpfMode::Transistor24dB, effects::LpfMode::SvfBand}) {
				for (const effects::HpfMode hpf : {effects::HpfMode::HpLadder, effects::HpfMode::SvfNotch}) {
					expect(text_of(services::param_name(project::OwnerPlugin::GLOBAL_EFFECTABLE, row.id, lpf, hpf)))
					    .to_equal(text_of(services::param_name_at(ParamKind::UnpatchedGlobal, *index, lpf, hpf)));
				}
			}
		}
	});
	it("names the envelope params by id as by their patched index, in every mode", _ {
		for (const instruments::classic::state::EnvelopeMode mode : {instruments::classic::state::EnvelopeMode::Adsr, instruments::classic::state::EnvelopeMode::Ahd, instruments::classic::state::EnvelopeMode::Ar, instruments::classic::state::EnvelopeMode::Mpe}) {
			const services::EnvelopeModes modes{mode, mode, mode, mode};
			for (uint32_t i = 0; i < instruments::classic::params::kParamBlocks[0].count; i++) {
				for (const bool brief : {false, true}) {
					const auto by_id = services::envelope_param_name(plugin::ParamId{i}, modes, brief);
					const auto by_index = services::envelope_param_name_at(ParamKind::Patched, i, modes, brief);
					expect(by_id.has_value()).to_equal(by_index.has_value());
					if (by_id && by_index) {
						expect(text_of(*by_id)).to_equal(text_of(*by_index));
					}
				}
			}
		}
		const services::EnvelopeModes ahd{instruments::classic::state::EnvelopeMode::Ahd, instruments::classic::state::EnvelopeMode::Ahd, instruments::classic::state::EnvelopeMode::Ahd, instruments::classic::state::EnvelopeMode::Ahd};
		expect(services::envelope_param_name(instruments::classic::params::kPortamento, ahd).has_value()).to_be_false();
	});
	it("names an unpatched sound param, the shared ones and portamento", _ {
		expect(text_of(services::param_name(ParamKind::UnpatchedSound, instruments::classic::params::kPortamento))).to_equal("Portamento");
		expect(text_of(services::param_name(ParamKind::UnpatchedSound, instruments::classic::params::kStutterRate)))
		    .to_equal(text_of(ui::l10n::TextId::StutterRate));
	});
	it("names a global effectable's param by the host chain's ids", _ {
		expect(text_of(services::param_name(ParamKind::UnpatchedGlobal, host::chains::param::kTempo))).to_equal("Tempo");
	});
	it("names the expression axes", _ {
		expect(text_of(services::param_name(ParamKind::Expression, deluge::host::params::kExpressionPitchBend))).to_equal("Pitch bend");
	});
	it("answers None for an id the kind does not hold and for a kind with no names", _ {
		expect(text_of(services::param_name(ParamKind::Patched, instruments::classic::params::kStutterRate))).to_equal("None");
		expect(text_of(services::param_name(ParamKind::Midi, plugin::ParamId{3}))).to_equal("None");
		expect(text_of(services::param_name_at(ParamKind::UnpatchedSound, 255))).to_equal("None");
		expect(text_of(services::param_name_at(ParamKind::Patched, static_cast<uint32_t>(-1)))).to_equal("None");
	});
	it("names a runtime index as the id it numbers", _ {
		expect(text_of(services::param_name_at(ParamKind::UnpatchedSound, 11))).to_equal("Portamento");
		expect(text_of(services::param_name_at(ParamKind::Patched, 24))).to_equal("LPF frequency");
	});
	it("renames the morph params after what the ladder filters make them", _ {
		using effects::HpfMode;
		using effects::LpfMode;
		expect(text_of(services::param_name(ParamKind::Patched, instruments::classic::params::kLpfMorph, LpfMode::Transistor24dB,
		                             HpfMode::Off))).to_equal("LPF drive");
		expect(text_of(services::param_name(ParamKind::UnpatchedGlobal, host::chains::param::kHpfMorph, LpfMode::Off,
		                             HpfMode::HpLadder))).to_equal("HPF FM");
		expect(text_of(services::param_name(ParamKind::Patched, instruments::classic::params::kLpfMorph, LpfMode::SvfBand,
		                             HpfMode::Off))).to_equal(text_of(services::param_name(ParamKind::Patched, instruments::classic::params::kLpfMorph)));
	});
	it("gives a patched param's short name, keeping the table's own wording", _ {
		expect(text_of(services::patched_param_short_name(instruments::classic::params::kOscAVolume))).to_equal("Osc1 level");
		expect(text_of(services::patched_param_short_name(instruments::classic::params::kModulator2Pitch))).to_equal("Mod1 pitch");
		expect(text_of(services::patched_param_short_name(instruments::classic::params::kLpfMorph, effects::LpfMode::Transistor12dB,
		                                           effects::HpfMode::Off))).to_equal("LPF Drive");
		expect(text_of(services::patched_param_short_name_at(57))).to_equal("Arp. rate");
	});
	it("gives no short name to an id that is not a patched param", _ {
		expect(text_of(services::patched_param_short_name(instruments::classic::params::kStutterRate))).to_equal("");
		expect(text_of(services::patched_param_short_name_at(58))).to_equal("");
	});
});
// clang-format on

DELUGE_SPEC(param_names_spec, param_names_cases)
