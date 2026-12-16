// project::OwnerKeyCell: the owner key the interaction tier writes and the render reads, whole or not at all.
#include "project/owner_key.h"
#include "project/owner_key_cell.h"

#include <optional>

#include "project/param_address.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::OwnerId;
using deluge::project::OwnerKey;
using deluge::project::OwnerKeyCell;

// clang-format off
describe owner_key_cell_spec_body("project::OwnerKeyCell", ${
	it("holds nothing until it is given a key", _ {
		const OwnerKeyCell cell;
		expect(cell.load().has_value()).to_equal(false);
	});

	it("gives back an owner's key with its clip", _ {
		OwnerKeyCell cell;
		const OwnerKey key{.owner = OwnerId::drum(41), .clip_id = 7};
		cell.store(key);
		expect(cell.load()).to_equal(std::optional<OwnerKey>{key});
	});

	it("gives back a key with no clip, and a note row's negative note", _ {
		OwnerKeyCell cell;
		const OwnerKey shared{.owner = OwnerId::instrument(3), .clip_id = std::nullopt};
		cell.store(shared);
		expect(cell.load()).to_equal(std::optional<OwnerKey>{shared});
		const OwnerKey row{.owner = OwnerId::note_row(9, -12), .clip_id = 9};
		cell.store(row);
		expect(cell.load()).to_equal(std::optional<OwnerKey>{row});
	});

	it("lets go of its key", _ {
		OwnerKeyCell cell;
		cell.store(OwnerKey{.owner = OwnerId::clip(5), .clip_id = 5});
		cell.store(std::nullopt);
		expect(cell.load().has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(owner_key_cell_spec, owner_key_cell_spec_body)
