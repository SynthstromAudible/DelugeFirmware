#include "host/chains/params.h"
#include "host/params/rows.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/plugin_id.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.classic.params;

using namespace deluge::host::params;
using namespace deluge::instruments::classic::params;
using deluge::plugin::ParamId;
using deluge::plugin::ParamKind;

// clang-format off
describe param_predicates("which collection and id a param is, and what the knob does with it", ${
	it("numbers a collection's index as the runtime does", _ {
		expect(runtime_param_id(ParamKind::Patched, 2)->value).to_equal(2U);
		expect(runtime_param_id(ParamKind::UnpatchedSound, 12)->value).to_equal(102U);
		expect(runtime_param_id(ParamKind::UnpatchedGlobal, 0)->value).to_equal(90U);
		expect(runtime_param_id(ParamKind::None, 3)->value).to_equal(93U);
		expect(runtime_param_id(ParamKind::Expression, 1)->value).to_equal(1U);
	});

	it("gives a patch cable's packed word and an out-of-range index no id", _ {
		expect(runtime_param_id(ParamKind::PatchCable, 0x0102U)).not_().to_have_value();
		expect(runtime_param_id(ParamKind::UnpatchedSound, 0xFFFFFFFFU)).not_().to_have_value();
		expect(param_row_at(ParamKind::Patched, 0xFFFFFFFFU)).to_be_null();
	});

	it("names a constant id's runtime index", _ {
		expect(static_cast<uint32_t>(runtime_index(kPan))).to_equal(23U);
		expect(static_cast<uint32_t>(runtime_index(kPortamento))).to_equal(11U);
		expect(static_cast<uint32_t>(runtime_index(kFirstGlobalParam))).to_equal(48U);
		expect(static_cast<uint32_t>(runtime_index(kDx7Level))).to_equal(45U);
	});

	it("finds a row by index as it does by id", _ {
		expect(param_row_at(ParamKind::Patched, 2)).to_equal(param_row(ParamKind::Patched, kVolume));
		expect(param_row_at(ParamKind::UnpatchedSound, 11))
		    .to_equal(param_row(ParamKind::UnpatchedSound, kPortamento));
		expect(param_row_at(ParamKind::UnpatchedGlobal, 26)).to_equal(
		    param_row(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kTempo));
		expect(param_row_at(ParamKind::UnpatchedSound, 12)).to_be_null();
		expect(param_row_at(ParamKind::Expression, 0)).to_be_null();
	});

	it("answers the predicates by index too", _ {
		expect(is_stutter_rate_at(ParamKind::UnpatchedGlobal, 0)).to_be_true();
		expect(is_stutter_rate_at(ParamKind::Patched, 0)).to_be_false();
		expect(is_bipolar_at(ParamKind::PatchCable, 0x0102U)).to_be_true();
		expect(is_bipolar_at(ParamKind::Patched, 23)).to_be_true();
		expect(is_bipolar_at(ParamKind::Patched, 2)).to_be_false();
		expect(is_bipolar_at(ParamKind::Expression, 0)).to_be_true();
	});

	it("finds the row of a sound's patched or unpatched param", _ {
		expect(param_row(ParamKind::Patched, kVolume)->id.value).to_equal(kVolume.value);
		expect(param_row(ParamKind::UnpatchedSound, kPortamento)->id.value).to_equal(kPortamento.value);
	});

	it("finds a global effectable's rows in the host chain's table and no patched row there", _ {
		expect(param_row(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kTempo)->id.value)
		    .to_equal(deluge::host::chains::param::kTempo.value);
		expect(param_row(ParamKind::UnpatchedGlobal, kVolume)).to_be_null();
		expect(param_row(ParamKind::UnpatchedSound, kVolume)).to_be_null();
		expect(param_row(ParamKind::Expression, ParamId{0})).to_be_null();
	});

	it("knows the stutter rate under both unpatched kinds", _ {
		expect(is_stutter_rate(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kStutterRate)).to_be_true();
		expect(is_stutter_rate(ParamKind::UnpatchedSound, deluge::host::chains::param::kStutterRate)).to_be_true();
		expect(is_stutter_rate(ParamKind::Patched, deluge::host::chains::param::kStutterRate)).to_be_false();
		expect(is_stutter_rate(ParamKind::UnpatchedSound, kPortamento)).to_be_false();
	});

	it("calls a centred param, a cable depth and the pitch-bend axis bipolar", _ {
		expect(is_bipolar(ParamKind::Patched, kPan)).to_be_true();
		expect(is_bipolar(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kPan)).to_be_true();
		expect(is_bipolar(ParamKind::PatchCable, ParamId{0})).to_be_true();
		expect(is_bipolar(ParamKind::Expression, kExpressionPitchBend)).to_be_true();
	});

	it("calls an uncentred param, another expression axis and a host space bipolar-free", _ {
		expect(is_bipolar(ParamKind::Patched, kVolume)).to_be_false();
		expect(is_bipolar(ParamKind::UnpatchedSound, kPortamento)).to_be_false();
		expect(is_bipolar(ParamKind::Expression, ParamId{1})).to_be_false();
		expect(is_bipolar(ParamKind::Midi, ParamId{0})).to_be_false();
	});
});
// clang-format on

