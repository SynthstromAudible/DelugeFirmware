/// @file
/// @brief The setting descriptors' conditions: where a row's menu shows, and which choices a CHOICE row's menu lists.
///
/// A CHOICE row's menu lists the choices that apply in its context (`plugin::setting_choice_applies`), in order: the
/// choke on a kit lane alone, the oscillator types under ring mod and DX7, and the arp's note modes off a kit lane.
///
/// Whether a row's menu shows (`plugin::setting_applies`) is checked over a set of fixtures (each synth mode, polyphony
/// and oscillator type, a kit's sound, MIDI and gate rows and the whole kit, MIDI and CV tracks, an audio clip and the
/// song): a partner row shows exactly where its row shows. And every table's conditions name rows of their own table,
/// with values those rows store.

#include "effects/settings.h"
#include "instruments/classic/settings.h"
#include "plugin/types/arp.h"
#include "plugin/types/setting.h"
#include "processing/engines/audio_engine.h"
#include "project/setting_group.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "support/descriptor_cases.h"
#include "support/descriptor_fixtures.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

std::string verdict(std::string_view fixture, std::string_view path, bool applies) {
	return std::string{fixture} + ": " + std::string{path} + (applies ? " shows" : " does not show");
}

} // namespace

// clang-format off
describe setting_descriptors_voice("The voice rows' descriptors", $ {
	it("offers choke on a kit lane alone", _ {
		const SettingInfo& row = *deluge::plugin::find_setting(deluge::instruments::classic::kSettings, "polyphonic");
		expect(applicable(row, Where::SYNTH, Family::INSTRUMENT).size()).to_equal(4u);
		expect(applicable(row, Where::KIT_LANE, Family::INSTRUMENT).size()).to_equal(5u);
	});
});

describe setting_descriptors_oscillators("The oscillator rows' descriptors", $ {
	it("drops the sample and inputs under ring mod, and DX7 off both oscillators (it is a sound's engine)", _ {
		// The audio inputs are listed only while one is plugged in: unplugged for the lists below, plugged in the last.
		const bool mic = AudioEngine::micPluggedIn;
		const bool line_in = AudioEngine::lineInPluggedIn;
		AudioEngine::micPluggedIn = false;
		AudioEngine::lineInPluggedIn = false;
		const SettingInfo& row = *deluge::plugin::find_setting(deluge::instruments::classic::kSettings, "osc1/type");
		expect(list_of(applicable(row, Where::SYNTH_RINGMOD, Family::INSTRUMENT))).to_equal(std::string{"0,1,2,3,4,5,6,7,"});
		expect(list_of(applicable(row, Where::SYNTH, Family::INSTRUMENT))).to_equal(std::string{"0,1,2,3,4,5,6,7,8,10,"});
		const SettingInfo& second = *deluge::plugin::find_setting(deluge::instruments::classic::kSettings, "osc2/type");
		expect(list_of(applicable(second, Where::SYNTH, Family::INSTRUMENT))).to_equal(std::string{"0,1,2,3,4,5,6,7,8,10,"});
		expect(list_of(applicable(row, Where::KIT_LANE, Family::INSTRUMENT))).to_equal(std::string{"0,1,2,3,4,5,6,7,8,10,"});
		const MenuContext& ctx = enter(Where::SYNTH);
		SettingContext plugged = context_of(Where::SYNTH, Family::INSTRUMENT);
		plugged.audio_inputs_present = true;
		expect(list_of(applicable(row, plugged, ctx, Where::SYNTH)))
		    .to_equal(std::string{"0,1,2,3,4,5,6,7,8,10,11,12,"});
		AudioEngine::micPluggedIn = mic;
		AudioEngine::lineInPluggedIn = line_in;
	});
});

