// deluge.base.concurrency.retire_list: deferred destruction against the render's block epoch.
#include <cppspec.hpp>

import std;
import deluge.base.concurrency.snapshot_domain;
import deluge.base.concurrency.retire_list;

using deluge::base::concurrency::RetireList;
using deluge::base::concurrency::SnapshotDomain;

namespace {

/// The values of the objects destroyed, in order.
std::vector<int> destroyed;
/// The list a destroy below calls back into.
RetireList* outer = nullptr;

void destroy_int(void* p) {
	destroyed.push_back(*static_cast<int*>(p));
	delete static_cast<int*>(p);
}

} // namespace

// clang-format off
describe retire_list("deluge.base.concurrency.RetireList", ${
	before_each([] { destroyed.clear(); });

	it("destroys at once while the render has never run", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		list.retire(new int{1}, destroy_int);
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(list.size()).to_equal(std::size_t{0});
	});

	it("holds a retired object until two blocks have begun since", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		domain.advance_epoch();               // epoch 1: the render runs
		list.retire(new int{1}, destroy_int); // stamped 1
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{});
		domain.advance_epoch();               // 2
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{});
		domain.advance_epoch();               // 3 = 1 + 2
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1});
	});

	it("keeps an entry its predicate holds back, past its grace period", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		domain.advance_epoch();
		list.retire(new int{1}, destroy_int, 7);
		list.retire(new int{2}, destroy_int, 8);
		domain.advance_epoch();
		domain.advance_epoch();
		list.reclaim([](std::uint64_t tag) { return tag <= 7; });
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(list.size()).to_equal(std::size_t{1});
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1, 2});
	});

	it("takes a retire from a destroy running under reclaim", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		outer = &list;
		domain.advance_epoch();
		list.retire(new int{1}, [](void* p) {
			destroy_int(p);
			outer->retire(new int{2}, destroy_int); // stamped now, held
		});
		domain.advance_epoch();
		domain.advance_epoch();
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(list.size()).to_equal(std::size_t{1});
	});

	it("makes a reclaim from inside a destroy do nothing", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		outer = &list;
		domain.advance_epoch();
		list.retire(new int{1}, [](void* p) {
			destroy_int(p);
			outer->reclaim();
		});
		list.retire(new int{2}, destroy_int);
		domain.advance_epoch();
		domain.advance_epoch();
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1, 2});
	});

	it("retires into reserved room", _ {
		SnapshotDomain domain;
		RetireList list{domain};
		domain.advance_epoch();
		list.reserve(2);
		list.retire_reserved(new int{1}, destroy_int);
		list.retire_reserved(new int{2}, destroy_int);
		expect(list.size()).to_equal(std::size_t{2});
		domain.advance_epoch();
		domain.advance_epoch();
		list.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1, 2});
	});
});
// clang-format on

CPPSPEC_SPEC(retire_list)
