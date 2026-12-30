#include "definitions_cxx.hpp" // IWYU pragma: keep — host: no previous prototype for function 'guest_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "support/fake_guest_ports.h"
#include "support/guest_rig.h"

#include "ui/shell/profile.h" // IWYU pragma: keep — host: no previous prototype for function 'guest_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/profiles/deluge.h" // IWYU pragma: keep — host: no previous prototype for function 'guest_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/router.h" // IWYU pragma: keep — host: no previous prototype for function 'guest_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace guest_rig;

// clang-format off
describe guest_encoders("deluge::app::Guest: encoders, and the input hooks it leaves to legacy", $ {

	// ---- input: encoders -----------------------------------------------------------------------

	it("times encoder acceleration on the scheduler's clock, as legacy does, apart from the UI clock", _ {
		Rig r;
		expect(r.open()).to_be_true();
		AudioEngine::audioSampleTimer = 100 * 44;
		fake_guest_ports::system_time_s = 1.5;
		r.guest.tick();
		expect(r.guest.shell().lowering().acceleration_clock_ms()).to_equal(uint32_t(1500));
		expect(r.guest.shell().lowering().snapshot().acceleration_clock_ms).to_equal(uint32_t(1500));
		expect(r.guest.shell().lowering().snapshot().now_ms).to_equal(uint32_t(100));
	});

	it("runs on legacy's UI clock, not the scheduler's: the audio-sample counter at 44 a millisecond", _ {
		Rig r;
		expect(r.open()).to_be_true();
		AudioEngine::audioSampleTimer = 4400;
		fake_guest_ports::system_time_s = 7.0; // the scheduler's clock, which nowMs() does not read
		expect(r.runtime.now_ms()).to_equal(uint32_t(100));
		fake_guest_ports::system_time_s = 9.0;
		expect(r.runtime.now_ms()).to_equal(uint32_t(100));
		AudioEngine::audioSampleTimer = 4400 + 43;
		expect(r.runtime.now_ms()).to_equal(uint32_t(100));
		AudioEngine::audioSampleTimer = 4400 + 44;
		expect(r.runtime.now_ms()).to_equal(uint32_t(101));
	});

	// ---- input: the hooks deliberately NOT wired ------------------------------------------------

});
// clang-format on

DELUGE_SPEC(guest_encoders_spec, guest_encoders)