describe setting_descriptors_arp("The arp rows' descriptors", $ {
	it("offers the as-played and pattern note modes off a kit lane alone", _ {
		const SettingInfo& row = *deluge::plugin::find_setting(deluge::plugin::kArpSettingRows, "arpeggiator/noteMode");
		expect(applicable(row, Where::SYNTH, Family::ARP).size()).to_equal(9u);
		expect(applicable(row, Where::KIT_LANE, Family::ARP).size()).to_equal(7u);
	});
});

describe setting_descriptors_applicability("Where each row's menu shows", $ {
	it("shows a partner row exactly where its row shows, in every fixture", _ {
		for (const Fixture& fixture : fixtures()) {
			enter(fixture.where);
			fixture.setup(settle(fixture.where), song_of(fixture.where));
			const MenuContext& ctx = settle(fixture.where);
			for (Family family : fixture.families) {
				const SettingContext descriptor_ctx = descriptor_context(fixture, ctx, family);
				const SpecReader owner{ctx, fixture.where, family};
				for (const SettingInfo& row : table_of(family)) {
					const std::string_view partner_path = deluge::plugin::mapping_of(row).partner_path();
					const SettingInfo* partner = partner_path.empty() ? nullptr : deluge::plugin::find_setting(table_of(family), partner_path);
					if (partner == nullptr) {
						continue;
					}
					const bool applies = deluge::plugin::setting_applies(row, descriptor_ctx, owner.reader());
					expect(verdict(fixture.name, partner->path, deluge::plugin::setting_applies(*partner, descriptor_ctx, owner.reader())))
					    .to_equal(verdict(fixture.name, partner->path, applies));
				}
			}
			unload_files(ctx, song_of(fixture.where));
		}
	});
	it("offers the whole kit's sounds no DX7 oscillator, as no sound's oscillator plays one", _ {
		// main offered DX7 there (`osc::Type::mayUseDx`); the DX7 is a sound's engine, the synth mode's to choose.
		const SettingInfo& row = *deluge::plugin::find_setting(deluge::instruments::classic::kSettings, "osc1/type");
		const MenuContext& ctx = enter(Where::SYNTH);
		const SettingContext whole_kit{.owner = Owner::Kit, .instrument = SettingContext::Instrument::Kit};
		expect(list_of(applicable(row, whole_kit, ctx, Where::SYNTH))).to_equal(std::string{"0,1,2,3,4,5,6,7,8,10,"});
	});
});

describe setting_descriptors_validity("Every table's conditions", $ {
	it("name rows of their own table, with values those rows store, and their display mappings are well formed, in "
	   "every setting group and the arp's",
	   _ {
		// Every id a SettingGroupId can hold: a group added later is walked with the rest.
		using deluge::project::SettingGroupId;
		for (int32_t id = 0; id <= std::numeric_limits<uint8_t>::max(); ++id) {
			const std::span<const SettingInfo> table = deluge::project::table_of(static_cast<SettingGroupId>(id));
			if (table.empty()) {
				continue;
			}
			expect("group " + std::to_string(id) + (deluge::plugin::conditions_are_valid(table) ? " valid" : " invalid"))
			    .to_equal("group " + std::to_string(id) + " valid");
			// The run-time tables (the song's, the instrument device's) are out of reach of a static_assert.
			expect("group " + std::to_string(id)
			       + (deluge::plugin::mappings_are_valid(table) ? " mappings valid" : " mappings invalid"))
			    .to_equal("group " + std::to_string(id) + " mappings valid");
		}
		expect(deluge::plugin::conditions_are_valid(deluge::plugin::kArpRows)).to_be_true();
		expect(deluge::plugin::conditions_are_valid(deluge::instruments::classic::kSettings)).to_be_true();
		expect(deluge::plugin::conditions_are_valid(deluge::effects::kEffectSettings)).to_be_true();
	});
});

// clang-format on

DELUGE_SPEC(setting_descriptors_spec, setting_descriptors_voice, setting_descriptors_oscillators,
            setting_descriptors_arp, setting_descriptors_applicability, setting_descriptors_validity)