// clang-format off
describe rows_of_the_instrument("the rows the runtime's numbering names in the Deluge instrument's table", ${
	it("gives a patched runtime index its param's id, and a host space's index as its own id", _ {
		using deluge::plugin::ParamKind;
		expect(runtime_param_id(ParamKind::Patched, 45)->value).to_equal(kDx7Level.value);
		expect(runtime_param_id(ParamKind::Patched, 48)->value).to_equal(kVolumePostFX.value);
		expect(runtime_param_id(ParamKind::Patched, 57)->value).to_equal(kArpRate.value);
		for (const ParamKind kind : {ParamKind::Static, ParamKind::Midi, ParamKind::Expression, ParamKind::Arp}) {
			expect(runtime_param_id(kind, 45)->value).to_equal(45u);
			expect(runtime_param_id(kind, 48)->value).to_equal(48u);
		}
		expect(param_row_at(ParamKind::Patched, 48)->file_name).to_equal(std::string_view{"volumePostFX"});
		expect(param_row_at(ParamKind::Patched, 45)->file_name).to_equal(std::string_view{"dx7Level"});
		expect(is_bipolar(ParamKind::Patched, kDx7Pitch)).to_equal(true);
		expect(is_bipolar(ParamKind::Patched, kDelayRate)).to_equal(false);
	});

	it("finds a param in the table of the plugin that owns it, and in no other", _ {
		// An id each table has and the other lacks, found by looking in the tables themselves.
		const auto only_in = [](std::span<const deluge::plugin::ParamInfo> in, std::span<const deluge::plugin::ParamInfo> not_in) {
			const auto at = std::ranges::find_if(in, [&](const deluge::plugin::ParamInfo& p) {
				return deluge::plugin::find_param(not_in, p.id) == nullptr;
			});
			return at == in.end() ? std::optional<deluge::plugin::ParamId>{} : std::optional{at->id};
		};
		const std::optional<deluge::plugin::ParamId> sound_only = only_in(kParams, deluge::host::chains::kParams);
		const std::optional<deluge::plugin::ParamId> global_only = only_in(deluge::host::chains::kParams, kParams);
		expect(sound_only.has_value()).to_be_true();
		expect(global_only.has_value()).to_be_true();
		if (!sound_only || !global_only) {
			return;
		}
		expect(has_engine_param(deluge::plugin::kDelugeInstrument, *sound_only)).to_be_true();
		expect(has_engine_param(deluge::plugin::kGlobalEffectable, *global_only)).to_be_true();
		expect(has_engine_param(deluge::plugin::kGlobalEffectable, *sound_only)).to_be_false();
		expect(has_engine_param(deluge::plugin::kDelugeInstrument, *global_only)).to_be_false();
		expect(has_engine_param(deluge::plugin::kDelugeInstrument, deluge::plugin::ParamId{4000})).to_be_false();
		expect(has_engine_param(deluge::plugin::kGlobalEffectable, deluge::plugin::ParamId{4000})).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(param_rows_spec, param_predicates, rows_of_the_instrument)
