// The voice cull's walk over budget participants: the strictly highest rating wins (the first on a tie), a
// participant with no voice is passed over, voices are counted across all, and the pick is the one culled.

#include "plugin/clap/ext/budget.h"
#include "plugin/types/cull_kind.h"
#include "processing/engines/cull_participants.h"

#include <array>
#include <clap/plugin.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

#include "cppspec.hpp"

namespace {

using deluge::audio::CullParticipants;
using deluge::plugin::CullKind;
using deluge::plugin::clap::DelugeBudget;

/// A participant: a rating, a voice count and a cull log, behind a budget table.
struct Fake {
	std::optional<uint32_t> rating;
	uint32_t voices = 0;
	std::vector<uint8_t> culled;
	clap_plugin_t plugin{};
	Fake() { plugin.plugin_data = this; }
	static Fake& of(const clap_plugin_t* p) { return *static_cast<Fake*>(p->plugin_data); }
};

const DelugeBudget kTable{
    .marginal_cost = [](const clap_plugin_t* /*p*/) { return 0U; },
    .cull_rating =
        [](const clap_plugin_t* p, bool /*skip*/, uint32_t* out) {
	        const auto r = Fake::of(p).rating;
	        if (r) {
		        *out = *r;
	        }
	        return r.has_value();
        },
    .cull = [](const clap_plugin_t* p, uint8_t kind) { Fake::of(p).culled.push_back(kind); },
    .voice_count = [](const clap_plugin_t* p) { return Fake::of(p).voices; },
};

} // namespace

// clang-format off
describe cull_participants("the voice cull's participants", ${
	it("picks the strictly highest rating, the first on a tie", _ {
		std::array<Fake, 3> f;
		f[0].rating = 5;
		f[1].rating = 9;
		f[2].rating = 9;
		CullParticipants p;
		for (Fake& x : f) { expect(p.add(&x.plugin, &kTable)).to_equal(true); }
		expect(p.best(false).value_or(99)).to_equal(std::size_t{1});
	});

	it("passes over a participant with no voice, and names none when none has one", _ {
		std::array<Fake, 2> f;
		f[1].rating = 3;
		CullParticipants p;
		std::ignore = p.add(&f[0].plugin, &kTable);
		std::ignore = p.add(&f[1].plugin, &kTable);
		expect(p.best(true).value_or(99)).to_equal(std::size_t{1});
		f[1].rating.reset();
		expect(p.best(true).has_value()).to_equal(false);
	});

	it("counts every participant's voices", _ {
		std::array<Fake, 2> f;
		f[0].voices = 2;
		f[1].voices = 5;
		CullParticipants p;
		std::ignore = p.add(&f[0].plugin, &kTable);
		std::ignore = p.add(&f[1].plugin, &kTable);
		expect(p.voices()).to_equal(7U);
	});

	it("forgets a removed participant", _ {
		std::array<Fake, 2> f;
		f[0].rating = 9;
		f[1].rating = 1;
		CullParticipants p;
		std::ignore = p.add(&f[0].plugin, &kTable);
		std::ignore = p.add(&f[1].plugin, &kTable);
		p.remove(&f[0].plugin);
		expect(p.size()).to_equal(std::size_t{1});
		expect(p.best(false).value_or(99)).to_equal(std::size_t{0});
	});

	it("culls the one it picked, by the kind asked", _ {
		std::array<Fake, 2> f;
		f[0].rating = 1;
		f[1].rating = 2;
		CullParticipants p;
		std::ignore = p.add(&f[0].plugin, &kTable);
		std::ignore = p.add(&f[1].plugin, &kTable);
		p.cull(*p.best(false), CullKind::SpeedUp);
		expect(f[0].culled.size()).to_equal(std::size_t{0});
		expect(f[1].culled.size()).to_equal(std::size_t{1});
		expect(f[1].culled[0]).to_equal(static_cast<uint8_t>(CullKind::SpeedUp));
	});
});
// clang-format on

CPPSPEC_SPEC(cull_participants)
