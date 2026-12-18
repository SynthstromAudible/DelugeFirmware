#include "ui/scenes/services/row_blink.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::services::RowBlink;

// clang-format off
describe row_blink_service("services::RowBlink", $ {
	it("is off and has no next flip until it starts", _ {
		RowBlink b{180};
		expect(b.blinking()).to_be_false();
		expect(b.on()).to_be_false();
		expect(b.next(1000)).to_equal(std::optional<uint32_t>{});
		expect(b.tick(5000)).to_be_false();
	});

	it("starts on, and flips only once a period has passed", _ {
		RowBlink b{180};
		b.start(1000);
		expect(b.on()).to_be_true();
		expect(b.tick(1179)).to_be_false();
		expect(b.on()).to_be_true();
		expect(b.tick(1180)).to_be_true();
		expect(b.on()).to_be_false();
	});

	it("counts down to the next flip, timed from the last flip seen", _ {
		RowBlink b{180};
		b.start(1000);
		expect(b.next(1000)).to_equal(std::optional<uint32_t>{180});
		expect(b.next(1100)).to_equal(std::optional<uint32_t>{80});
		expect(b.next(1250)).to_equal(std::optional<uint32_t>{0});
		expect(b.tick(1250)).to_be_true();
		expect(b.next(1250)).to_equal(std::optional<uint32_t>{180});
		expect(b.tick(1429)).to_be_false();
		expect(b.tick(1430)).to_be_true();
		expect(b.on()).to_be_true();
	});

	it("starts again on, wherever it was", _ {
		RowBlink b{110};
		b.start(0);
		expect(b.tick(110)).to_be_true();
		expect(b.on()).to_be_false();
		b.start(150);
		expect(b.on()).to_be_true();
		expect(b.next(150)).to_equal(std::optional<uint32_t>{110});
	});

	it("stops off, with no next flip", _ {
		RowBlink b{180};
		b.start(1000);
		b.stop();
		expect(b.blinking()).to_be_false();
		expect(b.on()).to_be_false();
		expect(b.next(1000)).to_equal(std::optional<uint32_t>{});
		expect(b.tick(2000)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(row_blink_spec, row_blink_service)
