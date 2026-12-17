#include "host/chains/params.h"
#include "instruments/classic/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"

#include <cstdint>

#include <cppspec.hpp>

using namespace deluge::instruments::classic;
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
		expect(static_cast<uint32_t>(runtime_index(param::kPan))).to_equal(23U);
		expect(static_cast<uint32_t>(runtime_index(param::kPortamento))).to_equal(11U);
		expect(static_cast<uint32_t>(runtime_index(kFirstGlobalParam))).to_equal(48U);
		expect(static_cast<uint32_t>(runtime_index(param::kDx7Level))).to_equal(45U);
	});

	it("finds a row by index as it does by id", _ {
		expect(param_row_at(ParamKind::Patched, 2)).to_equal(param_row(ParamKind::Patched, param::kVolume));
		expect(param_row_at(ParamKind::UnpatchedSound, 11))
		    .to_equal(param_row(ParamKind::UnpatchedSound, param::kPortamento));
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
		expect(param_row(ParamKind::Patched, param::kVolume)->id.value).to_equal(param::kVolume.value);
		expect(param_row(ParamKind::UnpatchedSound, param::kPortamento)->id.value).to_equal(param::kPortamento.value);
	});

	it("finds a global effectable's rows in the host chain's table and no patched row there", _ {
		expect(param_row(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kTempo)->id.value)
		    .to_equal(deluge::host::chains::param::kTempo.value);
		expect(param_row(ParamKind::UnpatchedGlobal, param::kVolume)).to_be_null();
		expect(param_row(ParamKind::UnpatchedSound, param::kVolume)).to_be_null();
		expect(param_row(ParamKind::Expression, ParamId{0})).to_be_null();
	});

	it("knows the stutter rate under both unpatched kinds", _ {
		expect(is_stutter_rate(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kStutterRate)).to_be_true();
		expect(is_stutter_rate(ParamKind::UnpatchedSound, deluge::host::chains::param::kStutterRate)).to_be_true();
		expect(is_stutter_rate(ParamKind::Patched, deluge::host::chains::param::kStutterRate)).to_be_false();
		expect(is_stutter_rate(ParamKind::UnpatchedSound, param::kPortamento)).to_be_false();
	});

	it("calls a centred param, a cable depth and the pitch-bend axis bipolar", _ {
		expect(is_bipolar(ParamKind::Patched, param::kPan)).to_be_true();
		expect(is_bipolar(ParamKind::UnpatchedGlobal, deluge::host::chains::param::kPan)).to_be_true();
		expect(is_bipolar(ParamKind::PatchCable, ParamId{0})).to_be_true();
		expect(is_bipolar(ParamKind::Expression, kExpressionPitchBend)).to_be_true();
	});

	it("calls an uncentred param, another expression axis and a host space bipolar-free", _ {
		expect(is_bipolar(ParamKind::Patched, param::kVolume)).to_be_false();
		expect(is_bipolar(ParamKind::UnpatchedSound, param::kPortamento)).to_be_false();
		expect(is_bipolar(ParamKind::Expression, ParamId{1})).to_be_false();
		expect(is_bipolar(ParamKind::Midi, ParamId{0})).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(param_predicates)
