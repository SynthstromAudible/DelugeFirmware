// The Deluge instrument's cable acceptance answers as the running sound does: over every source and patched param, in
// every synth mode, with each filter on and off, each global LFO free and synced, on a synth and on a kit's drum,
// `instruments::classic::cable_allowed` over the sound's typed state agrees with `Sound::maySourcePatchToParam`
// refusing the cable or not.

#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "effects/words.h"
#include "gui/ui/shell_host/host_ports.h"
#include "instruments/classic/cable_acceptance.h"
#include "instruments/classic/cable_records.h"
#include "instruments/classic/sound_state.h"
#include "model/edits/edit.h"
#include "model/fx/effects_owner.h"
#include "modulation/sync.h"
#include "plugin/types/param.h"
#include "processing/players/playing_value.h"
#include "project/lane_write_scope.h"

#include "instruments/classic/settings.h"
#include "instruments/classic/words.h"
#include "io/midi/follow_host.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/set_engine_setting.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/instrument_slot.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "ui/controls/facts.h"

#include "support/song_fixture.h"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

import deluge.serialization.value;
using deluge::effects::HpfMode;
using deluge::effects::LpfMode;

using namespace deluge::ui::scenes;
namespace params = deluge::modulation::params;

namespace {

/// The number of (source, param) pairs on @p sound at @p slot where the two answers differ; the first is named in
/// @p first.
int32_t disagreements(Sound& sound, ParamManager& manager, deluge::project::SlotAddress slot, bool is_drum,
                      std::string& first) {
	const deluge::instruments::classic::SoundState* state =
	    deluge::gui::shell_host::host_ports().sound->sound_state(slot);
	if (state == nullptr) {
		first = "no sound state";
		return 1;
	}
	int32_t found = 0;
	for (uint8_t s = 0; s < static_cast<uint8_t>(PatchSource::None); ++s) {
		for (int32_t p = 0; p < params::kNumParams; ++p) {
			const bool legacy =
			    sound.maySourcePatchToParam(static_cast<PatchSource>(s), static_cast<uint8_t>(p), &manager)
			    != PatchCableAcceptance::DISALLOWED;
			const bool port = deluge::instruments::classic::cable_allowed(
			    static_cast<deluge::instruments::classic::PatchSource>(s),
			    deluge::instruments::classic::params::flat_param_id(static_cast<uint32_t>(p)), *state, is_drum);
			if (legacy != port) {
				if (found++ == 0) {
					char line[96];
					snprintf(line, sizeof line, "source=%d param=%d legacy=%d port=%d", s, static_cast<int>(p), legacy,
					         port);
					first = line;
				}
			}
		}
	}
	return found;
}

/// Takes @p sound's setting at @p path to the file text @p text, through its slot's Edit.
/// @return Whether the Edit applied.
bool set_setting(Sound& sound, Song& song, deluge::project::SlotAddress slot, std::string_view path,
                 std::string_view text) {
	deluge::instruments::classic::SoundState wanted = sound.state();
	const std::optional<deluge::serialization::Value> written = deluge::instruments::classic::canonical_setting(
	    path, deluge::serialization::Value::make_text(std::string(text)));
	if (!written || !deluge::instruments::classic::allows_setting(wanted, path, *written)) {
		return false;
	}
	(void)deluge::instruments::classic::write_setting(wanted, path, *written);
	const std::optional<deluge::serialization::Value> value = deluge::instruments::classic::setting_value(wanted, path);
	if (!value) {
		return false;
	}
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetEngineSetting edit{slot, std::string(path), *value};
	return deluge::edits::apply(ctx, edit) == Error::NONE;
}

/// Syncs @p sound's LFO @p lfo (1–4) evenly to @p level, through its slot's Edits.
void set_lfo_sync(Sound& sound, Song& song, deluge::project::SlotAddress slot, int32_t lfo, SyncLevel level) {
	const std::string prefix = "lfo" + std::to_string(lfo) + "/";
	set_setting(sound, song, slot, prefix + "syncType", std::to_string(std::to_underlying(SyncType::Even)));
	set_setting(sound, song, slot, prefix + "syncLevel", std::to_string(std::to_underlying(level)));
}

/// Sets @p sound into every combination of the settings acceptance reads, and counts disagreements over them all.
int32_t disagreements_everywhere(Sound& sound, Song& song, ParamManager& manager, deluge::project::SlotAddress slot,
                                 bool is_drum, std::string& first) {
	int32_t found = 0;
	// Ring mod takes ring-moddable oscillators; acceptance reads no oscillator type, so both are saws throughout.
	for (const char* path : {"osc1/type", "osc2/type"}) {
		if (!set_setting(sound, song, slot, path, deluge::instruments::classic::to_string(OscType::Saw))) {
			first = std::string(path) + " refused";
			return 1;
		}
	}
	for (const SynthMode mode : {SynthMode::Subtractive, SynthMode::Fm, SynthMode::Ringmod, SynthMode::Dx7}) {
		if (!set_setting(sound, song, slot, "mode", deluge::instruments::classic::to_string(mode))) {
			first = "mode " + std::to_string(static_cast<int>(mode)) + " refused";
			return found + 1;
		}
		for (const LpfMode lpf : {LpfMode::Transistor24dB, LpfMode::Off}) {
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::changeEffects(*sound.effectsOwner(),
				                             [&](deluge::effects::EffectStates& e) { e.filter.lpf_mode = lpf; });
			}
			for (const HpfMode hpf : {HpfMode::HpLadder, HpfMode::Off}) {
				{
					const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
					deluge::model::changeEffects(*sound.effectsOwner(),
					                             [&](deluge::effects::EffectStates& e) { e.filter.hpf_mode = hpf; });
				}
				for (const SyncLevel lfo1 : {SyncLevel::None, SyncLevel::Quarter}) {
					set_lfo_sync(sound, song, slot, 1, lfo1);
					for (const SyncLevel lfo3 : {SyncLevel::None, SyncLevel::Quarter}) {
						set_lfo_sync(sound, song, slot, 3, lfo3);
						std::string here;
						const int32_t n = disagreements(sound, manager, slot, is_drum, here);
						if (n != 0 && found == 0) {
							first = here + " mode=" + std::to_string(static_cast<int>(mode))
							        + " lpf=" + std::to_string(static_cast<int>(lpf))
							        + " hpf=" + std::to_string(static_cast<int>(hpf))
							        + " lfo1=" + std::to_string(static_cast<int>(lfo1))
							        + " lfo3=" + std::to_string(static_cast<int>(lfo3));
						}
						found += n;
					}
				}
			}
		}
	}
	return found;
}

