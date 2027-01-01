#include "model_hooks_for_tests.h"

#include "project/edit_guard.h"
#include "project/model_memory.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

namespace deluge::project {

namespace test {
HookCounts counts{};
} // namespace test

[[noreturn]] void model_out_of_memory() {
	throw std::bad_alloc{};
}

} // namespace deluge::project

using deluge::project::test::counts;

extern "C" void* deluge_model_alloc(std::size_t bytes, std::size_t alignment) noexcept {
	if (counts.fail_next_allocation) {
		counts.fail_next_allocation = false;
		return nullptr;
	}
	counts.allocations++;
	if (counts.depth == 0) {
		counts.unguarded_allocations++;
		if (counts.preempt != nullptr) {
			void (*preempt)(void*) = std::exchange(counts.preempt, nullptr);
			preempt(counts.preempt_arg);
		}
	}
	return ::operator new(bytes, std::align_val_t{alignment}, std::nothrow);
}

extern "C" void deluge_model_free(void* p, std::size_t alignment) noexcept {
	counts.frees++;
	::operator delete(p, std::align_val_t{alignment});
}

namespace {
deluge::project::RetireLink* g_held = nullptr;
}

extern "C" void deluge_model_retire(deluge::project::RetireLink* link) noexcept {
	counts.retires++;
	if (counts.hold_retires) {
		link->next = g_held;
		g_held = link;
		return;
	}
	link->destroy(link);
}

void deluge::project::test::free_held() {
	while (g_held != nullptr) {
		deluge::project::RetireLink* link = std::exchange(g_held, g_held->next);
		link->destroy(link);
	}
}

#ifdef DELUGE_HOST
extern "C" bool deluge_model_edit_enter(uint8_t kind, const char* /*file*/, uint32_t /*line*/) noexcept {
#else
extern "C" bool deluge_model_edit_enter(uint8_t kind) noexcept {
#endif
	counts.last_kind = static_cast<deluge::project::ModelEdit>(kind);
	counts.enters++;
	counts.depth++;
	return true;
}

extern "C" void deluge_model_edit_exit(bool entered) noexcept {
	if (entered) {
		counts.exits++;
		counts.depth--;
	}
}

extern "C" int32_t deluge_model_edit_depth() noexcept {
	return counts.depth;
}

extern "C" void deluge_model_row_list_reached(bool /*walked*/) noexcept {
}

extern "C" bool deluge_model_row_lists_walked() noexcept {
	return false;
}

extern "C" void deluge_model_note_structural_edit(uint8_t kind) noexcept {
	counts.edits++;
	if (counts.depth == 0) {
		counts.unguarded_edits++;
	}
	switch (static_cast<deluge::project::ModelEdit>(kind)) {
	case deluge::project::ModelEdit::Nodes:
	case deluge::project::ModelEdit::LaneNodes:
	case deluge::project::ModelEdit::NodesAtIndex:
	case deluge::project::ModelEdit::RowRecord:
	case deluge::project::ModelEdit::Settings:
	case deluge::project::ModelEdit::ClipRecord:
		// The op's own guard is one level; a compound edit around it is a second.
		if (counts.depth < 2) {
			counts.lone_node_edits++;
		}
		break;
	case deluge::project::ModelEdit::ParamStore:
		counts.store_edits++;
		break;
	case deluge::project::ModelEdit::NodeKernel:
		counts.kernels++;
		break;
	case deluge::project::ModelEdit::Records:
		counts.record_edits++;
		break;
	case deluge::project::ModelEdit::RowList:
	case deluge::project::ModelEdit::RowListUnwalked:
		break;
	}
}
