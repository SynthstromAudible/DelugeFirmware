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

// Every param the maps name shows the text it showed before `param_names` moved into the scenes' services: by kind
// and id, by runtime index, by owner, with the filter modes that rename the morph params, the patched params' short
// names and the envelope modes' names. Every other value names None (or, for a short name, nothing).

#include "ui/scenes/services/param_names.h"

#include "effects/words.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "project/owner_plugin.h"
#include "synth/modulation/envelope_state.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import std.compat;

using deluge::effects::HpfMode;
using deluge::effects::LpfMode;
using deluge::plugin::ParamId;
using deluge::plugin::ParamKind;
using deluge::project::OwnerPlugin;
using deluge::synth::EnvelopeMode;
namespace services = deluge::ui::scenes::services;

namespace {

/// @brief Ids past every named one: the specs look this far for a name the tables do not hold.
constexpr uint32_t kIdLimit = 512;
/// @brief Ids past every named one, for the filter-mode forms.
constexpr uint32_t kNamedLimit = 128;
constexpr std::array kKinds{
    ParamKind::None,   ParamKind::Patched, ParamKind::UnpatchedSound, ParamKind::UnpatchedGlobal,
    ParamKind::Static, ParamKind::Midi,    ParamKind::PatchCable,     ParamKind::Expression,
    ParamKind::Arp};
constexpr std::array kLpfModes{LpfMode::Transistor12dB, LpfMode::Transistor24dB, LpfMode::Transistor24dBDrive,
                               LpfMode::SvfBand,        LpfMode::SvfNotch,       LpfMode::Off};
constexpr std::array kHpfModes{HpfMode::SvfBand, HpfMode::SvfNotch, HpfMode::HpLadder, HpfMode::Off};
constexpr std::array kOwners{OwnerPlugin::INSTRUMENT, OwnerPlugin::GLOBAL_EFFECTABLE};
constexpr std::array kEnvelopeModes{EnvelopeMode::Adsr, EnvelopeMode::Ahd, EnvelopeMode::Ar, EnvelopeMode::Mpe};

struct KindText {
	ParamKind kind;
	uint32_t id;
	std::string_view text;
};

struct FilteredKindText {
	ParamKind kind;
	uint32_t id;
	LpfMode lpf;
	HpfMode hpf;
	std::string_view text;
};

struct OwnerText {
	OwnerPlugin owner;
	uint32_t id;
	std::string_view text;
};

struct FilteredOwnerText {
	OwnerPlugin owner;
	uint32_t id;
	LpfMode lpf;
	HpfMode hpf;
	std::string_view text;
};

struct IdText {
	uint32_t id;
	std::string_view text;
};

struct FilteredIdText {
	uint32_t id;
	LpfMode lpf;
	HpfMode hpf;
	std::string_view text;
};

/// @brief A name an envelope's mode gives: the param's id, the envelope whose mode is set (the others ADSR), the
///        mode, whether the form is the short one, and the name.
struct EnvelopeText {
	uint32_t id;
	size_t envelope;
	EnvelopeMode mode;
	bool brief;
	std::string_view text;
};

/// @name The names by kind and id (`param_name`), and where the filter modes rename one.
/// @{
constexpr std::array kKindTexts{
    KindText{ParamKind::Patched, 0, "Osc1 level"},
    KindText{ParamKind::Patched, 1, "Osc2 level"},
    KindText{ParamKind::Patched, 2, "Level"},
    KindText{ParamKind::Patched, 3, "Noise level"},
    KindText{ParamKind::Patched, 4, "FM mod1 level"},
    KindText{ParamKind::Patched, 5, "FM mod2 level"},
    KindText{ParamKind::Patched, 6, "Wavefolder"},
    KindText{ParamKind::Patched, 7, "FM mod1 feedback"},
    KindText{ParamKind::Patched, 8, "FM mod2 feedback"},
    KindText{ParamKind::Patched, 9, "Osc1 feedback"},
    KindText{ParamKind::Patched, 10, "Osc2 feedback"},
    KindText{ParamKind::Patched, 11, "LPF resonance"},
    KindText{ParamKind::Patched, 12, "HPF resonance"},
    KindText{ParamKind::Patched, 13, "Env1 sustain"},
    KindText{ParamKind::Patched, 14, "Env2 sustain"},
    KindText{ParamKind::Patched, 15, "Env3 sustain"},
    KindText{ParamKind::Patched, 16, "Env4 sustain"},
    KindText{ParamKind::Patched, 17, "LPF morph"},
    KindText{ParamKind::Patched, 18, "HPF morph"},
    KindText{ParamKind::Patched, 19, "Osc1 pulse width"},
    KindText{ParamKind::Patched, 20, "Osc2 pulse width"},
    KindText{ParamKind::Patched, 21, "Osc1 wave position"},
    KindText{ParamKind::Patched, 22, "Osc2 wave position"},
    KindText{ParamKind::Patched, 23, "Master Pan"},
    KindText{ParamKind::Patched, 24, "LPF frequency"},
    KindText{ParamKind::Patched, 25, "Master Pitch"},
    KindText{ParamKind::Patched, 26, "Osc1 pitch"},
    KindText{ParamKind::Patched, 27, "Osc2 pitch"},
    KindText{ParamKind::Patched, 28, "FM mod1 pitch"},
    KindText{ParamKind::Patched, 29, "FM mod2 pitch"},
    KindText{ParamKind::Patched, 30, "HPF frequency"},
    KindText{ParamKind::Patched, 31, "LFO2 rate"},
    KindText{ParamKind::Patched, 32, "LFO4 rate"},
    KindText{ParamKind::Patched, 33, "Env1 attack"},
    KindText{ParamKind::Patched, 34, "Env2 attack"},
    KindText{ParamKind::Patched, 35, "Env3 attack"},
    KindText{ParamKind::Patched, 36, "Env4 attack"},
    KindText{ParamKind::Patched, 37, "Env1 decay"},
    KindText{ParamKind::Patched, 38, "Env2 decay"},
    KindText{ParamKind::Patched, 39, "Env3 decay"},
    KindText{ParamKind::Patched, 40, "Env4 decay"},
    KindText{ParamKind::Patched, 41, "Env1 release"},
    KindText{ParamKind::Patched, 42, "Env2 release"},
    KindText{ParamKind::Patched, 43, "Env3 release"},
    KindText{ParamKind::Patched, 44, "Env4 release"},
    KindText{ParamKind::Patched, 45, "Master Level"},
    KindText{ParamKind::Patched, 46, "Sidechain Level"},
    KindText{ParamKind::Patched, 47, "Reverb amount"},
    KindText{ParamKind::Patched, 48, "Mod-FX depth"},
    KindText{ParamKind::Patched, 49, "Delay amount"},
    KindText{ParamKind::Patched, 50, "Delay rate"},
    KindText{ParamKind::Patched, 51, "Mod-FX rate"},
    KindText{ParamKind::Patched, 52, "LFO1 rate"},
    KindText{ParamKind::Patched, 53, "LFO3 rate"},
    KindText{ParamKind::Patched, 54, "Arp rate"},
    KindText{ParamKind::Patched, 55, "DX7 level"},
    KindText{ParamKind::Patched, 56, "DX7 amp mod"},
    KindText{ParamKind::Patched, 57, "DX7 pitch"},
    KindText{ParamKind::UnpatchedSound, 90, "Stutter Rate"},
    KindText{ParamKind::UnpatchedSound, 91, "Bass"},
    KindText{ParamKind::UnpatchedSound, 92, "Treble"},
    KindText{ParamKind::UnpatchedSound, 93, "Bass Frequency"},
    KindText{ParamKind::UnpatchedSound, 94, "Treble Frequency"},
    KindText{ParamKind::UnpatchedSound, 95, "Decimation"},
    KindText{ParamKind::UnpatchedSound, 96, "Bitcrush"},
    KindText{ParamKind::UnpatchedSound, 97, "MOD-FX offset"},
    KindText{ParamKind::UnpatchedSound, 98, "MOD-FX feedback"},
    KindText{ParamKind::UnpatchedSound, 99, "Sidechain shape"},
    KindText{ParamKind::UnpatchedSound, 100, "Threshold"},
    KindText{ParamKind::UnpatchedSound, 101, "Portamento"},
    KindText{ParamKind::UnpatchedGlobal, 90, "Stutter Rate"},
    KindText{ParamKind::UnpatchedGlobal, 91, "Bass"},
    KindText{ParamKind::UnpatchedGlobal, 92, "Treble"},
    KindText{ParamKind::UnpatchedGlobal, 93, "Bass Frequency"},
    KindText{ParamKind::UnpatchedGlobal, 94, "Treble Frequency"},
    KindText{ParamKind::UnpatchedGlobal, 95, "Decimation"},
    KindText{ParamKind::UnpatchedGlobal, 96, "Bitcrush"},
    KindText{ParamKind::UnpatchedGlobal, 97, "MOD-FX offset"},
    KindText{ParamKind::UnpatchedGlobal, 98, "MOD-FX feedback"},
    KindText{ParamKind::UnpatchedGlobal, 99, "Sidechain shape"},
    KindText{ParamKind::UnpatchedGlobal, 100, "Threshold"},
    KindText{ParamKind::UnpatchedGlobal, 101, "MOD FX rate"},
    KindText{ParamKind::UnpatchedGlobal, 102, "MOD FX depth"},
    KindText{ParamKind::UnpatchedGlobal, 103, "Delay rate"},
    KindText{ParamKind::UnpatchedGlobal, 104, "Delay amount"},
    KindText{ParamKind::UnpatchedGlobal, 105, "Pan"},
    KindText{ParamKind::UnpatchedGlobal, 106, "LPF frequency"},
    KindText{ParamKind::UnpatchedGlobal, 107, "LPF resonance"},
    KindText{ParamKind::UnpatchedGlobal, 108, "LPF morph"},
    KindText{ParamKind::UnpatchedGlobal, 109, "HPF frequency"},
    KindText{ParamKind::UnpatchedGlobal, 110, "HPF resonance"},
    KindText{ParamKind::UnpatchedGlobal, 111, "HPF Morph"},
    KindText{ParamKind::UnpatchedGlobal, 112, "Reverb amount"},
    KindText{ParamKind::UnpatchedGlobal, 113, "Master level"},
    KindText{ParamKind::UnpatchedGlobal, 114, "Sidechain level"},
    KindText{ParamKind::UnpatchedGlobal, 115, "Master pitch"},
    KindText{ParamKind::UnpatchedGlobal, 116, "Tempo"},
    KindText{ParamKind::Expression, 0, "Pitch bend"},
    KindText{ParamKind::Expression, 1, "Mod wheel"},
    KindText{ParamKind::Expression, 2, "Channel pressure"},
    KindText{ParamKind::Arp, 0, "Arp gate"},
    KindText{ParamKind::Arp, 1, "Arp rate"},
    KindText{ParamKind::Arp, 2, "Arp rhythm"},
    KindText{ParamKind::Arp, 3, "Arp seq length"},
    KindText{ParamKind::Arp, 4, "Arp chord poly"},
    KindText{ParamKind::Arp, 5, "Arp ratc amount"},
    KindText{ParamKind::Arp, 6, "Note prob"},
    KindText{ParamKind::Arp, 7, "Arp bass prob"},
    KindText{ParamKind::Arp, 8, "Arp swap prob"},
    KindText{ParamKind::Arp, 9, "Arp glide prob"},
    KindText{ParamKind::Arp, 10, "Reverse prob"},
    KindText{ParamKind::Arp, 11, "Arp chord prob"},
    KindText{ParamKind::Arp, 12, "Arp ratc prob"},
    KindText{ParamKind::Arp, 13, "Velocity spread"},
    KindText{ParamKind::Arp, 14, "Arp gate spread"},
    KindText{ParamKind::Arp, 15, "Arp octa spread"},
};
constexpr std::array kFilteredKindTexts{
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 108, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 111, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
};
/// @}

/// @name The names by kind and runtime index (`param_name_at`), and where the filter modes rename one.
/// @{
constexpr std::array kIndexTexts{
    KindText{ParamKind::Patched, 0, "Osc1 level"},
    KindText{ParamKind::Patched, 1, "Osc2 level"},
    KindText{ParamKind::Patched, 2, "Level"},
    KindText{ParamKind::Patched, 3, "Noise level"},
    KindText{ParamKind::Patched, 4, "FM mod1 level"},
    KindText{ParamKind::Patched, 5, "FM mod2 level"},
    KindText{ParamKind::Patched, 6, "Wavefolder"},
    KindText{ParamKind::Patched, 7, "FM mod1 feedback"},
    KindText{ParamKind::Patched, 8, "FM mod2 feedback"},
    KindText{ParamKind::Patched, 9, "Osc1 feedback"},
    KindText{ParamKind::Patched, 10, "Osc2 feedback"},
    KindText{ParamKind::Patched, 11, "LPF resonance"},
    KindText{ParamKind::Patched, 12, "HPF resonance"},
    KindText{ParamKind::Patched, 13, "Env1 sustain"},
    KindText{ParamKind::Patched, 14, "Env2 sustain"},
    KindText{ParamKind::Patched, 15, "Env3 sustain"},
    KindText{ParamKind::Patched, 16, "Env4 sustain"},
    KindText{ParamKind::Patched, 17, "LPF morph"},
    KindText{ParamKind::Patched, 18, "HPF morph"},
    KindText{ParamKind::Patched, 19, "Osc1 pulse width"},
    KindText{ParamKind::Patched, 20, "Osc2 pulse width"},
    KindText{ParamKind::Patched, 21, "Osc1 wave position"},
    KindText{ParamKind::Patched, 22, "Osc2 wave position"},
    KindText{ParamKind::Patched, 23, "Master Pan"},
    KindText{ParamKind::Patched, 24, "LPF frequency"},
    KindText{ParamKind::Patched, 25, "Master Pitch"},
    KindText{ParamKind::Patched, 26, "Osc1 pitch"},
    KindText{ParamKind::Patched, 27, "Osc2 pitch"},
    KindText{ParamKind::Patched, 28, "FM mod1 pitch"},
    KindText{ParamKind::Patched, 29, "FM mod2 pitch"},
    KindText{ParamKind::Patched, 30, "HPF frequency"},
    KindText{ParamKind::Patched, 31, "LFO2 rate"},
    KindText{ParamKind::Patched, 32, "LFO4 rate"},
    KindText{ParamKind::Patched, 33, "Env1 attack"},
    KindText{ParamKind::Patched, 34, "Env2 attack"},
    KindText{ParamKind::Patched, 35, "Env3 attack"},
    KindText{ParamKind::Patched, 36, "Env4 attack"},
    KindText{ParamKind::Patched, 37, "Env1 decay"},
    KindText{ParamKind::Patched, 38, "Env2 decay"},
    KindText{ParamKind::Patched, 39, "Env3 decay"},
    KindText{ParamKind::Patched, 40, "Env4 decay"},
    KindText{ParamKind::Patched, 41, "Env1 release"},
    KindText{ParamKind::Patched, 42, "Env2 release"},
    KindText{ParamKind::Patched, 43, "Env3 release"},
    KindText{ParamKind::Patched, 44, "Env4 release"},
    KindText{ParamKind::Patched, 45, "DX7 level"},
    KindText{ParamKind::Patched, 46, "DX7 amp mod"},
    KindText{ParamKind::Patched, 47, "DX7 pitch"},
    KindText{ParamKind::Patched, 48, "Master Level"},
    KindText{ParamKind::Patched, 49, "Sidechain Level"},
    KindText{ParamKind::Patched, 50, "Reverb amount"},
    KindText{ParamKind::Patched, 51, "Mod-FX depth"},
    KindText{ParamKind::Patched, 52, "Delay amount"},
    KindText{ParamKind::Patched, 53, "Delay rate"},
    KindText{ParamKind::Patched, 54, "Mod-FX rate"},
    KindText{ParamKind::Patched, 55, "LFO1 rate"},
    KindText{ParamKind::Patched, 56, "LFO3 rate"},
    KindText{ParamKind::Patched, 57, "Arp rate"},
    KindText{ParamKind::UnpatchedSound, 0, "Stutter Rate"},
    KindText{ParamKind::UnpatchedSound, 1, "Bass"},
    KindText{ParamKind::UnpatchedSound, 2, "Treble"},
    KindText{ParamKind::UnpatchedSound, 3, "Bass Frequency"},
    KindText{ParamKind::UnpatchedSound, 4, "Treble Frequency"},
    KindText{ParamKind::UnpatchedSound, 5, "Decimation"},
    KindText{ParamKind::UnpatchedSound, 6, "Bitcrush"},
    KindText{ParamKind::UnpatchedSound, 7, "MOD-FX offset"},
    KindText{ParamKind::UnpatchedSound, 8, "MOD-FX feedback"},
    KindText{ParamKind::UnpatchedSound, 9, "Sidechain shape"},
    KindText{ParamKind::UnpatchedSound, 10, "Threshold"},
    KindText{ParamKind::UnpatchedSound, 11, "Portamento"},
    KindText{ParamKind::UnpatchedGlobal, 0, "Stutter Rate"},
    KindText{ParamKind::UnpatchedGlobal, 1, "Bass"},
    KindText{ParamKind::UnpatchedGlobal, 2, "Treble"},
    KindText{ParamKind::UnpatchedGlobal, 3, "Bass Frequency"},
    KindText{ParamKind::UnpatchedGlobal, 4, "Treble Frequency"},
    KindText{ParamKind::UnpatchedGlobal, 5, "Decimation"},
    KindText{ParamKind::UnpatchedGlobal, 6, "Bitcrush"},
    KindText{ParamKind::UnpatchedGlobal, 7, "MOD-FX offset"},
    KindText{ParamKind::UnpatchedGlobal, 8, "MOD-FX feedback"},
    KindText{ParamKind::UnpatchedGlobal, 9, "Sidechain shape"},
    KindText{ParamKind::UnpatchedGlobal, 10, "Threshold"},
    KindText{ParamKind::UnpatchedGlobal, 11, "MOD FX rate"},
    KindText{ParamKind::UnpatchedGlobal, 12, "MOD FX depth"},
    KindText{ParamKind::UnpatchedGlobal, 13, "Delay rate"},
    KindText{ParamKind::UnpatchedGlobal, 14, "Delay amount"},
    KindText{ParamKind::UnpatchedGlobal, 15, "Pan"},
    KindText{ParamKind::UnpatchedGlobal, 16, "LPF frequency"},
    KindText{ParamKind::UnpatchedGlobal, 17, "LPF resonance"},
    KindText{ParamKind::UnpatchedGlobal, 18, "LPF morph"},
    KindText{ParamKind::UnpatchedGlobal, 19, "HPF frequency"},
    KindText{ParamKind::UnpatchedGlobal, 20, "HPF resonance"},
    KindText{ParamKind::UnpatchedGlobal, 21, "HPF Morph"},
    KindText{ParamKind::UnpatchedGlobal, 22, "Reverb amount"},
    KindText{ParamKind::UnpatchedGlobal, 23, "Master level"},
    KindText{ParamKind::UnpatchedGlobal, 24, "Sidechain level"},
    KindText{ParamKind::UnpatchedGlobal, 25, "Master pitch"},
    KindText{ParamKind::UnpatchedGlobal, 26, "Tempo"},
    KindText{ParamKind::Expression, 0, "Pitch bend"},
    KindText{ParamKind::Expression, 1, "Mod wheel"},
    KindText{ParamKind::Expression, 2, "Channel pressure"},
    KindText{ParamKind::Arp, 0, "Arp gate"},
    KindText{ParamKind::Arp, 1, "Arp rate"},
    KindText{ParamKind::Arp, 2, "Arp rhythm"},
    KindText{ParamKind::Arp, 3, "Arp seq length"},
    KindText{ParamKind::Arp, 4, "Arp chord poly"},
    KindText{ParamKind::Arp, 5, "Arp ratc amount"},
    KindText{ParamKind::Arp, 6, "Note prob"},
    KindText{ParamKind::Arp, 7, "Arp bass prob"},
    KindText{ParamKind::Arp, 8, "Arp swap prob"},
    KindText{ParamKind::Arp, 9, "Arp glide prob"},
    KindText{ParamKind::Arp, 10, "Reverse prob"},
    KindText{ParamKind::Arp, 11, "Arp chord prob"},
    KindText{ParamKind::Arp, 12, "Arp ratc prob"},
    KindText{ParamKind::Arp, 13, "Velocity spread"},
    KindText{ParamKind::Arp, 14, "Arp gate spread"},
    KindText{ParamKind::Arp, 15, "Arp octa spread"},
};
constexpr std::array kFilteredIndexTexts{
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 17, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::Patched, 18, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 18, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredKindText{ParamKind::UnpatchedGlobal, 21, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
};
/// @}

/// @name The names by owner and id, and where the filter modes rename one.
/// @{
constexpr std::array kOwnerTexts{
    OwnerText{OwnerPlugin::INSTRUMENT, 0, "Osc1 level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 1, "Osc2 level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 2, "Level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 3, "Noise level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 4, "FM mod1 level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 5, "FM mod2 level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 6, "Wavefolder"},
    OwnerText{OwnerPlugin::INSTRUMENT, 7, "FM mod1 feedback"},
    OwnerText{OwnerPlugin::INSTRUMENT, 8, "FM mod2 feedback"},
    OwnerText{OwnerPlugin::INSTRUMENT, 9, "Osc1 feedback"},
    OwnerText{OwnerPlugin::INSTRUMENT, 10, "Osc2 feedback"},
    OwnerText{OwnerPlugin::INSTRUMENT, 11, "LPF resonance"},
    OwnerText{OwnerPlugin::INSTRUMENT, 12, "HPF resonance"},
    OwnerText{OwnerPlugin::INSTRUMENT, 13, "Env1 sustain"},
    OwnerText{OwnerPlugin::INSTRUMENT, 14, "Env2 sustain"},
    OwnerText{OwnerPlugin::INSTRUMENT, 15, "Env3 sustain"},
    OwnerText{OwnerPlugin::INSTRUMENT, 16, "Env4 sustain"},
    OwnerText{OwnerPlugin::INSTRUMENT, 17, "LPF morph"},
    OwnerText{OwnerPlugin::INSTRUMENT, 18, "HPF morph"},
    OwnerText{OwnerPlugin::INSTRUMENT, 19, "Osc1 pulse width"},
    OwnerText{OwnerPlugin::INSTRUMENT, 20, "Osc2 pulse width"},
    OwnerText{OwnerPlugin::INSTRUMENT, 21, "Osc1 wave position"},
    OwnerText{OwnerPlugin::INSTRUMENT, 22, "Osc2 wave position"},
    OwnerText{OwnerPlugin::INSTRUMENT, 23, "Master Pan"},
    OwnerText{OwnerPlugin::INSTRUMENT, 24, "LPF frequency"},
    OwnerText{OwnerPlugin::INSTRUMENT, 25, "Master Pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 26, "Osc1 pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 27, "Osc2 pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 28, "FM mod1 pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 29, "FM mod2 pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 30, "HPF frequency"},
    OwnerText{OwnerPlugin::INSTRUMENT, 31, "LFO2 rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 32, "LFO4 rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 33, "Env1 attack"},
    OwnerText{OwnerPlugin::INSTRUMENT, 34, "Env2 attack"},
    OwnerText{OwnerPlugin::INSTRUMENT, 35, "Env3 attack"},
    OwnerText{OwnerPlugin::INSTRUMENT, 36, "Env4 attack"},
    OwnerText{OwnerPlugin::INSTRUMENT, 37, "Env1 decay"},
    OwnerText{OwnerPlugin::INSTRUMENT, 38, "Env2 decay"},
    OwnerText{OwnerPlugin::INSTRUMENT, 39, "Env3 decay"},
    OwnerText{OwnerPlugin::INSTRUMENT, 40, "Env4 decay"},
    OwnerText{OwnerPlugin::INSTRUMENT, 41, "Env1 release"},
    OwnerText{OwnerPlugin::INSTRUMENT, 42, "Env2 release"},
    OwnerText{OwnerPlugin::INSTRUMENT, 43, "Env3 release"},
    OwnerText{OwnerPlugin::INSTRUMENT, 44, "Env4 release"},
    OwnerText{OwnerPlugin::INSTRUMENT, 45, "Master Level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 46, "Sidechain Level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 47, "Reverb amount"},
    OwnerText{OwnerPlugin::INSTRUMENT, 48, "Mod-FX depth"},
    OwnerText{OwnerPlugin::INSTRUMENT, 49, "Delay amount"},
    OwnerText{OwnerPlugin::INSTRUMENT, 50, "Delay rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 51, "Mod-FX rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 52, "LFO1 rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 53, "LFO3 rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 54, "Arp rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 55, "DX7 level"},
    OwnerText{OwnerPlugin::INSTRUMENT, 56, "DX7 amp mod"},
    OwnerText{OwnerPlugin::INSTRUMENT, 57, "DX7 pitch"},
    OwnerText{OwnerPlugin::INSTRUMENT, 90, "Stutter Rate"},
    OwnerText{OwnerPlugin::INSTRUMENT, 91, "Bass"},
    OwnerText{OwnerPlugin::INSTRUMENT, 92, "Treble"},
    OwnerText{OwnerPlugin::INSTRUMENT, 93, "Bass Frequency"},
    OwnerText{OwnerPlugin::INSTRUMENT, 94, "Treble Frequency"},
    OwnerText{OwnerPlugin::INSTRUMENT, 95, "Decimation"},
    OwnerText{OwnerPlugin::INSTRUMENT, 96, "Bitcrush"},
    OwnerText{OwnerPlugin::INSTRUMENT, 97, "MOD-FX offset"},
    OwnerText{OwnerPlugin::INSTRUMENT, 98, "MOD-FX feedback"},
    OwnerText{OwnerPlugin::INSTRUMENT, 99, "Sidechain shape"},
    OwnerText{OwnerPlugin::INSTRUMENT, 100, "Threshold"},
    OwnerText{OwnerPlugin::INSTRUMENT, 101, "Portamento"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 90, "Stutter Rate"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 91, "Bass"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 92, "Treble"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 93, "Bass Frequency"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 94, "Treble Frequency"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 95, "Decimation"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 96, "Bitcrush"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 97, "MOD-FX offset"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 98, "MOD-FX feedback"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 99, "Sidechain shape"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 100, "Threshold"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 101, "MOD FX rate"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 102, "MOD FX depth"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 103, "Delay rate"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 104, "Delay amount"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 105, "Pan"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 106, "LPF frequency"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 107, "LPF resonance"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, "LPF morph"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 109, "HPF frequency"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 110, "HPF resonance"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, "HPF Morph"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 112, "Reverb amount"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 113, "Master level"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 114, "Sidechain level"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 115, "Master pitch"},
    OwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 116, "Tempo"},
};
constexpr std::array kFilteredOwnerTexts{
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 17, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::INSTRUMENT, 18, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor12dB, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dB, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch,
	                  "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dBDrive, HpfMode::HpLadder,
	                  "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 108, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF drive"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredOwnerText{OwnerPlugin::GLOBAL_EFFECTABLE, 111, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
};
/// @}

constexpr std::array kExpressionTexts{
    IdText{0, "Pitch bend"},
    IdText{1, "Mod wheel"},
    IdText{2, "Channel pressure"},
};

constexpr std::array kArpTexts{
    IdText{0, "Arp gate"},         IdText{1, "Arp rate"},         IdText{2, "Arp rhythm"},
    IdText{3, "Arp seq length"},   IdText{4, "Arp chord poly"},   IdText{5, "Arp ratc amount"},
    IdText{6, "Note prob"},        IdText{7, "Arp bass prob"},    IdText{8, "Arp swap prob"},
    IdText{9, "Arp glide prob"},   IdText{10, "Reverse prob"},    IdText{11, "Arp chord prob"},
    IdText{12, "Arp ratc prob"},   IdText{13, "Velocity spread"}, IdText{14, "Arp gate spread"},
    IdText{15, "Arp octa spread"},
};

/// @name The patched params' short names, by id, and where the filter modes rename one.
/// @{
constexpr std::array kShortTexts{
    IdText{0, "Osc1 level"},   IdText{1, "Osc2 level"},  IdText{2, "Level"},       IdText{3, "Noise"},
    IdText{4, "Mod1 level"},   IdText{5, "Mod2 level"},  IdText{6, "Wavefold"},    IdText{7, "Mod1 feed"},
    IdText{8, "Mod2 feed"},    IdText{9, "Osc1 feed"},   IdText{10, "Osc2 feed"},  IdText{11, "LPF reso"},
    IdText{12, "HPF reso"},    IdText{13, "Env1 sus"},   IdText{14, "Env2 sus"},   IdText{15, "Env3 sus"},
    IdText{16, "Env4 sus"},    IdText{17, "LPF Morph"},  IdText{18, "HPF Morph"},  IdText{19, "Osc1 PW"},
    IdText{20, "Osc2 PW"},     IdText{21, "Osc1 wave"},  IdText{22, "Osc2 wave"},  IdText{23, "Pan"},
    IdText{24, "LPf freq"},    IdText{25, "Pitch"},      IdText{26, "Osc1 pitch"}, IdText{27, "Osc2 pitch"},
    IdText{28, "Mod1 pitch"},  IdText{29, "Mod1 pitch"}, IdText{30, "HPF freq"},   IdText{31, "LFO2 rate"},
    IdText{32, "LFO4 rate"},   IdText{33, "Env1attack"}, IdText{34, "Env2attack"}, IdText{35, "Env3attack"},
    IdText{36, "Env4attack"},  IdText{37, "Env1 decay"}, IdText{38, "Env2 decay"}, IdText{39, "Env3 decay"},
    IdText{40, "Env4 decay"},  IdText{41, "Env1 rel"},   IdText{42, "Env2 rel"},   IdText{43, "Env3 rel"},
    IdText{44, "Env4 rel"},    IdText{45, "POSTFXLVL"},  IdText{46, "Side level"}, IdText{47, "Reverb amt"},
    IdText{48, "ModFXdepth"},  IdText{49, "Delay feed"}, IdText{50, "Delay rate"}, IdText{51, "ModFX rate"},
    IdText{52, "LFO1 rate"},   IdText{53, "LFO3 rate"},  IdText{54, "Arp. rate"},  IdText{55, "DX7 level"},
    IdText{56, "DX7 amp mod"}, IdText{57, "DX7 pitch"},
};
constexpr std::array kFilteredShortTexts{
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::Off, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::Off, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF Drive"},
    FilteredIdText{18, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
};
/// @}

/// @name The patched params' short names, by patched index, and where the filter modes rename one.
/// @{
constexpr std::array kShortIndexTexts{
    IdText{0, "Osc1 level"},  IdText{1, "Osc2 level"},  IdText{2, "Level"},        IdText{3, "Noise"},
    IdText{4, "Mod1 level"},  IdText{5, "Mod2 level"},  IdText{6, "Wavefold"},     IdText{7, "Mod1 feed"},
    IdText{8, "Mod2 feed"},   IdText{9, "Osc1 feed"},   IdText{10, "Osc2 feed"},   IdText{11, "LPF reso"},
    IdText{12, "HPF reso"},   IdText{13, "Env1 sus"},   IdText{14, "Env2 sus"},    IdText{15, "Env3 sus"},
    IdText{16, "Env4 sus"},   IdText{17, "LPF Morph"},  IdText{18, "HPF Morph"},   IdText{19, "Osc1 PW"},
    IdText{20, "Osc2 PW"},    IdText{21, "Osc1 wave"},  IdText{22, "Osc2 wave"},   IdText{23, "Pan"},
    IdText{24, "LPf freq"},   IdText{25, "Pitch"},      IdText{26, "Osc1 pitch"},  IdText{27, "Osc2 pitch"},
    IdText{28, "Mod1 pitch"}, IdText{29, "Mod1 pitch"}, IdText{30, "HPF freq"},    IdText{31, "LFO2 rate"},
    IdText{32, "LFO4 rate"},  IdText{33, "Env1attack"}, IdText{34, "Env2attack"},  IdText{35, "Env3attack"},
    IdText{36, "Env4attack"}, IdText{37, "Env1 decay"}, IdText{38, "Env2 decay"},  IdText{39, "Env3 decay"},
    IdText{40, "Env4 decay"}, IdText{41, "Env1 rel"},   IdText{42, "Env2 rel"},    IdText{43, "Env3 rel"},
    IdText{44, "Env4 rel"},   IdText{45, "DX7 level"},  IdText{46, "DX7 amp mod"}, IdText{47, "DX7 pitch"},
    IdText{48, "POSTFXLVL"},  IdText{49, "Side level"}, IdText{50, "Reverb amt"},  IdText{51, "ModFXdepth"},
    IdText{52, "Delay feed"}, IdText{53, "Delay rate"}, IdText{54, "ModFX rate"},  IdText{55, "LFO1 rate"},
    IdText{56, "LFO3 rate"},  IdText{57, "Arp. rate"},
};
constexpr std::array kFilteredShortIndexTexts{
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor12dB, HpfMode::Off, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dB, HpfMode::Off, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "LPF Drive"},
    FilteredIdText{17, LpfMode::Transistor24dBDrive, HpfMode::Off, "LPF Drive"},
    FilteredIdText{18, LpfMode::Transistor12dB, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Transistor24dB, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Transistor24dBDrive, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::SvfBand, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::SvfNotch, HpfMode::HpLadder, "HPF FM"},
    FilteredIdText{18, LpfMode::Off, HpfMode::HpLadder, "HPF FM"},
};
/// @}

constexpr std::array kEnvelopeTexts{
    EnvelopeText{13, 0, EnvelopeMode::Ar, false, "Env1 level"},
    EnvelopeText{13, 0, EnvelopeMode::Ar, true, "Env1 level"},
    EnvelopeText{13, 0, EnvelopeMode::Mpe, false, "Env1 level"},
    EnvelopeText{13, 0, EnvelopeMode::Mpe, true, "Env1 level"},
    EnvelopeText{14, 1, EnvelopeMode::Ar, false, "Env2 level"},
    EnvelopeText{14, 1, EnvelopeMode::Ar, true, "Env2 level"},
    EnvelopeText{14, 1, EnvelopeMode::Mpe, false, "Env2 level"},
    EnvelopeText{14, 1, EnvelopeMode::Mpe, true, "Env2 level"},
    EnvelopeText{15, 2, EnvelopeMode::Ar, false, "Env3 level"},
    EnvelopeText{15, 2, EnvelopeMode::Ar, true, "Env3 level"},
    EnvelopeText{15, 2, EnvelopeMode::Mpe, false, "Env3 level"},
    EnvelopeText{15, 2, EnvelopeMode::Mpe, true, "Env3 level"},
    EnvelopeText{16, 3, EnvelopeMode::Ar, false, "Env4 level"},
    EnvelopeText{16, 3, EnvelopeMode::Ar, true, "Env4 level"},
    EnvelopeText{16, 3, EnvelopeMode::Mpe, false, "Env4 level"},
    EnvelopeText{16, 3, EnvelopeMode::Mpe, true, "Env4 level"},
    EnvelopeText{37, 0, EnvelopeMode::Ahd, false, "Env1 hold"},
    EnvelopeText{37, 0, EnvelopeMode::Ahd, true, "Env1 hold"},
    EnvelopeText{38, 1, EnvelopeMode::Ahd, false, "Env2 hold"},
    EnvelopeText{38, 1, EnvelopeMode::Ahd, true, "Env2 hold"},
    EnvelopeText{39, 2, EnvelopeMode::Ahd, false, "Env3 hold"},
    EnvelopeText{39, 2, EnvelopeMode::Ahd, true, "Env3 hold"},
    EnvelopeText{40, 3, EnvelopeMode::Ahd, false, "Env4 hold"},
    EnvelopeText{40, 3, EnvelopeMode::Ahd, true, "Env4 hold"},
    EnvelopeText{41, 0, EnvelopeMode::Ahd, false, "Env1 decay"},
    EnvelopeText{41, 0, EnvelopeMode::Ahd, true, "Env1 decay"},
    EnvelopeText{42, 1, EnvelopeMode::Ahd, false, "Env2 decay"},
    EnvelopeText{42, 1, EnvelopeMode::Ahd, true, "Env2 decay"},
    EnvelopeText{43, 2, EnvelopeMode::Ahd, false, "Env3 decay"},
    EnvelopeText{43, 2, EnvelopeMode::Ahd, true, "Env3 decay"},
    EnvelopeText{44, 3, EnvelopeMode::Ahd, false, "Env4 decay"},
    EnvelopeText{44, 3, EnvelopeMode::Ahd, true, "Env4 decay"},
};

std::string text_of(deluge::ui::l10n::TextId id) {
	return std::string{deluge::ui::l10n::text(id)};
}

std::string text_of(const char* name) {
	return std::string{name};
}

std::string text_of(const std::optional<services::ParamLabel>& label) {
	return label ? std::string{label->text()} : std::string{"(usual)"};
}

/// @brief The text @p table gives the entry @p matches picks, or @p fallback.
template <typename Table, typename Match>
std::string expected(const Table& table, Match matches, std::string_view fallback) {
	const auto found = std::ranges::find_if(table, matches);
	return std::string{found != table.end() ? found->text : fallback};
}

} // namespace

// clang-format off
describe param_name_texts("services' param names", ${
	it("names every param by kind and id as before", _ {
		for (const ParamKind kind : kKinds) {
			for (uint32_t id = 0; id < kIdLimit; ++id) {
				expect(text_of(services::param_name(kind, ParamId{id}))).to_equal(expected(kKindTexts, [&](const KindText& e) { return e.kind == kind && e.id == id; }, "None"));
			}
		}
	});
	it("renames the morph params by kind under the filter modes as before", _ {
		for (const ParamKind kind : kKinds) {
			for (uint32_t id = 0; id < kNamedLimit; ++id) {
				const std::string plain = text_of(services::param_name(kind, ParamId{id}));
				for (const LpfMode lpf : kLpfModes) {
					for (const HpfMode hpf : kHpfModes) {
						expect(text_of(services::param_name(kind, ParamId{id}, lpf, hpf))).to_equal(expected(kFilteredKindTexts, [&](const FilteredKindText& e) { return e.kind == kind && e.id == id && e.lpf == lpf && e.hpf == hpf; }, plain));
					}
				}
			}
		}
	});
	it("names every param by kind and runtime index as before", _ {
		for (const ParamKind kind : kKinds) {
			for (uint32_t index = 0; index < kIdLimit; ++index) {
				expect(text_of(services::param_name_at(kind, index))).to_equal(expected(kIndexTexts, [&](const KindText& e) { return e.kind == kind && e.id == index; }, "None"));
			}
		}
	});
	it("renames the morph params by runtime index under the filter modes as before", _ {
		for (const ParamKind kind : kKinds) {
			for (uint32_t index = 0; index < kNamedLimit; ++index) {
				const std::string plain = text_of(services::param_name_at(kind, index));
				for (const LpfMode lpf : kLpfModes) {
					for (const HpfMode hpf : kHpfModes) {
						expect(text_of(services::param_name_at(kind, index, lpf, hpf))).to_equal(expected(kFilteredIndexTexts, [&](const FilteredKindText& e) { return e.kind == kind && e.id == index && e.lpf == lpf && e.hpf == hpf; }, plain));
					}
				}
			}
		}
	});
	it("names every param by owner and id as before, renamed under the filter modes", _ {
		for (const OwnerPlugin owner : kOwners) {
			for (uint32_t id = 0; id < kIdLimit; ++id) {
				const std::string plain = expected(kOwnerTexts, [&](const OwnerText& e) { return e.owner == owner && e.id == id; }, "None");
				expect(text_of(services::param_name(owner, ParamId{id}))).to_equal(plain);
				for (const LpfMode lpf : kLpfModes) {
					for (const HpfMode hpf : kHpfModes) {
						expect(text_of(services::param_name(owner, ParamId{id}, lpf, hpf))).to_equal(expected(kFilteredOwnerTexts, [&](const FilteredOwnerText& e) { return e.owner == owner && e.id == id && e.lpf == lpf && e.hpf == hpf; }, plain));
					}
				}
			}
		}
	});
	it("names the expression axes and the arp's params as before", _ {
		for (uint32_t id = 0; id < kIdLimit; ++id) {
			expect(text_of(services::expression_param_name(ParamId{id}))).to_equal(expected(kExpressionTexts, [&](const IdText& e) { return e.id == id; }, "None"));
			expect(text_of(services::arp_param_name(ParamId{id}))).to_equal(expected(kArpTexts, [&](const IdText& e) { return e.id == id; }, "None"));
		}
	});
	it("gives the patched params' short names as before, by id and by index, renamed under the filter modes", _ {
		for (uint32_t id = 0; id < kIdLimit; ++id) {
			const std::string by_id = expected(kShortTexts, [&](const IdText& e) { return e.id == id; }, "");
			const std::string by_index = expected(kShortIndexTexts, [&](const IdText& e) { return e.id == id; }, "");
			expect(text_of(services::patched_param_short_name(ParamId{id}))).to_equal(by_id);
			expect(text_of(services::patched_param_short_name_at(id))).to_equal(by_index);
			for (const LpfMode lpf : kLpfModes) {
				for (const HpfMode hpf : kHpfModes) {
					expect(text_of(services::patched_param_short_name(ParamId{id}, lpf, hpf))).to_equal(expected(kFilteredShortTexts, [&](const FilteredIdText& e) { return e.id == id && e.lpf == lpf && e.hpf == hpf; }, by_id));
					expect(text_of(services::patched_param_short_name_at(id, lpf, hpf))).to_equal(expected(kFilteredShortIndexTexts, [&](const FilteredIdText& e) { return e.id == id && e.lpf == lpf && e.hpf == hpf; }, by_index));
				}
			}
		}
	});
	it("names the params an envelope's mode gives another job as before, by id and by patched index", _ {
		for (uint32_t id = 0; id < kIdLimit; ++id) {
			for (size_t envelope = 0; envelope < 4; ++envelope) {
				for (const EnvelopeMode mode : kEnvelopeModes) {
					services::EnvelopeModes modes{};
					modes[envelope] = mode;
					for (const bool brief : {false, true}) {
						const std::string want = expected(kEnvelopeTexts, [&](const EnvelopeText& e) { return e.id == id && e.envelope == envelope && e.mode == mode && e.brief == brief; }, "(usual)");
						expect(text_of(services::envelope_param_name(ParamId{id}, modes, brief))).to_equal(want);
						expect(text_of(services::envelope_param_name_at(ParamKind::Patched, id, modes, brief))).to_equal(want);
						expect(text_of(services::envelope_param_name_at(ParamKind::UnpatchedSound, id, modes, brief))).to_equal(std::string{"(usual)"});
					}
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(param_name_texts_spec, param_name_texts)
