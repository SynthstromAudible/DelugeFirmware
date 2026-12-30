#pragma once

#include "project/edit_guard.h"

// The model's host hooks for spec binaries: model memory from the ordinary heap, and a recording edit guard, so a spec
// can check that every structural edit was bracketed and every allocation returned.

namespace deluge::project::test {

struct HookCounts {
	int allocations{0};
	int frees{0};
	int enters{0};
	int exits{0};
	int depth{0};
	ModelEdit last_kind{ModelEdit::Nodes}; ///< the kind the newest guard passed to deluge_model_edit_enter
	int edits{0};
	int unguarded_edits{0};
	int lone_node_edits{0};           ///< node-vector ops made with no compound edit's guard around their own
	int store_edits{0};               ///< ModelEdit::ParamStore edits
	int record_edits{0};              ///< ModelEdit::Records edits
	int kernels{0};                   ///< ModelEdit::NodeKernel edits
	int retires{0};                   ///< payloads handed to deluge_model_retire (freed at once unless held)
	bool hold_retires{false};         ///< deluge_model_retire holds payloads by their links until free_held()
	bool fail_next_allocation{false}; ///< the next deluge_model_alloc reports exhausted memory
	int unguarded_allocations{0};     ///< allocations made outside every guard, where the render could run
	/// Runs once, at the next allocation made outside every guard, as a render block could preempt there; cleared
	/// before it runs.
	void (*preempt)(void* arg){nullptr};
	void* preempt_arg{nullptr};
};

extern HookCounts counts;

/// @brief Free every payload deluge_model_retire held while `hold_retires` was set.
void free_held();

} // namespace deluge::project::test
