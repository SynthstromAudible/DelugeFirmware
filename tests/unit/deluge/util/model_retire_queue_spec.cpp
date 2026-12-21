// The model's retire queue: a payload let go of while the render may read it waits until the render has begun two
// blocks since, threaded through the payload's own link so no retire allocates.
#include "project/model_memory.h"
#include "util/model_retire_queue.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cppspec.hpp"
import deluge.base.concurrency.snapshot_domain;

using deluge::base::concurrency::SnapshotDomain;
using deluge::project::RetireLink;
using deluge::util::ModelRetireQueue;

namespace {

/// A payload that notes its destroy, and may let go of another payload as it goes (a nested Shared).
struct Payload : RetireLink {
	int id{0};
	std::vector<int>* destroyed{nullptr};
	ModelRetireQueue* queue{nullptr};
	Payload* drops{nullptr};

	static void free_payload(RetireLink* link) noexcept {
		auto* payload = static_cast<Payload*>(link);
		payload->destroyed->push_back(payload->id);
		if (payload->drops != nullptr) {
			payload->queue->retire(payload->drops);
		}
	}
};

void make(Payload& payload, int id, std::vector<int>& destroyed, ModelRetireQueue& queue) {
	payload.destroy = &Payload::free_payload;
	payload.id = id;
	payload.destroyed = &destroyed;
	payload.queue = &queue;
}

} // namespace

// clang-format off
describe model_retire_queue("the model's retire queue", ${
	it("destroys a payload at once before the render has run", _ {
		SnapshotDomain domain;
		ModelRetireQueue queue{domain};
		std::vector<int> destroyed;
		Payload a;
		make(a, 1, destroyed, queue);
		queue.retire(&a);
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(queue.size()).to_equal(std::size_t{0});
	});

	it("destroys a payload only once the render has begun two blocks since", _ {
		SnapshotDomain domain;
		domain.advance_epoch();
		ModelRetireQueue queue{domain};
		std::vector<int> destroyed;
		Payload a;
		make(a, 1, destroyed, queue);
		queue.retire(&a);
		queue.reclaim();
		expect(destroyed).to_equal(std::vector<int>{});
		domain.advance_epoch();
		queue.reclaim();
		expect(destroyed).to_equal(std::vector<int>{});
		domain.advance_epoch();
		queue.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(queue.size()).to_equal(std::size_t{0});
	});

	it("holds a burst of any size and frees it in the order it came", _ {
		SnapshotDomain domain;
		domain.advance_epoch();
		ModelRetireQueue queue{domain};
		std::vector<int> destroyed;
		std::vector<Payload> burst(10'000);
		for (int i = 0; i < 10'000; ++i) {
			make(burst[i], i, destroyed, queue);
			queue.retire(&burst[i]);
		}
		expect(queue.size()).to_equal(std::size_t{10'000});
		expect(queue.most_pending()).to_equal(std::size_t{10'000});
		domain.advance_epoch();
		domain.advance_epoch();
		queue.reclaim();
		expect(destroyed.size()).to_equal(std::size_t{10'000});
		expect(destroyed.front()).to_equal(0);
		expect(destroyed.back()).to_equal(9'999);
		expect(queue.size()).to_equal(std::size_t{0});
	});

	it("keeps a payload a destroy lets go of until the render has moved past it too", _ {
		SnapshotDomain domain;
		domain.advance_epoch();
		ModelRetireQueue queue{domain};
		std::vector<int> destroyed;
		Payload outer;
		Payload inner;
		make(outer, 1, destroyed, queue);
		make(inner, 2, destroyed, queue);
		outer.drops = &inner;
		queue.retire(&outer);
		domain.advance_epoch();
		domain.advance_epoch();
		queue.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1});
		expect(queue.size()).to_equal(std::size_t{1});
		domain.advance_epoch();
		domain.advance_epoch();
		queue.reclaim();
		expect(destroyed).to_equal(std::vector<int>{1, 2});
	});

	it("holds a payload by a link of two pointers and a 32-bit stamp", _ {
		expect(sizeof(RetireLink)).to_equal(sizeof(void*) == 4 ? std::size_t{12} : std::size_t{24});
		expect(alignof(RetireLink)).to_equal(alignof(void*));
	});

	it("counts two blocks across the stamp's wrap", _ {
		constexpr std::uint64_t kWrap = std::uint64_t{1} << 32;
		expect(ModelRetireQueue::two_blocks_since(0xFFFF'FFFFU, kWrap)).to_equal(false);
		expect(ModelRetireQueue::two_blocks_since(0xFFFF'FFFFU, kWrap + 1)).to_equal(true);
		expect(ModelRetireQueue::two_blocks_since(0U, kWrap + 1)).to_equal(false);
		expect(ModelRetireQueue::two_blocks_since(0U, kWrap + 2)).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(model_retire_queue)
