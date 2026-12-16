// One instrument setting written across a kit's sound drums as one Edit: each drum the fan-out rule picks takes the
// value, record and runtime alike, and its slot still decodes to its typed state.

#include "definitions_cxx.hpp"
#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "model/edits/edit.h"
#include "model/edits/set_kit_setting.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "plugin/types/setting.h"
#include "processing/sound/sound_drum.h"
#include "serialization/value.h"
#include "ui/scenes/menu/nodes/fan_out_rules.h"

#include "support/song_fixture.h"

#include "support/record_state.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::serialization::Value;

namespace {

constexpr int32_t kKitDrums = 16;

/// The drums of @p f's kit whose record or runtime disagrees with @p word at @p path, or whose slot does not decode to
/// its typed state.
std::vector<int> disagreeing(spec::SongFixture& f, std::string_view path, std::string_view word) {
	std::vector<int> found;
	int index = 0;
	for (Drum* drum = static_cast<Kit*>(f.instrument)->drum_at(index); drum != nullptr;
	     drum = static_cast<Kit*>(f.instrument)->drum_at(++index)) {
		auto& sound = *static_cast<SoundDrum*>(drum);
		const auto held = deluge::instruments::classic::setting_value(sound.state(), path);
		auto* slot = f.song->project.resolveSlot(*deluge::bridge::slotAddressOf(sound));
		if (!held || held->str() != word
		    || slot->state.as<deluge::instruments::classic::DelugeSynth>() != &sound.state()) {
			found.push_back(index);
		}
	}
	return found;
}

spec::SongFixture full_kit() {
	spec::SongFixture f = spec::make_kit_song();
	for (int32_t d = 0; d < kKitDrums; ++d) {
		spec::add_drum<SoundDrum>(f);
	}
	return f;
}

uint32_t kit_id(spec::SongFixture& f) {
	return f.instrument->id().value_or(0);
}

} // namespace

// clang-format off
describe set_kit_setting("one setting across a kit's sound drums, as one Edit", ${
	it("writes voice priority and transpose on every sound drum, record, runtime and slot alike", _ {
		spec::SongFixture f = full_kit();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetKitSetting priority{kit_id(f), "voicePriority", Value::makeScalar("2"), {}};
		expect(deluge::edits::apply(ctx, priority)).to_equal(Error::NONE);
		expect(priority.drums_written()).to_equal(uint32_t(kKitDrums));
		expect(disagreeing(f, "voicePriority", "2")).to_equal(std::vector<int>{});
		deluge::edits::SetKitSetting transpose{kit_id(f), "transpose", Value::makeNumber(7), {}};
		expect(deluge::edits::apply(ctx, transpose)).to_equal(Error::NONE);
		expect(transpose.drums_written()).to_equal(uint32_t(kKitDrums));
		expect(disagreeing(f, "transpose", "7")).to_equal(std::vector<int>{});
	});

	it("writes only the drums its fan-out rule picks, and passes over a drum that refuses the value", _ {
		spec::SongFixture f = full_kit();
		auto* kit = static_cast<Kit*>(f.instrument);
		auto* mono = static_cast<SoundDrum*>(kit->drum_at(0));
		deluge::edits::settingFor(*mono, "polyphonic", Value::makeScalar("mono"));
		for (int32_t i = 1; Drum* drum = kit->drum_at(i); ++i) {
			deluge::edits::settingFor(*static_cast<SoundDrum*>(drum), "polyphonic", Value::makeScalar("poly"));
		}
		const int before = deluge::instruments::classic::voicing(mono->state()).max_voices;
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetKitSetting voices{kit_id(f), "maxVoices", Value::makeNumber(3), menu::fan_out::kPolyphonic};
		expect(deluge::edits::apply(ctx, voices)).to_equal(Error::NONE);
		expect(voices.drums_written()).to_equal(uint32_t(kKitDrums - 1));
		expect(static_cast<int>(deluge::instruments::classic::voicing(mono->state()).max_voices)).to_equal(before);
		// A saw drum does not take a sample's reverse: the rest of the kit does, and the Edit succeeds.
		deluge::edits::settingFor(*mono, "osc1/type", Value::makeScalar("saw"));
		for (int32_t i = 1; Drum* drum = kit->drum_at(i); ++i) {
			deluge::edits::settingFor(*static_cast<SoundDrum*>(drum), "osc1/type", Value::makeScalar("sample"));
		}
		deluge::edits::SetKitSetting reverse{kit_id(f), "osc1/reversed", Value::makeNumber(1), {}};
		expect(deluge::edits::apply(ctx, reverse)).to_equal(Error::NONE);
		to_be_at_least(expect(reverse.drums_written()), uint32_t(kKitDrums - 1));
	});

	it("refuses a kit the song does not hold, and a value no drum's row takes", _ {
		spec::SongFixture f = full_kit();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetKitSetting gone{9999, "voicePriority", Value::makeScalar("2"), {}};
		expect(deluge::edits::apply(ctx, gone)).not_().to_equal(Error::NONE);
		deluge::edits::SetKitSetting nonsense{kit_id(f), "voicePriority", Value::makeScalar("loud"), {}};
		expect(deluge::edits::apply(ctx, nonsense)).not_().to_equal(Error::NONE);
	});
});

DELUGE_SPEC(set_kit_setting_spec, set_kit_setting)
