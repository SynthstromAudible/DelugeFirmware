#include "dsp/core/fixed_point_names.h"
#include "effects/settings.h"
#include "effects/state.h"
#include "effects/words.h"
#include "plugin/types/display_mapping.h"
#include "plugin/types/setting.h"
#include "plugin/types/setting_units.h"
#include "plugin/types/sync.h"
#include "serialization/value.h"
#include "support/printers/value_printer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <cppspec.hpp>

using namespace deluge::effects;
using deluge::serialization::Value;

namespace {
/// What a test reads where from_menu refuses a menu value.
constexpr std::pair<int32_t, int32_t> kNone{-1, -1};

EffectStates busy() {
	EffectStates s;
	s.filter = {.lpf_mode = LpfMode::SvfNotch, .hpf_mode = HpfMode::SvfBand, .route = FilterRoute::Parallel};
	s.saturation.clipping_amount = 3;
	s.mod_fx.type = ModFxType::Grain;
	s.delay = {.ping_pong = false,
	           .type = DelayType::Analog,
	           .sync_type = deluge::plugin::SyncType::Triplet,
	           .sync_level = deluge::plugin::SyncLevel::Eighth};
	s.compressor.threshold = deluge::dsp::Q<31>::from_raw(3 << 24);
	return s;
}

/// The first row whose answer for @p states is one the schema refuses, or empty.
std::string firstUncheckedAnswer(const EffectStates& states) {
	for (const deluge::plugin::SettingInfo& row : kEffectSettings) {
		const std::optional<Value> value = effect_setting_value(states, row.path);
		if (!value || !check_effect_setting(row.path, *value)) {
			return std::string(row.path);
		}
	}
	return {};
}
} // namespace

// clang-format off
describe effect_settings("the effects' settings in an Edit's form", ${
	it("starts the compressor at its Q31 defaults", _ {
		using Q31 = deluge::dsp::Q<31>;
		const CompressorState c{};
		expect(c.attack).to_equal(Q31::from_raw(5 << 24));
		expect(c.release).to_equal(Q31::from_raw(5 << 24));
		expect(c.threshold).to_equal(Q31::from_raw(0));
		expect(c.ratio).to_equal(Q31::from_raw(64 << 24));
		expect(c.sidechain_hpf).to_equal(Q31::from_raw(0));
		expect(c.blend).to_equal(Q31::max());
	});

	it("answers every row with a value the schema allows", _ {
		expect(firstUncheckedAnswer(EffectStates{})).to_equal(std::string{});
		expect(firstUncheckedAnswer(busy())).to_equal(std::string{});
	});
	it("writes a clipping amount past the saturation's range as its highest, and a negative one as off", _ {
		for (const auto& [n, expected] : {std::pair{15, 15}, std::pair{16, 15}, std::pair{300, 15}, std::pair{-1, 0}}) {
			EffectStates states;
			expect(write_effect_setting(states, "clippingAmount", deluge::serialization::Value::make_integer(n)))
			    .to_be_true();
			expect(static_cast<int>(states.saturation.clipping_amount)).to_equal(expected);
		}
	});
	it("gives a sync level as the level itself", _ {
		expect(effect_setting_value(busy(), "delay/syncLevel")->str()).to_equal(std::string("4"));
	});
	it("gives a delay's type as its word, and no longer an analog flag", _ {
		expect(effect_setting_value(busy(), "delay/type")->str()).to_equal(std::string("analog"));
		expect(effect_setting_value(EffectStates{}, "delay/type")->str()).to_equal(std::string("off"));
		expect(effect_setting_value(busy(), "delay/analog")).not_().to_have_value();
	});
	it("gives the compressor's threshold as its state holds it", _ {
		expect(effect_setting_value(busy(), "audioCompressor/thresh")->str()).to_equal(std::to_string(3 << 24));
	});
	it("shows the delay's sync as one menu value over all 28 of its level and type", _ {
		const deluge::plugin::SettingInfo& row = *deluge::plugin::find_setting(kEffectSettings, "delay/syncLevel");
		const deluge::plugin::DisplayMapping& mapping = deluge::plugin::mapping_of(row);
		expect(mapping.kind).to_equal(deluge::plugin::DisplayMappingKind::CombinedSync);
		expect(std::string(mapping.partner)).to_equal(std::string("delay/syncType"));
		expect(row.units).to_equal(deluge::plugin::SettingUnits::SyncLevel);
		expect(deluge::plugin::from_menu(row, 27).value_or(kNone)).to_equal(std::pair<int32_t, int32_t>{9, 2});
		expect(deluge::plugin::from_menu(row, 28)).not_().to_have_value();
	});
	it("shows the sidechain's sync as one menu value over the even levels alone, as main's menu offers", _ {
		const deluge::plugin::SettingInfo& row =
		    *deluge::plugin::find_setting(kEffectSettings, "sidechain/syncLevel");
		const deluge::plugin::DisplayMapping& mapping = deluge::plugin::mapping_of(row);
		expect(mapping.kind).to_equal(deluge::plugin::DisplayMappingKind::CombinedSync);
		expect(std::string(mapping.partner)).to_equal(std::string("sidechain/syncType"));
		expect(row.units).to_equal(deluge::plugin::SettingUnits::SyncLevel);
		expect(deluge::plugin::from_menu(row, 0).value_or(kNone)).to_equal(std::pair<int32_t, int32_t>{0, 0});
		expect(deluge::plugin::from_menu(row, 9).value_or(kNone)).to_equal(std::pair<int32_t, int32_t>{9, 0});
		expect(deluge::plugin::from_menu(row, 10)).not_().to_have_value();
		expect(deluge::plugin::from_menu(row, -1)).not_().to_have_value();
	});
	it("answers nothing for a path it does not hold", _ {
		expect(effect_setting_value(busy(), "osc1/type")).not_().to_have_value();
	});
});

CPPSPEC_SPEC(effect_settings)
