#include "definitions_cxx.hpp" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "gui/support/fake_legacy_ui.h"
#include "hid/button.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "support/shell_host_ui_rig.h"

#include "ui/shell/profile.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/profiles/deluge.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/router.h" // IWYU pragma: keep — host: no previous prototype for function 'shell_host_ui_encoders_spec' [-Werror,-Wmissing-prototypes]
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace shell_host_ui_rig;

// clang-format off
describe shell_host_ui_encoders("gui::ui::ShellHostUI: encoders, and the input hooks it leaves to legacy", $ {

	// ---- input: encoders -----------------------------------------------------------------------

	it("times encoder acceleration on the scheduler's clock, as legacy does, apart from the UI clock", _ {
		Rig r;
		expect(r.open()).to_be_true();
		AudioEngine::audioSampleTimer = 100 * 44;
		fakelegacyui::system_time_s = 1.5;
		(void)r.guest.timerCallback();
		expect(r.guest.shell().lowering().acceleration_clock_ms()).to_equal(uint32_t(1500));
		expect(r.guest.shell().lowering().snapshot().acceleration_clock_ms).to_equal(uint32_t(1500));
		expect(r.guest.shell().lowering().snapshot().now_ms).to_equal(uint32_t(100));
	});

	it("runs on legacy's UI clock, not the scheduler's: the audio-sample counter at 44 a millisecond", _ {
		Rig r;
		expect(r.open()).to_be_true();
		AudioEngine::audioSampleTimer = 4400;
		fakelegacyui::system_time_s = 7.0; // the scheduler's clock, which nowMs() does not read
		expect(r.runtime.nowMs()).to_equal(uint32_t(100));
		fakelegacyui::system_time_s = 9.0;
		expect(r.runtime.nowMs()).to_equal(uint32_t(100));
		AudioEngine::audioSampleTimer = 4400 + 43;
		expect(r.runtime.nowMs()).to_equal(uint32_t(100));
		AudioEngine::audioSampleTimer = 4400 + 44;
		expect(r.runtime.nowMs()).to_equal(uint32_t(101));
	});

	// ---- input: the hooks deliberately NOT wired ------------------------------------------------

});
// clang-format on

DELUGE_SPEC(shell_host_ui_encoders_spec, shell_host_ui_encoders)
