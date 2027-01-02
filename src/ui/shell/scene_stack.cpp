module deluge.ui.shell.scene_stack;
import std.compat;
import deluge.ui.widgets.grid.effects;
import deluge.ui.shell.scene;

namespace deluge::ui::shell {

void SceneStack::resume_new_input_top(Scene* before) {
	Scene* const after = &input_top();
	if (after == before || after == &null_) {
		// Same scene on both sides of the mutation: nothing changed hands, so there is no
		// transition to announce; see the contract table in `scene_stack.cppm`. `null_` is excluded because an empty
		// stack, or one left holding nothing but `input_transparent()` layers, has no input top to resume: the
		// `NullScene` is what `input_top()` reports for "nobody", not a scene that took over.
		return;
	}
	after->on_resume();
}

void SceneStack::save_slot(Scene& scene) {
	const size_t k = static_cast<size_t>(scene.kind());
	if (k >= kMaxSceneKinds) {
		// A scene whose kind is outside the slot array cannot be cached. Registering one is a
		// programming error, but dropping the save is better than writing off the end.
		return;
	}
	scene.save_state(state_slots_[k]);
	slot_valid_[k] = true;
}

namespace {
/// @brief Whether @p scene is on the popup layer: a scene the notices show, or one in the popup slot.
[[nodiscard]] bool on_popup_layer(const Scene& scene) {
	return is_notice_scene(scene.kind()) || scene.in_popup_slot();
}
} // namespace

namespace {
/// @brief Calls the stack's observer as an operation ends, by whichever of its returns.
struct NotifyOnExit {
	void (*observer)();
	~NotifyOnExit() {
		if (observer != nullptr) {
			observer();
		}
	}
};
} // namespace

bool SceneStack::push(SceneId id) {
	const NotifyOnExit notify{observer_};
	Scene* scene = reg_.find(id.kind);
	if (scene == nullptr || n_ == kStackDepth) {
		// Nothing was touched, so nothing changed. Flagging this would make a caller that retries a
		// refused push every tick -- `Screensaver::tick` against an unregistered `SceneKind::
		// Screensaver` is exactly that case -- re-query the greyout and invalidate every gate on every
		// one of those ticks, which is a repaint storm rather than the "one redundant re-query"
		// `changed_since_last_query` budgets for.
		return false;
	}
	changed_ = true;
	// The popup layer stays above every other scene, as `main`'s popup is drawn over whatever UI opens beneath it: a
	// scene not on it goes in beneath it.
	size_t at = n_;
	if (!on_popup_layer(*scene)) {
		while (at > 0 && on_popup_layer(*stack_[at - 1])) {
			at--;
		}
	}
	if (at == 0) {
		++root_generation_;
	}
	for (size_t j = n_; j > at; j--) {
		stack_[j] = stack_[j - 1];
		ids_[j] = ids_[j - 1];
	}
	// Installed before `on_enter` runs, so a scene can see itself as the input top from inside it.
	stack_[at] = scene;
	ids_[at] = id;
	n_++;
	if (!scene->on_enter(id)) {
		// Snapshotted with the refused scene still installed, because that is what it held while
		// `on_enter` ran. `openUI`'s rollback resumes `getCurrentUI()` (`origin/main:src/deluge/gui/ui/ui.h`)
		// unconditionally (`origin/main:src/deluge/gui/ui/ui.cpp`) and is right to for legacy, where every UI on
		// `uiNavigationHierarchy` takes input; here a refused `input_transparent()` push covered
		// nobody, so it hands nothing back.
		Scene* const before = &input_top();
		for (size_t j = at; j + 1 < n_; j++) {
			stack_[j] = stack_[j + 1];
			ids_[j] = ids_[j + 1];
		}
		n_--;
		stack_[n_] = nullptr;
		ids_[n_] = SceneId{};
		resume_new_input_top(before);
		// `changed_` deliberately stays set here, unlike the refusal above: `on_enter` and
		// `on_resume` both ran, so a scene may have moved its greyout mask even though the stack
		// composition ended up where it started.
		return false;
	}
	return true;
}

void SceneStack::pop(SceneKind to) {
	const NotifyOnExit notify{observer_};
	if (n_ == 0) {
		return; // nothing popped, so nothing changed -- see `push`'s note on the refusal path
	}

	// `target` is the lowest index that gets popped: the top for the default, otherwise the
	// topmost scene of the requested kind.
	size_t target = n_ - 1;
	if (to != SceneKind::Null) {
		size_t i = n_;
		while (i > 0 && stack_[i - 1]->kind() != to) {
			i--;
		}
		if (i == 0) {
			return; // no scene of that kind is on the stack; pop nothing, and flag nothing
		}
		target = i - 1;
	}

	changed_ = true;
	if (target == 0) {
		++root_generation_;
	}
	Scene* const before = &input_top();
	while (n_ > target) {
		n_--;
		Scene* scene = stack_[n_];
		stack_[n_] = nullptr;
		ids_[n_] = SceneId{};
		scene->on_exit();
	}
	// The *input* top, not `stack_[n_ - 1]`: popping the top of `[A, screensaver, B]` leaves the
	// screensaver as the raw top and `A` as the scene that actually takes input again, so `A` is the one that resumes.
	resume_new_input_top(before);
}

bool SceneStack::remove(SceneKind kind) {
	const NotifyOnExit notify{observer_};
	// Find the topmost scene of `kind`, searching downward from the top -- same search `pop(kind)`
	// does, but here it names the one scene to excise rather than a floor to pop down to.
	size_t i = n_;
	while (i > 0 && stack_[i - 1]->kind() != kind) {
		i--;
	}
	if (i == 0) {
		return false; // no scene of that kind is on the stack; remove nothing, flag nothing
	}
	const size_t idx = i - 1;

	changed_ = true;
	if (idx == 0) {
		++root_generation_;
	}
	Scene* const before = &input_top();
	Scene* scene = stack_[idx];
	save_slot(*scene);
	scene->on_exit();

	// Close the gap: everything above `idx` shifts down one slot. Everything below `idx` is never
	// touched -- no `on_exit`/`on_enter`/`on_resume` runs on it, exactly as the doc promises.
	for (size_t j = idx; j + 1 < n_; j++) {
		stack_[j] = stack_[j + 1];
		ids_[j] = ids_[j + 1];
	}
	n_--;
	stack_[n_] = nullptr;
	ids_[n_] = SceneId{};

	// Whether the *input* top changed hands, which is not the same question as "was the removed
	// scene the raw top". Both directions matter:
	//
	//   * Removing an `input_transparent()` layer -- the case this method exists for -- changes
	//     nothing, even though the layer was the raw top. `Notices::tick` retiring an 800 ms popup
	//     must not fire `on_resume` on the scene beneath: `SlicerScene::on_resume` is
	//     `Slicer::focusRegained` (`origin/main:src/deluge/gui/ui/slicer.cpp`), which clears the slice table.
	//   * Removing the top of `[A, screensaver, B]` hands the input top to `A`, not to the screensaver, so
	//     notifying `stack_[n_ - 1]` would notify the one scene that had not changed state.
	resume_new_input_top(before);
	return true;
}

bool SceneStack::replace_root(SceneId id) {
	const NotifyOnExit notify{observer_};
	if (reg_.find(id.kind) == nullptr) {
		// Nothing to replace the stack with, so leave it standing rather than emptying it into a
		// state the caller did not ask for -- and, nothing having moved, flag nothing.
		return false;
	}
	changed_ = true;

	// Top first, so a scene saves before anything beneath it does -- the order `reset()` exits in. The popup layer --
	// the notices' scenes and the slot's knob popup -- stays, in order, to go back over the new root.
	std::array<Scene*, kStackDepth> kept{};
	std::array<SceneId, kStackDepth> kept_ids{};
	size_t n_kept = 0;
	for (size_t i = n_; i > 0; i--) {
		Scene* scene = stack_[i - 1];
		const SceneId scene_id = ids_[i - 1];
		// Off the stack before its exit, as `pop` takes it: what the exit asks of the stack sees only what stays.
		n_ = i - 1;
		stack_[i - 1] = nullptr;
		ids_[i - 1] = SceneId{};
		if (on_popup_layer(*scene)) {
			kept[n_kept] = scene;
			kept_ids[n_kept] = scene_id;
			++n_kept;
			continue;
		}
		save_slot(*scene);
		scene->on_exit();
	}
	n_ = 0;

	if (!push(id)) {
		for (size_t i = 0; i < n_kept; ++i) {
			kept[i]->on_exit();
		}
		return false; // `on_enter` refused; the stack stays empty and `top()` is the NullScene
	}
	const size_t k = static_cast<size_t>(id.kind);
	if (k < kMaxSceneKinds && slot_valid_[k]) {
		// After `on_enter`, so a scene's saved state wins over whatever the entry argument set up.
		stack_[n_ - 1]->restore_state(state_slots_[k]);
	}
	for (size_t i = n_kept; i > 0; i--) {
		stack_[n_] = kept[i - 1];
		ids_[n_] = kept_ids[i - 1];
		++n_;
	}
	return true;
}

bool SceneStack::insert_root(SceneId id) {
	const NotifyOnExit notify{observer_};
	Scene* scene = reg_.find(id.kind);
	const bool replacing = n_ > 0 && stack_[0]->is_root();
	if (scene == nullptr || (!replacing && n_ == kStackDepth)) {
		return false; // untouched stack, unflagged -- see `push`'s note on the refusal path
	}
	if (n_ == 0) {
		if (!push(id)) {
			return false;
		}
	}
	else {
		// The new root enters before the old one leaves, so a refusal leaves everything standing.
		Scene* const old_root = replacing ? stack_[0] : nullptr;
		if (old_root == scene) {
			return true; // already the root: nothing leaves and nothing enters
		}
		if (!scene->on_enter(id)) {
			return false;
		}
		changed_ = true;
		++root_generation_;
		if (old_root != nullptr) {
			save_slot(*old_root);
			old_root->on_exit();
		}
		else {
			for (size_t j = n_; j > 0; j--) {
				stack_[j] = stack_[j - 1];
				ids_[j] = ids_[j - 1];
			}
			n_++;
		}
		stack_[0] = scene;
		ids_[0] = id;
	}
	const size_t k = static_cast<size_t>(id.kind);
	if (k < kMaxSceneKinds && slot_valid_[k]) {
		// After `on_enter`, as `replace_root` restores one.
		stack_[0]->restore_state(state_slots_[k]);
	}
	return true;
}

bool SceneStack::replace_top(SceneId id) {
	const NotifyOnExit notify{observer_};
	Scene* scene = reg_.find(id.kind);
	if (scene == nullptr) {
		return false; // untouched stack, unflagged -- see `push`'s note on the refusal path
	}
	if (n_ == 0) {
		return push(id); // which flags it, if it takes
	}
	// The popup layer stays above every other scene, as `push` keeps it: a scene not on it replaces the topmost scene
	// beneath it.
	size_t at = n_ - 1;
	if (!on_popup_layer(*scene)) {
		while (at > 0 && on_popup_layer(*stack_[at])) {
			at--;
		}
		if (on_popup_layer(*stack_[at])) {
			return push(id); // only the popup layer is stacked: nothing beneath it to replace
		}
	}
	changed_ = true;

	Scene* previous = stack_[at];
	const SceneId previous_id = ids_[at];
	const bool itself = previous == scene;
	if (!itself) {
		previous->on_exit();
	}
	stack_[at] = scene;
	ids_[at] = id;
	if (!(itself ? scene->on_reenter(id) : scene->on_enter(id))) {
		// Put the previous scene back and resume it -- **unconditionally**, which is the one arm
		// that does not wait for the input top to change hands.
		//
		// The rest of the class fires `on_resume` only when the input top actually changed hands,
		// because an unpaired edge cannot mean anything stronger. Here the edge *is* paired:
		// `previous->on_exit()` above really ran, so `on_resume` is that call's dual and not a
		// claim about the top at all. Suppressing it for an `input_transparent()` `previous` would
		// leave a scene that had been told it left the stack with no notice that it is back.
		// `changeUIAtLevel`'s own failure path does the same thing for the same reason
		// (`origin/main:src/deluge/gui/ui/ui.cpp`, `oldUI->focusRegained()` after restoring the hierarchy).
		stack_[at] = previous;
		ids_[at] = previous_id;
		previous->on_resume();
		return false;
	}
	return true;
}

void SceneStack::reset() {
	const NotifyOnExit notify{observer_};
	changed_ = true;
	if (n_ > 0) {
		++root_generation_;
	}
	while (n_ > 0) {
		n_--;
		Scene* scene = stack_[n_];
		stack_[n_] = nullptr;
		ids_[n_] = SceneId{};
		scene->on_exit();
	}
}

void SceneStack::pop_to_root() {
	const NotifyOnExit notify{observer_};
	if (n_ == 0 || !stack_[0]->is_root()) {
		reset();
		return;
	}
	if (n_ == 1) {
		return;
	}
	changed_ = true;
	Scene* const before = &input_top();
	while (n_ > 1) {
		n_--;
		Scene* scene = stack_[n_];
		stack_[n_] = nullptr;
		ids_[n_] = SceneId{};
		scene->on_exit();
	}
	resume_new_input_top(before);
}

bool SceneStack::has_input_scene_above_root() const {
	const size_t floor = (n_ > 0 && stack_[0]->is_root()) ? 1 : 0;
	for (size_t i = n_; i-- > floor;) {
		if (!stack_[i]->input_transparent()) {
			return true;
		}
	}
	return false;
}

Scene& SceneStack::top() {
	return n_ > 0 ? *stack_[n_ - 1] : null_;
}

Scene& SceneStack::input_top() {
	// The walk always terminates on a real scene in practice: the flag exists for a passive layer
	// drawn *above* a base -- a popup, a console line, the working animation -- and a base scene is
	// never input-transparent, so the `NullScene` below is reached only by an empty stack. A stack
	// of nothing but transparent scenes would degrade safely rather than misroute: nothing holds
	// `InputMask::all()`, so every widget-owned event stays unclaimed and reaches `handle()`.
	for (size_t i = n_; i-- > 0;) {
		if (!stack_[i]->input_transparent()) {
			return *stack_[i];
		}
	}
	return null_;
}

bool SceneStack::has_input_scene() const {
	for (size_t i = 0; i < n_; i++) {
		if (!stack_[i]->input_transparent()) {
			return true;
		}
	}
	return false;
}

widgets::grid::GreyoutMask SceneStack::topmost_greyout() const {
	for (size_t i = n_; i > 0; i--) {
		const widgets::grid::GreyoutMask m = stack_[i - 1]->greyout_mask();
		if (m.cols != 0 || m.rows != 0) {
			return m;
		}
	}
	return {};
}

Scene* SceneStack::root() {
	return n_ > 0 ? stack_[0] : nullptr;
}

bool SceneStack::changed_since_last_query() {
	const bool was = changed_;
	changed_ = false;
	return was;
}

} // namespace deluge::ui::shell
