#pragma once

// Every menu item's param, by node id over nodes::kAllRoots, as the menu's kind tables named it: recorded from the
// tables before they named params by table and id (menu_param_ids_spec). The DX7 page's level, amp mod and transpose,
// which those tables never had, are the DX7's own level, amplitude modulation and pitch adjust.

#include <cstdint>

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::menu::reference {

using deluge::ui::l10n::TextId;

/// @brief One menu item's param: its node, its name, the table its id is in (0 the sound's, 1 the chain's), the id,
///        and whether it is a patched param. The name is the catalog key, not its number, which moves whenever an
///        entry is added before it.
struct MenuParamCell {
	uint16_t node{0};
	TextId name{TextId::Empty};
	uint8_t table{0};
	uint32_t id{0};
	bool patched{false};
};

inline constexpr MenuParamCell kMenuParamIds[] = {
    {18, TextId::VolumeLevel, 0, 45, true},
    {23, TextId::Pan, 0, 23, true},
    {24, TextId::MasterTranspose, 0, 25, true},
    {34, TextId::Gate, 0, 101, false},
    {36, TextId::Rate, 0, 54, true},
    {44, TextId::Rhythm, 0, 102, false},
    {46, TextId::SequenceLength, 0, 103, false},
    {53, TextId::SpreadGate, 0, 113, false},
    {55, TextId::SpreadOctave, 0, 114, false},
    {57, TextId::SpreadVelocity, 0, 115, false},
    {59, TextId::NumberOfRatchets, 0, 105, false},
    {61, TextId::RatchetProbability, 0, 112, false},
    {63, TextId::ChordPolyphony, 0, 104, false},
    {65, TextId::ChordProbability, 0, 111, false},
    {67, TextId::NoteProbability, 0, 106, false},
    {69, TextId::SwapProbability, 0, 109, false},
    {71, TextId::BassProbability, 0, 108, false},
    {73, TextId::GlideProbability, 0, 110, false},
    {75, TextId::ReverseProbability, 0, 107, false},
    {77, TextId::Threshold, 0, 100, false},
    {86, TextId::Frequency, 0, 24, true},
    {87, TextId::Resonance, 0, 11, true},
    {88, TextId::LpfMorph, 0, 17, true},
    {91, TextId::Frequency, 0, 30, true},
    {92, TextId::Resonance, 0, 12, true},
    {93, TextId::HpfMorph, 0, 18, true},
    {97, TextId::Bass, 0, 91, false},
    {98, TextId::BassFrequency, 0, 93, false},
    {99, TextId::TrebleFrequency, 0, 94, false},
    {100, TextId::Treble, 0, 92, false},
    {102, TextId::Amount, 0, 49, true},
    {105, TextId::Rate, 0, 50, true},
    {108, TextId::Amount, 0, 47, true},
    {123, TextId::Rate, 0, 90, false},
    {128, TextId::Depth, 0, 48, true},
    {129, TextId::Rate, 0, 51, true},
    {130, TextId::Feedback, 0, 98, false},
    {131, TextId::Offset, 0, 97, false},
    {134, TextId::Bitcrush, 0, 96, false},
    {135, TextId::Decimation, 0, 95, false},
    {136, TextId::Wavefold, 0, 6, true},
    {137, TextId::NoiseLevel, 0, 3, true},
    {141, TextId::Shape, 0, 99, false},
    {148, TextId::Transpose, 0, 26, true},
    {149, TextId::WaveIndex, 0, 21, true},
    {150, TextId::PulseWidth, 0, 19, true},
    {151, TextId::Feedback, 0, 9, true},
    {161, TextId::Transpose, 0, 57, true},
    {162, TextId::PulseWidth, 0, 56, true},
    {164, TextId::VolumeLevel, 0, 55, true},
    {168, TextId::Transpose, 0, 27, true},
    {169, TextId::WaveIndex, 0, 22, true},
    {170, TextId::PulseWidth, 0, 20, true},
    {171, TextId::Feedback, 0, 10, true},
    {181, TextId::Transpose, 0, 28, true},
    {182, TextId::Feedback, 0, 7, true},
    {185, TextId::Transpose, 0, 29, true},
    {186, TextId::Feedback, 0, 8, true},
    {190, TextId::OscLevelMenuTitle, 0, 0, true},
    {191, TextId::OscLevelMenuTitle, 0, 1, true},
    {192, TextId::FmModLevelMenuTitle, 0, 4, true},
    {193, TextId::FmModLevelMenuTitle, 0, 5, true},
    {196, TextId::Attack, 0, 33, true},
    {197, TextId::Decay, 0, 37, true},
    {198, TextId::Sustain, 0, 13, true},
    {199, TextId::Release, 0, 41, true},
    {204, TextId::Attack, 0, 34, true},
    {205, TextId::Decay, 0, 38, true},
    {206, TextId::Sustain, 0, 14, true},
    {207, TextId::Release, 0, 42, true},
    {212, TextId::Attack, 0, 35, true},
    {213, TextId::Decay, 0, 39, true},
    {214, TextId::Sustain, 0, 15, true},
    {215, TextId::Release, 0, 43, true},
    {220, TextId::Attack, 0, 36, true},
    {221, TextId::Decay, 0, 40, true},
    {222, TextId::Sustain, 0, 16, true},
    {223, TextId::Release, 0, 44, true},
    {230, TextId::Rate, 0, 52, true},
    {234, TextId::Rate, 0, 31, true},
    {238, TextId::Rate, 0, 53, true},
    {242, TextId::Rate, 0, 32, true},
    {247, TextId::Portamento, 0, 116, false},
    {290, TextId::VolumeLevel, 1, 129, false},
    {291, TextId::Pan, 1, 121, false},
    {294, TextId::Frequency, 1, 122, false},
    {295, TextId::Resonance, 1, 123, false},
    {296, TextId::Morph, 1, 124, false},
    {298, TextId::Frequency, 1, 125, false},
    {299, TextId::Resonance, 1, 126, false},
    {300, TextId::Morph, 1, 127, false},
    {303, TextId::Amount, 1, 119, false},
    {304, TextId::Rate, 1, 118, false},
    {306, TextId::Amount, 1, 128, false},
    {308, TextId::Depth, 1, 117, false},
    {309, TextId::Rate, 1, 116, false},
    {312, TextId::VolumeDucking, 1, 130, false},
    {314, TextId::Transpose, 1, 131, false},
    {346, TextId::Pitch, 1, 131, false},
    {349, TextId::Rate, 1, 120, false},
};

} // namespace deluge::ui::scenes::menu::reference
