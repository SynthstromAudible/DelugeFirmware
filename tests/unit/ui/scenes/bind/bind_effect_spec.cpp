#include "effects/settings.h"
#include "effects/state.h"
#include "effects/words.h"
#include "fakes.h"
#include "gui/l10n/setting_names.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "project/fx_chain.h"
#include "support/model_fixture.h"
#include "ui/scenes/bind/chain_reader.h"
#include "ui/scenes/bind/dispatch.h"
#include "ui/scenes/bind/setting_context.h"

#include "support/record_state.h"
#include "ui/scenes/bind/target.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::ui::scenes::bind;
using deluge::effects::HpfMode;
using deluge::effects::LpfMode;
using deluge::project::ChainAddress;
using deluge::ui::scenes::bind::test::FakeTrackFacts;
using deluge::ui::scenes::bind::test::kAudioChain;
using deluge::ui::scenes::bind::test::kDrum;
using deluge::ui::scenes::bind::test::kKitChain;
using deluge::ui::scenes::bind::test::kMasterChain;
using deluge::ui::scenes::bind::test::kSynth;
using deluge::ui::scenes::bind::test::ModelFixture;

namespace {
Target effect(std::string_view path) {
	return {.kind = Target::Kind::EFFECT, .path = path};
}

Addresses on_chain(ChainAddress chain, ChainOwner owner) {
	return {.chain = chain, .chain_owner = owner};
}

/// The names choice_names gives for @p path at @p where, as their ids.
std::vector<int64_t> names_at(ModelFixture& fixture, std::string_view path, const Addresses& where) {
	std::array<ChoiceName, 32> out{};
	const size_t count = choice_names(effect(path), &fixture.song, where, fixture.ports(), out);
	std::vector<int64_t> ids;
	for (size_t i = 0; i < count; ++i) {
		ids.push_back(static_cast<int64_t>(out[i].name));
	}
	return ids;
}

/// The names @p owner's table gives @p path in @p context, every choice applying.
std::vector<int64_t> table_names(deluge::plugin::PluginId owner, std::string_view path,
                                 deluge::plugin::SettingContext shown_for) {
	const auto* names = deluge::l10n::setting_names(owner, path, shown_for);
	std::vector<int64_t> ids;
	if (names != nullptr) {
		for (const auto name : names->choices) {
			ids.push_back(static_cast<int64_t>(name));
		}
	}
	return ids;
}

/// The paths where held_effect_setting does not agree with effect_setting_value read through stored_value.
std::vector<std::string> held_mismatches(const deluge::effects::EffectStates& states) {
	std::vector<std::string> mismatched;
	for (const auto& row : deluge::effects::kEffectSettings) {
		const auto value = deluge::effects::effect_setting_value(states, row.path);
		const auto held = deluge::effects::held_effect_setting(states, row.path);
		std::optional<int32_t> want;
		if (value) {
			if (row.kind == deluge::plugin::SettingKind::Choice) {
				want = deluge::plugin::stored_value(row, value->str());
			}
			else if (const auto n = deluge::plugin::whole_number(value->str())) {
				want = static_cast<int32_t>(*n);
			}
		}
		if (held != want) {
			mismatched.emplace_back(row.path);
		}
	}
	return mismatched;
}
} // namespace