/// Whether @p manager's cables hold the one from @p source to the patched param at runtime index @p p.
bool holds_cable(ParamManager& manager, PatchSource source, uint8_t p) {
	PatchCableSet* cables = manager.getPatchCableSet();
	for (int32_t c = 0; c < cables->numPatchCables; ++c) {
		if (cables->patchCables[c].from == source
		    && cables->patchCables[c].destination.word
		           == deluge::instruments::classic::patch::CableTarget::param(p).word) {
			return true;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe cable_acceptance_coherence("a sound's cable acceptance, against the running sound's", ${
	it("agrees on a synth in every state acceptance reads", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		std::string first;
		const int32_t found = disagreements_everywhere(
		    sound, *f.song, f.clip->paramManager,
		    deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()}, false,
		    first);
		expect(first).to_equal(std::string{});
		expect(found).to_equal(0);
	});

	it("keeps a parked engine's params and cables across a mode switch, reachable again on the way back", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		ParamManager& manager = f.clip->paramManager;
		PatchedParamSet* patched = manager.getPatchedParamSet();
		const auto mode = [&](SynthMode m) {
			return set_setting(sound, *f.song, slot, "mode", deluge::instruments::classic::to_string(m));
		};
		const auto set_value = [&](int32_t p, int32_t value) {
			patched->params[p].setBase(*patched->docForParam(p), patched->baselineOf(p), value);
		};
		expect(mode(SynthMode::Subtractive)).to_equal(true);
		set_value(params::LOCAL_OSC_A_VOLUME, 0x12345678);
		manager.getPatchCableSet()->appendCable({PatchSource::LfoGlobal1,
		                                         deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_OSC_A_VOLUME),
		                                         deluge::instruments::classic::patch::CablePolarity::Bipolar});
		expect(mode(SynthMode::Dx7)).to_equal(true);
		set_value(params::LOCAL_DX7_LEVEL, 0x23456789);
		manager.getPatchCableSet()->appendCable({PatchSource::LfoGlobal2,
		                                         deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_DX7_LEVEL),
		                                         deluge::instruments::classic::patch::CablePolarity::Bipolar});
		// Parked: kept, but no cable reaches it
		expect(deluge::players::shownValue(*patched, params::LOCAL_OSC_A_VOLUME)).to_equal(0x12345678);
		expect(holds_cable(manager, PatchSource::LfoGlobal1, params::LOCAL_OSC_A_VOLUME)).to_equal(true);
		expect(sound.maySourcePatchToParam(PatchSource::LfoGlobal1, params::LOCAL_OSC_A_VOLUME, &manager))
		    .to_equal(PatchCableAcceptance::DISALLOWED);
		expect(mode(SynthMode::Subtractive)).to_equal(true);
		expect(deluge::players::shownValue(*patched, params::LOCAL_DX7_LEVEL)).to_equal(0x23456789);
		expect(holds_cable(manager, PatchSource::LfoGlobal2, params::LOCAL_DX7_LEVEL)).to_equal(true);
		expect(sound.maySourcePatchToParam(PatchSource::LfoGlobal2, params::LOCAL_DX7_LEVEL, &manager))
		    .to_equal(PatchCableAcceptance::DISALLOWED);
		expect(sound.maySourcePatchToParam(PatchSource::LfoGlobal1, params::LOCAL_OSC_A_VOLUME, &manager)).not_()
		    .to_equal(PatchCableAcceptance::DISALLOWED);
		expect(mode(SynthMode::Dx7)).to_equal(true);
		expect(deluge::players::shownValue(*patched, params::LOCAL_OSC_A_VOLUME)).to_equal(0x12345678);
		expect(deluge::players::shownValue(*patched, params::LOCAL_DX7_LEVEL)).to_equal(0x23456789);
		expect(sound.maySourcePatchToParam(PatchSource::LfoGlobal2, params::LOCAL_DX7_LEVEL, &manager)).not_()
		    .to_equal(PatchCableAcceptance::DISALLOWED);
	});

	it("patches the DX7's level and pitch adjust only while the DX7 can sound, as oscillator A's", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		ParamManager& manager = f.clip->paramManager;
		PatchedParamSet* patched = manager.getPatchedParamSet();
		expect(set_setting(sound, *f.song, slot, "mode", deluge::instruments::classic::to_string(SynthMode::Dx7)))
		    .to_equal(true);
		const auto acceptance = [&](uint8_t p) {
			return static_cast<int>(sound.maySourcePatchToParam(PatchSource::LfoGlobal1, p, &manager));
		};
		patched->params[params::LOCAL_DX7_LEVEL].setBase(*patched->docForParam(params::LOCAL_DX7_LEVEL), patched->baselineOf(params::LOCAL_DX7_LEVEL), INT32_MIN);
		expect(acceptance(params::LOCAL_DX7_LEVEL)).to_equal(static_cast<int>(PatchCableAcceptance::EDITABLE));
		expect(acceptance(params::LOCAL_DX7_PITCH_ADJUST)).to_equal(static_cast<int>(PatchCableAcceptance::EDITABLE));
		expect(acceptance(params::LOCAL_DX7_AMP_MOD)).to_equal(static_cast<int>(PatchCableAcceptance::ALLOWED));
		patched->params[params::LOCAL_DX7_LEVEL].setBase(*patched->docForParam(params::LOCAL_DX7_LEVEL), patched->baselineOf(params::LOCAL_DX7_LEVEL), 0x40000000);
		expect(acceptance(params::LOCAL_DX7_LEVEL)).to_equal(static_cast<int>(PatchCableAcceptance::ALLOWED));
		expect(acceptance(params::LOCAL_DX7_PITCH_ADJUST)).to_equal(static_cast<int>(PatchCableAcceptance::ALLOWED));
	});

	it("zeroes the DX7's pitch adjust with no knob on it, as oscillator A's", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		ParamManager& manager = f.clip->paramManager;
		PatchedParamSet* patched = manager.getPatchedParamSet();
		expect(set_setting(sound, *f.song, slot, "mode", deluge::instruments::classic::to_string(SynthMode::Dx7)))
		    .to_equal(true);
		patched->params[params::LOCAL_DX7_PITCH_ADJUST].setBase(*patched->docForParam(params::LOCAL_DX7_PITCH_ADJUST), patched->baselineOf(params::LOCAL_DX7_PITCH_ADJUST),
		                                                        0x100);
		sound.ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(&manager, f.song);
		expect(base_value(0, *patched->docForParam(params::LOCAL_DX7_PITCH_ADJUST))).to_equal(0);
	});

	it("moves a knob or a followed CC on oscillator A's volume onto the DX7's level in DX7 mode, and refuses osc B's", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		namespace ip = deluge::instruments::classic::params;
		const auto at = [&](deluge::plugin::ParamId id) {
			return deluge::project::ParamAddress::of(deluge::project::OwnerId::instrument(*f.instrument->id()),
			                                         deluge::project::engine_target(id.value));
		};
		const deluge::ui::controls::Facts& facts = deluge::midi::followFacts();
		expect(set_setting(sound, *f.song, slot, "mode", deluge::instruments::classic::to_string(SynthMode::Dx7)))
		    .to_equal(true);
		expect(facts.playing_address(at(ip::kOscAVolume))->id.value).to_equal(ip::kDx7Level.value);
		expect(facts.playing_address(at(ip::kOscAPitch))->id.value).to_equal(ip::kDx7Pitch.value);
		expect(facts.playing_address(at(ip::kOscBVolume)).has_value()).to_equal(false);
		expect(facts.playing_address(at(ip::kLpfFrequency))->id.value).to_equal(ip::kLpfFrequency.value);
		expect(set_setting(sound, *f.song, slot, "mode", deluge::instruments::classic::to_string(SynthMode::Subtractive)))
		    .to_equal(true);
		expect(facts.playing_address(at(ip::kOscBVolume))->id.value).to_equal(ip::kOscBVolume.value);
	});

	it("agrees on a kit's drum in every state acceptance reads", _ {
		spec::SongFixture f = spec::make_kit_song();
		f.song->setCurrentClip(f.clip);
		auto* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		std::string first;
		const int32_t found = disagreements_everywhere(
		    *drum, *f.song, row->paramManager,
		    deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *drum->id()}, true, first);
		expect(first).to_equal(std::string{});
		expect(found).to_equal(0);
	});
});

DELUGE_SPEC(cable_acceptance_coherence_spec, cable_acceptance_coherence)
