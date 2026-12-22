// deluge.base.concurrency.snapshot_domain: the render's block epoch.
#include <cppspec.hpp>

import std;
import deluge.base.concurrency.snapshot_domain;

// clang-format off
describe snapshot_domain("deluge.base.concurrency.SnapshotDomain", ${
	it("starts at epoch 0, before the render has run", _ {
		const deluge::base::concurrency::SnapshotDomain domain;
		expect(domain.audio_epoch()).to_equal(std::uint64_t{0});
	});

	it("advances one epoch per render block", _ {
		deluge::base::concurrency::SnapshotDomain domain;
		domain.advance_epoch();
		domain.advance_epoch();
		expect(domain.audio_epoch()).to_equal(std::uint64_t{2});
	});
});
// clang-format on

CPPSPEC_SPEC(snapshot_domain)
