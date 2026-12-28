#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "support/printers/runtime_slot_printer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "support/printers/param_id_printer.h"

#include <cppspec.hpp>

import deluge.instruments.classic.params;

using namespace deluge::instruments::classic::params;
using deluge::plugin::ParamId;
using deluge::plugin::ParamScope;

namespace {
struct Pinned {
	uint32_t id;
	std::string_view name;
};
/// Every row, forever: an id never changes its name, and a name never changes its id.
constexpr std::array<Pinned, 70> kPinned{{
    {0, "oscAVolume"},
    {1, "oscBVolume"},
    {2, "volume"},
    {3, "noiseVolume"},
    {4, "modulator1Volume"},
    {5, "modulator2Volume"},
    {6, "waveFold"},
    {7, "modulator1Feedback"},
    {8, "modulator2Feedback"},
    {9, "carrier1Feedback"},
    {10, "carrier2Feedback"},
    {11, "lpfResonance"},
    {12, "hpfResonance"},
    {13, "env1Sustain"},
    {14, "env2Sustain"},
    {15, "env3Sustain"},
    {16, "env4Sustain"},
    {17, "lpfMorph"},
    {18, "hpfMorph"},
    {19, "oscAPhaseWidth"},
    {20, "oscBPhaseWidth"},
    {21, "oscAWavetablePosition"},
    {22, "oscBWavetablePosition"},
    {23, "pan"},
    {24, "lpfFrequency"},
    {25, "pitch"},
    {26, "oscAPitch"},
    {27, "oscBPitch"},
    {28, "modulator1Pitch"},
    {29, "modulator2Pitch"},
    {30, "hpfFrequency"},
    {31, "lfo2Rate"},
    {32, "lfo4Rate"},
    {33, "env1Attack"},
    {34, "env2Attack"},
    {35, "env3Attack"},
    {36, "env4Attack"},
    {37, "env1Decay"},
    {38, "env2Decay"},
    {39, "env3Decay"},
    {40, "env4Decay"},
    {41, "env1Release"},
    {42, "env2Release"},
    {43, "env3Release"},
    {44, "env4Release"},
    {45, "volumePostFX"},
    {46, "volumePostReverbSend"},
    {47, "reverbAmount"},
    {48, "modFXDepth"},
    {49, "delayFeedback"},
    {50, "delayRate"},
    {51, "modFXRate"},
    {52, "lfo1Rate"},
    {53, "lfo3Rate"},
    {54, "arpRate"},
    {55, "dx7Level"},
    {56, "dx7AmpMod"},
    {57, "dx7PitchAdjust"},
    {90, "stutterRate"},
    {91, "bass"},
    {92, "treble"},
    {93, "bassFreq"},
    {94, "trebleFreq"},
    {95, "sampleRateReduction"},
    {96, "bitcrushAmount"},
    {97, "modFXOffset"},
    {98, "modFXFeedback"},
    {99, "compressorShape"},
    {100, "compressorThreshold"},
    {101, "portamento"},
}};
constexpr std::array<uint32_t, 7> kCentred{23, 25, 26, 27, 28, 29, 57};
namespace plugin = deluge::plugin;

/// The rows written out field for field: the oracle the table's rows must equal, however the table builds them.
constexpr std::array<plugin::ParamInfo, 22> kRecordedEffectRows{{
    {.id = kLpfResonance, .file_name = "lpfResonance", .scope = plugin::ParamScope::PerVoice},
    {.id = kHpfResonance,
	 .file_name = "hpfResonance",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kLpfMorph,
	 .file_name = "lpfMorph",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kHpfMorph,
	 .file_name = "hpfMorph",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kLpfFrequency,
	 .file_name = "lpfFrequency",
	 .scope = plugin::ParamScope::PerVoice,
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kHpfFrequency,
	 .file_name = "hpfFrequency",
	 .scope = plugin::ParamScope::PerVoice,
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kReverbAmount,
	 .file_name = "reverbAmount",
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::SmoothedUserOnly},
    {.id = kModFXDepth, .file_name = "modFXDepth", .flags = plugin::ParamFlag::Smoothed},
    {.id = kDelayFeedback,
	 .file_name = "delayFeedback",
	 .default_value = std::numeric_limits<int32_t>::min(),
	 .flags = plugin::ParamFlag::MiddleDetent | plugin::ParamFlag::Smoothed},
    {.id = kDelayRate, .file_name = "delayRate", .flags = plugin::ParamFlag::MiddleDetent},
    {.id = kModFXRate, .file_name = "modFXRate"},
    {.id = kStutterRate, .file_name = "stutterRate"},
    {.id = kBass, .file_name = "bass", .flags = plugin::ParamFlag::MiddleDetent},
    {.id = kTreble, .file_name = "treble", .flags = plugin::ParamFlag::MiddleDetent},
    {.id = kBassFreq, .file_name = "bassFreq"},
    {.id = kTrebleFreq, .file_name = "trebleFreq"},
    {.id = kSampleRateReduction,
	 .file_name = "sampleRateReduction",
	 .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kBitcrushAmount, .file_name = "bitcrushAmount", .default_value = std::numeric_limits<int32_t>::min()},
    {.id = kModFXOffset, .file_name = "modFXOffset"},
    {.id = kModFXFeedback, .file_name = "modFXFeedback"},
    {.id = kCompressorShape, .file_name = "compressorShape", .default_value = -601295438},
    {.id = kCompressorThreshold, .file_name = "compressorThreshold", .mapping = plugin::MappingKind::Unipolar},
}};

/// Every field of @p row as text, so a failing comparison names the row and shows the field that differs.
std::string row_text(const plugin::ParamInfo& row) {
	return std::format("{} {} scope {} units {} default {} range [{}, {}] mapping {} flags {:#x}", row.id.value,
	                   row.file_name, static_cast<int>(row.scope), static_cast<int>(row.units), row.default_value,
	                   row.range.min, row.range.max, static_cast<int>(row.mapping), row.flags.bits);
}
} // namespace

