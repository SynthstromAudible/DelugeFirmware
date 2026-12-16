#include "argparse.hpp"
#include "effects/words.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "serialization/firmware_version.h"
#include "serialization/parse_xml.h"

#include <cstdlib>

#include <cppspec.hpp>

using namespace deluge::instruments::classic;
using deluge::effects::HpfMode;
using deluge::effects::LpfMode;

namespace {

/// A sound read from @p xml (its `sound` element) and settled as @p firmware wrote it.
SoundState settled(const char* xml, const char* firmware) {
	const auto root = deluge::serialization::parseXml(xml);
	SoundState state;
	(void)decode(*root->find("sound"), state, {.input_tick_magnitude = 1});
	settle_as_written(state, FirmwareVersion::parse(firmware));
	return state;
}

constexpr const char* kFm = R"(<sound mode="fm" lpfMode="24dB" hpfMode="HPLadder"/>)";
constexpr const char* kSubtractive = R"(<sound mode="subtractive" lpfMode="24dB" hpfMode="HPLadder"/>)";

} // namespace

// clang-format off
describe settled_as_written("a sound read as the firmware that wrote it played it", ${
	it("turns off an FM sound's filters before community 1.2, which rendered none", _ {
		const SoundState fm = settled(kFm, "c1.1.0");
		expect(sound_effects(fm).filter.lpf_mode).to_equal(LpfMode::Off);
		expect(sound_effects(fm).filter.hpf_mode).to_equal(HpfMode::Off);
		expect(sound_effects(settled(kFm, "4.1.4")).filter.lpf_mode).to_equal(LpfMode::Off);
	});

	it("keeps an FM sound's filters from community 1.2 on", _ {
		const SoundState fm = settled(kFm, "c1.2.0");
		expect(sound_effects(fm).filter.lpf_mode).to_equal(LpfMode::Transistor24dB);
		expect(sound_effects(fm).filter.hpf_mode).to_equal(HpfMode::HpLadder);
	});

	it("keeps any other sound's filters, however old its file", _ {
		expect(sound_effects(settled(kSubtractive, "c1.1.0")).filter.lpf_mode).to_equal(LpfMode::Transistor24dB);
	});
});
// clang-format on

int settle_as_written_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(settled_as_written).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