// clang-format off
describe bind_effect("an effect target on a sound or a chain", ${
	it("reads an effect row's held value as its file word or number gives it", _ {
		deluge::effects::EffectStates states;
		expect(held_mismatches(states)).to_equal(std::vector<std::string>{});
		states.filter.lpf_mode = LpfMode::Off;
		states.delay.ping_pong = false;
		states.saturation.clipping_amount = 7;
		states.sidechain.attack = 123456;
		expect(held_mismatches(states)).to_equal(std::vector<std::string>{});
		expect(deluge::effects::held_effect_setting(states, "osc1/type").has_value()).to_be_false();
	});

	it("reads a sound's own effects through its slot", _ {
		ModelFixture fixture;
		deluge::instruments::classic::SoundState state = fixture.host.sound.states.at(kSynth.id);
		deluge::instruments::classic::sound_effects(state).filter.lpf_mode = LpfMode::SvfNotch;
		fixture.set_state(kSynth, state);
		const auto shown = view(effect("lpfMode"), &fixture.song, {.slot = kSynth}, fixture.ports());
		expect(shown.has_value()).to_be_true();
		const auto& row = *deluge::plugin::find_setting(deluge::effects::kEffectSettings, "lpfMode");
		expect(shown->value).to_equal(static_cast<int32_t>(deluge::plugin::stored_value(row, "SVF_Notch").value_or(-1)));
	});

	it("reads each chain's own effects", _ {
		ModelFixture fixture;
		fixture.host.tracks.chains[FakeTrackFacts::chain_key(kKitChain)].delay.ping_pong = false;
		fixture.host.tracks.chains[FakeTrackFacts::chain_key(kAudioChain)].saturation.clipping_amount = 9;
		fixture.host.tracks.chains[FakeTrackFacts::chain_key(kMasterChain)].delay.ping_pong = false;
		const ChainReader kit{fixture.song, kKitChain, fixture.host.tracks};
		const ChainReader audio{fixture.song, kAudioChain, fixture.host.tracks};
		const ChainReader master{fixture.song, kMasterChain, fixture.host.tracks};
		expect(kit.resolved()).to_be_true();
		expect(audio.resolved()).to_be_true();
		expect(master.resolved()).to_be_true();
		expect(kit.read("delay/pingPong").value_or(-1)).to_equal(0);
		expect(audio.read("delay/pingPong").value_or(-1)).to_equal(1);
		expect(audio.read("clippingAmount").value_or(-1)).to_equal(9);
		expect(master.read("delay/pingPong").value_or(-1)).to_equal(0);
		expect(kit.read("osc1/type").has_value()).to_be_false();
		const auto shown = view(effect("clippingAmount"), &fixture.song, on_chain(kAudioChain, ChainOwner::AudioTrack),
		                        fixture.ports());
		expect(shown.has_value()).to_be_true();
		if (shown.has_value()) {
			expect(shown->applies).to_be_true();
		}
		expect(shown->value).to_equal(9);
	});

	it("gives each kind of chain its owner's context", _ {
		using Owner = deluge::plugin::SettingContext::Owner;
		using Instrument = deluge::plugin::SettingContext::Instrument;
		const auto kit = setting_context(kKitChain, ChainOwner::Kit);
		const auto audio = setting_context(kAudioChain, ChainOwner::AudioTrack);
		const auto master = setting_context(kMasterChain, ChainOwner::Song);
		expect(kit.owner).to_equal(Owner::Kit);
		expect(kit.instrument).to_equal(Instrument::Kit);
		expect(audio.owner).to_equal(Owner::Track);
		expect(audio.instrument).to_equal(Instrument::Audio);
		expect(master.owner).to_equal(Owner::Song);
		expect(master.instrument).to_equal(Instrument::None);
		expect(deluge::plugin::context_is_coherent(kit)).to_be_true();
		expect(deluge::plugin::context_is_coherent(audio)).to_be_true();
		expect(deluge::plugin::context_is_coherent(master)).to_be_true();
	});

	it("does not apply saturation on a kit's chain, nor the sidechain on the master's", _ {
		ModelFixture fixture;
		const auto clipping = view(effect("clippingAmount"), &fixture.song, on_chain(kKitChain, ChainOwner::Kit),
		                           fixture.ports());
		expect(clipping.has_value()).to_be_true();
		expect(clipping->applies).to_be_false();
		const auto attack = view(effect("sidechain/attack"), &fixture.song, on_chain(kMasterChain, ChainOwner::Song),
		                         fixture.ports());
		expect(attack.has_value()).to_be_true();
		expect(attack->applies).to_be_false();
		const auto kit_attack = view(effect("sidechain/attack"), &fixture.song, on_chain(kKitChain, ChainOwner::Kit),
		                             fixture.ports());
		expect(kit_attack.has_value()).to_be_true();
		if (kit_attack.has_value()) {
			expect(kit_attack->applies).to_be_true();
		}
	});

	it("names a chain's choices from the host chains' table and a sound's from the instrument's", _ {
		ModelFixture fixture;
		const auto chain = names_at(fixture, "lpfMode", on_chain(kKitChain, ChainOwner::Kit));
		expect(chain).to_equal(table_names(deluge::plugin::kGlobalEffectable, "lpfMode",
		                                   setting_context(kKitChain, ChainOwner::Kit)));
		expect(chain.empty()).to_be_false();
		const auto sound = names_at(fixture, "lpfMode", {.slot = kDrum});
		expect(sound).to_equal(table_names(deluge::plugin::kDelugeInstrument, "lpfMode",
		                                   setting_context(fixture.song, kDrum, fixture.host.sound, fixture.host.audio)));
	});

	it("resolves nothing for a chain the song does not hold, or with no address", _ {
		ModelFixture fixture;
		const ChainAddress gone{ChainAddress::Kind::OUTPUT, 77};
		expect(view(effect("lpfMode"), &fixture.song, on_chain(gone, ChainOwner::Kit), fixture.ports()).has_value())
		    .to_be_false();
		expect(view(effect("lpfMode"), &fixture.song, {}, fixture.ports()).has_value()).to_be_false();
		expect(ChainReader(fixture.song, gone, fixture.host.tracks).resolved()).to_be_false();
	});

	it("does not resolve a sound target on a chain", _ {
		ModelFixture fixture;
		const Target sound{.kind = Target::Kind::SOUND, .path = "lpfMode"};
		expect(view(sound, &fixture.song, on_chain(kKitChain, ChainOwner::Kit), fixture.ports()).has_value())
		    .to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(bind_effect)
