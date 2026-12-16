// project::OwnerKey: an owner of params, with the clip whose override it is, as an address names it without its
// param. The key the players' address index files each owner under.
#include "plugin/types/param.h"
#include "project/owner_key.h"

#include <cstdint>
#include <optional>
#include <set>
#include <vector>

#include "project/param_address.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::OwnerId;
using deluge::project::OwnerKey;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;

namespace {

ParamAddress at(OwnerId owner, ParamSpace space, uint32_t id, std::optional<uint32_t> clip = {}) {
	return ParamAddress{owner, space, deluge::plugin::ParamId{id}, clip};
}

/// A key as one comparable number: its owner's kind, its owner's id, then its clip (99: none).
int64_t code(const OwnerKey& key) {
	return (static_cast<int64_t>(key.owner.kind) * 10'000 + key.owner.id) * 100 + key.clip_id.value_or(99);
}

} // namespace

// clang-format off
describe owner_key_spec_body("an owner as an address names it", ${
	it("drops the address's param", _ {
		const OwnerKey volume = OwnerKey::of(at(OwnerId::instrument(3), ParamSpace::ENGINE, 7, 11));
		const OwnerKey pitch = OwnerKey::of(at(OwnerId::instrument(3), ParamSpace::EXPRESSION, 0, 11));
		expect(code(volume)).to_equal(code(pitch));
		expect(code(volume)).to_equal(code(OwnerKey{OwnerId::instrument(3), 11}));
	});

	it("keeps the clip whose override it is", _ {
		const OwnerKey shared = OwnerKey::of(at(OwnerId::drum(4), ParamSpace::ENGINE, 1));
		const OwnerKey inClip = OwnerKey::of(at(OwnerId::drum(4), ParamSpace::ENGINE, 1, 2));
		expect(shared.clip_id).to_equal(std::optional<uint32_t>{});
		expect(inClip.clip_id).to_equal(std::optional<uint32_t>{2});
	});

	it("orders by owner, then by clip (the shared owner first)", _ {
		const std::set<OwnerKey> keys{
		    OwnerKey{OwnerId::drum(1), 5},
		    OwnerKey{OwnerId::song(), {}},
		    OwnerKey{OwnerId::drum(1), {}},
		    OwnerKey{OwnerId::clip(9), {}},
		};
		std::vector<int64_t> order;
		for (const OwnerKey& key : keys) {
			order.push_back(code(key));
		}
		std::vector<int64_t> expected{code(OwnerKey{OwnerId::song(), {}}), code(OwnerKey{OwnerId::clip(9), {}}),
		                              code(OwnerKey{OwnerId::drum(1), {}}), code(OwnerKey{OwnerId::drum(1), 5})};
		expect(order).to_equal(expected);
	});
});
// clang-format on

DELUGE_SPEC(owner_key_spec, owner_key_spec_body)
