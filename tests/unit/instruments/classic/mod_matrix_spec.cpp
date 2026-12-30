#include "instruments/classic/cable_records.h"
#include "instruments/classic/mod_matrix.h"
#include "support/printers/cable_target_printer.h"

#include <cstdint>

#include <cppspec.hpp>

import deluge.instruments.classic.patch;

using namespace deluge::instruments::classic;

namespace {
constexpr CableTarget kCutoff = CableTarget::param(24);
constexpr CableTarget kPitch = CableTarget::param(25);

CableRecords two_cables() {
	CableRecords r;
	r.append({PatchSource::Envelope0, kCutoff, CablePolarity::Bipolar});
	r.append({PatchSource::Velocity, kPitch, CablePolarity::Unipolar});
	return r;
}
} // namespace

// clang-format off
describe mod_matrix("the Deluge instrument's cable-editing extension", ${
	it("adds a cable once, and never one with no target", _ {
		const CableRecords r = two_cables();
		const auto add = begin_add(r, {PatchSource::Random, kCutoff, CablePolarity::Bipolar});
		expect(add.has_value()).to_equal(true);
		expect(add->cable().source).to_equal(PatchSource::Random);
		expect(add->records_before == r).to_equal(true);
		expect(begin_add(r, {PatchSource::Envelope0, kCutoff, CablePolarity::Unipolar}).has_value()).to_equal(false);
		expect(begin_add(r, {PatchSource::Random, CableTarget{}, CablePolarity::Bipolar}).has_value()).to_equal(false);
	});

	it("refuses an add when the cables are full", _ {
		CableRecords r;
		for (uint8_t p = 0; p < deluge::instruments::classic::patch::kMaxCables; ++p) {
			r.append({PatchSource::X, CableTarget::param(p), CablePolarity::Bipolar});
		}
		expect(begin_add(r, {PatchSource::Y, kCutoff, CablePolarity::Bipolar}).has_value()).to_equal(false);
	});

	it("records the cable an edit changes, before and after", _ {
		const CableRecords r = two_cables();
		const auto polarity = begin_set_polarity(r, 1, CablePolarity::Bipolar);
		expect(polarity->before.polarity).to_equal(CablePolarity::Unipolar);
		expect(polarity->after.polarity).to_equal(CablePolarity::Bipolar);
		const auto reroute = begin_reroute(r, 0, kPitch);
		expect(reroute->after.target).to_equal(kPitch);
		expect(reroute->after.source).to_equal(PatchSource::Envelope0);
		expect(begin_reroute(r, 1, kPitch).has_value()).to_equal(false);
		expect(begin_set_polarity(r, 1, CablePolarity::Unipolar).has_value()).to_equal(false);
		expect(begin_reroute(r, 0, kCutoff).has_value()).to_equal(false);
		expect(begin_remove(r, 2).has_value()).to_equal(false);
		expect(begin_remove(r, 1)->cable().source).to_equal(PatchSource::Velocity);
	});

	it("knows which side of an edit has its cable", _ {
		const CableRecords r = two_cables();
		const auto add = begin_add(r, {PatchSource::Random, kCutoff, CablePolarity::Bipolar});
		expect(add->present_at(CableSide::Before)).to_equal(false);
		expect(add->present_at(CableSide::After)).to_equal(true);
		const auto remove = begin_remove(r, 0);
		expect(remove->present_at(CableSide::Before)).to_equal(true);
		expect(remove->present_at(CableSide::After)).to_equal(false);
		expect(begin_set_polarity(r, 0, CablePolarity::Unipolar)->present_at(CableSide::After)).to_equal(true);
	});

	it("creates a cable for a depth write only when it is missing", _ {
		const CableRecords r = two_cables();
		expect(needs_cable(r, PatchSource::Random, kCutoff)).to_equal(true);
		expect(needs_cable(r, PatchSource::Envelope0, kCutoff)).to_equal(false);
		expect(needs_cable(r, PatchSource::Random, CableTarget{})).to_equal(false);
	});

	it("deletes a cable at zero only on an active clip", _ {
		expect(settles(false, true)).to_equal(true);
		expect(settles(true, true)).to_equal(false);
		expect(settles(false, false)).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(mod_matrix)