// clang-format off
describe params("the Deluge instrument's param table", ${
	it("pins every row's id and file name, in id order", _ {
		for (size_t i = 0; i < kPinned.size(); ++i) {
			expect(kParams[i].id.value).to_equal(kPinned[i].id);
			expect(kParams[i].file_name).to_equal(kPinned[i].name);
		}
	});

	it("pins every row's runtime index: the per-voice params first, the DX7's after them, the sound-wide ones three on, unpatched ids from 90", _ {
		for (const Pinned& row : kPinned) {
			auto slot = runtime_slot(ParamId{row.id});
			expect(slot).to_have_value();
			uint32_t want = row.id;
			if (row.id >= 90) {
				want = row.id - 90;
			}
			else if (row.id >= 55) {
				want = row.id - 55 + 45;
			}
			else if (row.id >= 45) {
				want = row.id + 3;
			}
			expect(static_cast<int>(slot->set))
			    .to_equal(static_cast<int>(row.id < kUnpatchedFirstId ? RuntimeSet::Patched : RuntimeSet::Unpatched));
			expect(static_cast<uint32_t>(slot->index)).to_equal(want);
			expect(param_id(*slot).value).to_equal(row.id);
		}
		expect(*runtime_slot(kVolumePostFX)).to_equal(RuntimeSlot{RuntimeSet::Patched, 48});
		expect(*runtime_slot(kDx7Level)).to_equal(RuntimeSlot{RuntimeSet::Patched, 45});
		expect(*runtime_slot(kArpRate)).to_equal(RuntimeSlot{RuntimeSet::Patched, 57});
		expect(runtime_slot(ParamId{58})).not_().to_have_value();
		expect(runtime_slot(ParamId{89})).not_().to_have_value();
		expect(runtime_slot(ParamId{117})).not_().to_have_value();
	});

	it("names a param in a packed word by its runtime index, and every other byte as it is", _ {
		expect(flat_index(kVolumePostFX)).to_equal(48u);
		expect(flat_index(kDx7Pitch)).to_equal(47u);
		expect(flat_index(kStutterRate)).to_equal(90u);
		for (uint32_t flat = 0; flat < 256; ++flat) {
			expect(flat_index(flat_param_id(flat))).to_equal(flat);
		}
	});

	it("names each constant for its row", _ {
		expect(kOscAVolume.value).to_equal(0u);
		expect(kPan.value).to_equal(23u);
		expect(kVolumePostFX.value).to_equal(45u);
		expect(kArpRate.value).to_equal(54u);
		expect(kDx7Level.value).to_equal(55u);
		expect(kDx7AmpMod.value).to_equal(56u);
		expect(kDx7Pitch.value).to_equal(57u);
		expect(kStutterRate.value).to_equal(90u);
		expect(kPortamento.value).to_equal(101u);
	});

	it("scopes the voice params and the DX7's per voice and the rest per sound", _ {
		for (const auto& row : kParams) {
			bool perVoice = row.id.value <= 44 || (row.id.value >= 55 && row.id.value <= 57);
			expect(static_cast<int>(row.scope))
			    .to_equal(static_cast<int>(perVoice ? ParamScope::PerVoice : ParamScope::PerSound));
			expect(is_sound_wide(row.id)).to_equal(!perVoice);
		}
	});

	it("gives each of the DX7's params every field of its oscillator A counterpart's row but its id and name", _ {
		const std::pair<ParamId, ParamId> kCounterparts[] = {{kDx7Level, kOscAVolume},
		                                                     {kDx7AmpMod, kOscAPhaseWidth},
		                                                     {kDx7Pitch, kOscAPitch}};
		for (const auto& [dx7, osc] : kCounterparts) {
			plugin::ParamInfo mirrored = *deluge::plugin::find_param(kParams, osc);
			const plugin::ParamInfo& row = *deluge::plugin::find_param(kParams, dx7);
			mirrored.id = row.id;
			mirrored.file_name = row.file_name;
			expect(row_text(row)).to_equal(row_text(mirrored));
		}
	});

	it("marks pan and the pitches centred, and nothing else", _ {
		for (const auto& row : kParams) {
			bool centred = std::ranges::find(kCentred, row.id.value) != kCentred.end();
			expect(row.flags.has(deluge::plugin::ParamFlag::Centred)).to_equal(centred);
		}
	});

	it("stores its ids in two blocks that hold every row and nothing else", _ {
		expect(kParamBlocks[0].first.value).to_equal(0u);
		expect(kParamBlocks[0].count).to_equal(58u);
		expect(kParamBlocks[1].first.value).to_equal(90u);
		expect(kParamBlocks[1].count).to_equal(12u);
		for (const auto& row : kParams) {
			expect(row.id).to_satisfy([](ParamId id) { return kParamBlocks[0].contains(id) || kParamBlocks[1].contains(id); });
		}
	});

	it("starts a new instance with its params' defaults", _ {
		expect(deluge::plugin::find_param(kParams, kOscAVolume)->default_value)
		    .to_equal(std::numeric_limits<int32_t>::max());
		expect(deluge::plugin::find_param(kParams, kPortamento)->default_value)
		    .to_equal(std::numeric_limits<int32_t>::min());
		expect(deluge::plugin::find_param(kParams, kPan)->default_value).to_equal(0);
	});

	it("has one row per name", _ {
		for (const auto& row : kParams) {
			expect(deluge::plugin::find_param(kParams, row.file_name)).to_equal(&row);
		}
	});

	it("keeps every effect row's fields as recorded", _ {
		for (const auto& recorded : kRecordedEffectRows) {
			const auto* row = deluge::plugin::find_param(kParams, recorded.id);
			expect(row == nullptr ? std::string{"no row "} + row_text(recorded) : row_text(*row))
			    .to_equal(row_text(recorded));
		}
	});

	it("names each unpatched effect's params by their ids, in the effect's order", _ {
		expect(kEqIds[0].value).to_equal(91U);
		expect(kEqIds[3].value).to_equal(94U);
		expect(kBitcrushIds[0].value).to_equal(96U);
		expect(kBitcrushIds[1].value).to_equal(95U);
	});
});

CPPSPEC_SPEC(params)
