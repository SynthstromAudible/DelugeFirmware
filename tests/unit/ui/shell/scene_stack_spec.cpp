#include "unit/ui/widgets/support/frames.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

#include "support/printers/scene_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.grid.effects;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;
using namespace deluge::ui::shell;

namespace {

/// The two application kinds the test scenes register under. `FirstApp` is where the scenes start
/// numbering, so a spec that borrowed a shell kind would collide with a real scene later.
constexpr SceneKind kA = SceneKind::FirstApp;
constexpr SceneKind kB = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 1);
/// A third opaque kind, so a spec that wants three distinct layers does not have to stack one kind
/// twice. The registry holds one `Scene` per kind, so `[kA, kB, kA]` is the *same object* at two
/// indices -- a configuration nothing in the shell builds and none of the lifecycle hooks is
/// coherent under (it takes `on_enter` twice with no `on_exit` between, and both indices share one
/// state slot).
constexpr SceneKind kC = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 2);
/// The passive layer: a stand-in for the three shipped `input_transparent()` overlays (popup,
/// console line, working animation), which is what makes a spec able to state the difference
/// between the raw top and the input top.
constexpr SceneKind kT = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 3);
/// A kind inside `kMaxSceneKinds` but past the end of the rig's registry span.
constexpr SceneKind kUnregistered = static_cast<SceneKind>(40);

/// @brief A scene that refuses `on_enter` for `arg == 99` and round-trips its `arg` through
///        `SceneState`, so a spec can watch both the rollback path and the state slots.
class SceneA final : public Scene {
public:
	SceneKind kind() const override { return kA; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

	bool on_enter(const SceneId& id) override {
		if (id.arg == 99) {
			return false;
		}
		arg = id.arg;
		enters++;
		return true;
	}
	void on_exit() override {
		exits++;
		if (seq != nullptr) {
			exit_at = (*seq)++;
		}
		if (watched != nullptr) {
			const std::span<Scene* const> stacked = watched->scenes();
			stacked_at_exit = static_cast<int>(stacked.size());
			stacked_self_at_exit = std::ranges::find(stacked, this) != stacked.end();
			saw_empty_slot = std::ranges::find(stacked, nullptr) != stacked.end();
		}
	}
	void on_resume() override { resumes++; }
	bool on_reenter(const SceneId& id) override {
		reenters++;
		return Scene::on_reenter(id);
	}
	bool is_root() const override { return root; }
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override { return greyout; }
	void save_state(SceneState& s) const override {
		std::memcpy(s.bytes, &arg, sizeof(arg));
		saves++;
	}
	void restore_state(const SceneState& s) override {
		std::memcpy(&restored, s.bytes, sizeof(restored));
		restores++;
	}

	int* seq = nullptr; ///< Shared exit-order clock, or null to not record order.
	int exit_at = -1;   ///< When this scene last exited, from `seq`.
	/// The stack whose scenes the exit reads, as a gesture read from an exit does, or null to read none.
	const SceneStack* watched = nullptr;
	int stacked_at_exit = -1;          ///< How many scenes `watched` held at the last exit.
	bool stacked_self_at_exit = false; ///< Whether this scene was among them.
	bool saw_empty_slot = false;       ///< Whether any was an empty slot.
	bool root = false;                 ///< What `is_root()` answers.
	uint16_t arg = 0;
	uint16_t restored = 0;
	deluge::ui::widgets::grid::GreyoutMask greyout{}; ///< What `greyout_mask()` answers.
	int enters = 0, exits = 0, resumes = 0, restores = 0, reenters = 0;
	mutable int saves = 0;
};

/// @brief A scene that only counts, for the lifecycle callbacks a spec asserts on from the other
///        side of a stack operation.
class SceneB final : public Scene {
public:
	SceneKind kind() const override { return kB; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

	void on_exit() override {
		exits++;
		if (seq != nullptr) {
			exit_at = (*seq)++;
		}
	}
	void on_resume() override { resumes++; }
	void save_state(SceneState&) const override { saves++; }
	void restore_state(const SceneState&) override { restores++; }
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override { return greyout; }

	deluge::ui::widgets::grid::GreyoutMask greyout{}; ///< What `greyout_mask()` answers.
	int* seq = nullptr;
	int exit_at = -1;
	int exits = 0, resumes = 0, restores = 0;
	mutable int saves = 0;
};

/// @brief A third counting scene, for a spec that needs three distinct opaque layers.
class SceneC final : public Scene {
public:
	SceneKind kind() const override { return kC; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

	void on_exit() override { exits++; }
	void on_resume() override { resumes++; }
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override { return greyout; }

	deluge::ui::widgets::grid::GreyoutMask greyout{}; ///< What `greyout_mask()` answers.
	int exits = 0, resumes = 0;
};

/// @brief An `input_transparent()` scene: drawn over whatever is beneath and never taking its
///        input, exactly as `PopupScene`, `ConsoleScene` and `WorkingScene` are.
///
/// It counts `on_resume` for the same reason the other two do -- a spec that asserts "nobody was
/// notified" has to be able to see this one not being notified either.
class SceneT final : public Scene {
public:
	SceneKind kind() const override { return kT; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
	bool input_transparent() const override { return true; }

	bool on_enter(const SceneId& id) override {
		if (id.arg == 99) {
			return false;
		}
		enters++;
		return true;
	}
	void on_exit() override { exits++; }
	void on_resume() override { resumes++; }

	int enters = 0, exits = 0, resumes = 0;
};

/// @brief The four scenes, a 20-entry registry table over them, and a stack bound to it.
///
/// 20 entries is `FirstApp + 4`: every shell kind is left unregistered (null), `kA` sits at 16,
/// `kB` at 17, `kC` at 18 and `kT` at 19, which still makes `kUnregistered` (40) an index past the
/// end of the span.
struct Rig {
	SceneA a;
	SceneB b;
	SceneC c;
	SceneT t;
	std::array<Scene*, 20> table{};
	SceneRegistry reg{};
	SceneStack st{reg};
	int seq = 0;

	Rig() {
		table[16] = &a;
		table[17] = &b;
		table[18] = &c;
		table[19] = &t;
		reg.by_kind = std::span<Scene* const>{table};
		a.seq = &seq;
		b.seq = &seq;
	}

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
};

/// @brief A stand-in for the notices' popup: on the popup layer, input-transparent, counting its exits and saves.
class SceneP final : public Scene {
public:
	SceneKind kind() const override { return SceneKind::Popup; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
	bool input_transparent() const override { return true; }
	void on_exit() override { exits++; }
	void save_state(SceneState&) const override { saves++; }

	int exits = 0;
	mutable int saves = 0;
};

/// @brief An application's scene in the popup slot (a knob value popup): on the popup layer without being a notice.
class SceneSlot final : public Scene {
public:
	SceneKind kind() const override { return static_cast<SceneKind>(18); }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
	bool input_transparent() const override { return true; }
	[[nodiscard]] bool in_popup_slot() const override { return true; }
	void on_exit() override { exits++; }

	int exits = 0;
};

/// @brief The `Rig`'s scenes `kA` and `kB` with a popup registered at `SceneKind::Popup`, and an application's
///        popup-slot scene at kind 18.
struct PopupRig {
	SceneA a;
	SceneB b;
	SceneP p;
	SceneSlot slot;
	std::array<Scene*, 20> table{};
	SceneRegistry reg{};
	SceneStack st{reg};

	PopupRig() {
		table[static_cast<size_t>(SceneKind::Popup)] = &p;
		table[16] = &a;
		table[17] = &b;
		table[18] = &slot;
		reg.by_kind = std::span<Scene* const>{table};
	}

	PopupRig(const PopupRig&) = delete;
	PopupRig& operator=(const PopupRig&) = delete;
};

} // namespace

// clang-format off
describe shell_scene_stack("shell::SceneStack", $ {
	it("push puts a scene beneath the popup layer at the top", _ {
		PopupRig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({SceneKind::Popup})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(3));
		expect(r.st.id_at(1)).to_equal(SceneId{kB});
		expect(r.st.top().kind()).to_equal(SceneKind::Popup);
		expect(&r.st.input_top()).to_equal(static_cast<Scene*>(&r.b));
	});

	it("replace_top swaps the scene beneath the popup layer, the popup staying on top, unexited", _ {
		PopupRig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({SceneKind::Popup})).to_be_true();
		expect(r.st.replace_top({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.id_at(0)).to_equal(SceneId{kB});
		expect(r.st.top().kind()).to_equal(SceneKind::Popup);
		expect(r.a.exits).to_equal(1);
		expect(r.p.exits).to_equal(0);
	});

	it("replace_root keeps the popup over the new root, neither saved nor exited", _ {
		PopupRig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({SceneKind::Popup})).to_be_true();
		expect(r.st.replace_root({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.id_at(0)).to_equal(SceneId{kB});
		expect(r.st.top().kind()).to_equal(SceneKind::Popup);
		expect(r.a.exits).to_equal(1);
		expect(r.p.exits).to_equal(0);
		expect(r.p.saves).to_equal(0);
	});

	it("replace_root takes each scene off the stack before its exit, so the exit reads only what stays", _ {
		PopupRig r;
		r.a.watched = &r.st;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({SceneKind::Popup})).to_be_true();
		expect(r.st.replace_root({kB})).to_be_true();
		expect(r.a.exits).to_equal(1);
		expect(r.a.stacked_at_exit).to_equal(0);
		expect(r.a.stacked_self_at_exit).to_be_false();
		expect(r.a.saw_empty_slot).to_be_false();
	});

	it("replace_root keeps an application's popup-slot scene over the new root too, unexited", _ {
		PopupRig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({static_cast<SceneKind>(18)})).to_be_true();
		expect(r.st.replace_root({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.id_at(0)).to_equal(SceneId{kB});
		expect(r.st.top().kind()).to_equal(static_cast<SceneKind>(18));
		expect(r.slot.exits).to_equal(0);
	});

	it("push, pop, on_resume, refusal rollback", _ {
		Rig r;
		expect(r.st.depth()).to_equal(size_t(0));
		expect(r.st.top().kind()).to_equal(SceneKind::Null);   // NullScene swallows input
		expect(r.st.root()).to_be_null();
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.top().kind()).to_equal(kB);
		expect(r.st.push({kA, 99})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.b.resumes).to_equal(1);                             // rolled back, previous top resumed
		expect(r.st.top().kind()).to_equal(kB);
		r.st.pop();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.b.exits).to_equal(1);
		expect(r.a.resumes).to_equal(1);
		expect(r.st.top().kind()).to_equal(kA);
	});

	it("pop_to_root keeps a root scene at the bottom, exits the rest top first, and resumes the root", _ {
		Rig r;
		int seq = 0;
		r.a.root = true;
		r.b.seq = &seq;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.has_input_scene_above_root()).to_be_true();
		const int resumes = r.a.resumes;
		r.st.pop_to_root();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kA);
		expect(r.b.exits).to_equal(1);
		expect(r.t.exits).to_equal(1);
		expect(r.a.exits).to_equal(0);
		expect(r.a.resumes).to_equal(resumes + 1);
		expect(r.st.has_input_scene_above_root()).to_be_false();
		// Already at the root: nothing exits and nothing resumes.
		r.st.pop_to_root();
		expect(r.a.resumes).to_equal(resumes + 1);
		expect(r.a.exits).to_equal(0);
		r.st.reset();
	});

	it("insert_root puts a root beneath the scenes already up, whose input top stays as it was", _ {
		Rig r;
		expect(r.st.push({kB})).to_be_true();
		const int resumes = r.b.resumes;
		expect(r.st.insert_root({kA, 7})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.root()->kind()).to_equal(kA);
		expect(r.st.top().kind()).to_equal(kB);
		expect(r.a.enters).to_equal(1);
		expect(static_cast<int>(r.a.arg)).to_equal(7);
		expect(r.b.resumes).to_equal(resumes);
		expect(r.b.exits).to_equal(0);
	});

	it("insert_root takes the place of a root already at the bottom, which exits and saves", _ {
		Rig r;
		r.a.root = true;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.insert_root({kC})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.root()->kind()).to_equal(kC);
		expect(r.st.top().kind()).to_equal(kB);
		expect(r.a.exits).to_equal(1);
		expect(r.a.saves).to_equal(1);
		expect(r.b.exits).to_equal(0);
	});

	it("insert_root refused by the scene leaves the stack as it was", _ {
		Rig r;
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.insert_root({kA, 99})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kB);
		expect(r.b.exits).to_equal(0);
	});

	it("insert_root of the scene already at the root leaves it as it is, neither exited nor entered again", _ {
		Rig r;
		r.a.root = true;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.insert_root({kA})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.a.enters).to_equal(1);
		expect(r.a.exits).to_equal(0);
	});

	it("moves its root generation when the root changes, and not for a scene pushed or popped above it", _ {
		Rig r;
		r.a.root = true;
		const uint32_t empty = r.st.root_generation();
		expect(r.st.push({kA})).to_be_true();
		const uint32_t first = r.st.root_generation();
		expect(first).not_().to_equal(empty);
		expect(r.st.push({kB})).to_be_true();
		r.st.pop();
		expect(r.st.root_generation()).to_equal(first);
		expect(r.st.insert_root({kC})).to_be_true();
		const uint32_t inserted = r.st.root_generation();
		expect(inserted).not_().to_equal(first);
		expect(r.st.replace_root({kA})).to_be_true();
		expect(r.st.root_generation()).not_().to_equal(inserted);
	});

	it("pop_to_root with no root scene at the bottom empties the stack, as reset does", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.has_input_scene_above_root()).to_be_true();
		r.st.pop_to_root();
		expect(r.st.depth()).to_equal(size_t(0));
		expect(r.a.exits).to_equal(1);
		expect(r.b.exits).to_equal(1);
	});

	it("topmost_greyout answers the topmost non-empty mask and skips empty ones", _ {
		// Legacy's `getUIGreyoutColsAndRows` (`origin/main:src/deluge/gui/ui/ui.cpp`): the first UI from the top
		// that answers true decides, and an all-zero mask is the port's "false".
		Rig r;
		r.a.greyout = {0xFFFFFFFEu, 0};
		r.b.greyout = {0b11u, 0};
		r.c.greyout = {};
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kC})).to_be_true();
		expect(r.st.topmost_greyout().cols).to_equal(uint32_t(0b11));
		expect(r.st.topmost_greyout().rows).to_equal(uint32_t(0));

		r.st.pop();
		expect(r.st.topmost_greyout().cols).to_equal(uint32_t(0b11));
		expect(r.st.topmost_greyout().rows).to_equal(uint32_t(0));

		r.st.reset();
		r.a.greyout = {};
		r.b.greyout = {};
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kC})).to_be_true();
		expect(r.st.topmost_greyout().cols).to_equal(uint32_t(0));
		expect(r.st.topmost_greyout().rows).to_equal(uint32_t(0));
	});

	it("pop(kind) pops down to and including that kind", _ {
		// Three *distinct* kinds. Stacking `kA` twice would, with one `Scene` per kind, put the same
		// object at indices 0 and 2 -- so "the root resumed" and
		// "the popped copy was told it left" would be the same counter, and neither claim below
		// would actually be made.
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kC})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(3));
		r.st.pop(kB);
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kA);
		expect(r.b.exits).to_equal(1);
		expect(r.c.exits).to_equal(1);                               // the kC above kB, and it alone
		expect(r.a.exits).to_equal(0);                               // never the root
		expect(r.a.resumes).to_equal(1);                             // the root resumed
	});

	it("remove(kind) excises the target wherever it sits, leaving the rest in order", _ {
		Rig r;
		expect(r.st.push({kA, 1})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kA, 2})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(3));
		expect(r.st.changed_since_last_query()).to_be_true(); // drain the three pushes' flag

		expect(r.st.remove(kB)).to_be_true();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.b.exits).to_equal(1);
		expect(r.b.saves).to_equal(1);
		expect(r.a.exits).to_equal(0);                               // neither A was touched
		expect(r.a.saves).to_equal(0);
		expect(r.a.resumes).to_equal(0);                             // kB was not the top: no on_resume
		expect(r.st.id_at(0)).to_equal(SceneId{kA, 1});        // the root, untouched
		expect(r.st.id_at(1)).to_equal(SceneId{kA, 2});        // the former top, shifted down intact
		expect(r.st.top().kind()).to_equal(kA);
		expect(r.st.changed_since_last_query()).to_be_true();

		// Absent: no scene of that kind is stacked any more.
		expect(r.st.remove(kB)).to_be_false();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.id_at(0)).to_equal(SceneId{kA, 1});
		expect(r.st.id_at(1)).to_equal(SceneId{kA, 2});
		expect(r.st.changed_since_last_query()).to_be_false();
	});

	it("remove(kind) on the actual top resumes the scene now exposed", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.remove(kB)).to_be_true();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.b.exits).to_equal(1);
		expect(r.a.resumes).to_equal(1);                             // the newly-exposed top is resumed
		expect(r.st.top().kind()).to_equal(kA);
	});

	// --- the input top is what `on_resume` is about ------------------------------------------
	//
	// The four rows below pin a shell hazard: `SceneKind::Popup` is a scene here where legacy's
	// popup is a display overlay, so `remove`ing one must not fire `on_resume` on the scene beneath -- and `SlicerScene::on_resume` is `Slicer::focusRegained`
	// (`origin/main:src/deluge/gui/ui/slicer.cpp`), which wipes the slice table.

	it("has an input scene only while a non-transparent scene is stacked", _ {
		Rig r;
		expect(r.st.has_input_scene()).to_be_false();
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.has_input_scene()).to_be_true();
		expect(r.st.remove(kA)).to_be_true();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.has_input_scene()).to_be_false();
	});

	it("removing an input-transparent scene notifies nobody", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(&r.st.input_top()).to_equal(&r.a);              // it never took the input top
		expect(r.st.remove(kT)).to_be_true();
		expect(r.t.exits).to_equal(1);
		expect(r.st.depth()).to_equal(size_t(1));
		// The scene beneath never lost the input top, so it never regained it. `input_transparent()`
		// is the shell's own statement that no transition happened.
		expect(r.a.resumes).to_equal(0);

		// Same answer with something real between the two: `kB` is the input top throughout.
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.remove(kT)).to_be_true();
		expect(r.b.resumes).to_equal(0);
		expect(r.a.resumes).to_equal(0);
	});

	it("removing a scene from above a transparent one resumes the input top, not the raw top", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.push({kB})).to_be_true();                        // [kA, kT, kB]
		expect(r.st.remove(kB)).to_be_true();
		expect(r.st.top().kind()).to_equal(kT);                // the raw top is the overlay
		expect(&r.st.input_top()).to_equal(&r.a);              // the input top is kA
		expect(r.a.resumes).to_equal(1);                             // and kA is what gets told
		expect(r.t.resumes).to_equal(0);                             // never the passive layer

		// `pop()` is the same question asked the other way round, and gets the same answer.
		Rig p;
		expect(p.st.push({kA})).to_be_true();
		expect(p.st.push({kT})).to_be_true();
		expect(p.st.push({kB})).to_be_true();
		p.st.pop();
		expect(p.a.resumes).to_equal(1);
		expect(p.t.resumes).to_equal(0);
	});

	it("removing the real top from under a transparent scene notifies nobody", _ {
		// A stack of nothing but input-transparent scenes has no input top (`input_top`'s own
		// note), so there is nothing to resume -- and the overlay left standing must not be told it
		// is now taking input, because it is not.
		Rig r;
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.remove(kA)).to_be_true();
		expect(r.st.top().kind()).to_equal(kT);
		expect(r.st.input_top().kind()).to_equal(SceneKind::Null);
		expect(r.t.resumes).to_equal(0);
	});

	it("a refused push resumes the input top only when the refused scene held it", _ {
		// The refused scene is installed before `on_enter` runs (so it can see itself as the top),
		// so what it held while it was there is what the rollback has to hand back.
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kT, 99})).to_be_false();                   // transparent, and it refused
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.a.resumes).to_equal(0);                             // kA never lost the input top

		// An opaque refusal over a transparent layer resumes the scene two down, not the layer.
		Rig o;
		expect(o.st.push({kB})).to_be_true();
		expect(o.st.push({kT})).to_be_true();                        // [kB, kT]
		expect(o.st.push({kA, 99})).to_be_false();
		expect(o.st.depth()).to_equal(size_t(2));
		expect(o.b.resumes).to_equal(1);                             // the input top comes back
		expect(o.t.resumes).to_equal(0);
	});

	it("a refused replace_top resumes the scene it exited, whatever the input top is", _ {
		// `replace_top`'s rollback is the one arm that is *not* an input-top question.
		// `changeUIAtLevel`'s failure path calls `oldUI->focusRegained()` unconditionally
		// (`origin/main:src/deluge/gui/ui/ui.cpp`), and it is right to: the previous scene really was exited, so
		// `on_resume` is the paired notification for an `on_exit` that ran, not a claim about the
		// top. Here the restored scene is the passive layer, and it is still the one told.
		Rig r;
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.push({kT})).to_be_true();
		expect(r.st.replace_top({kA, 99})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.top().kind()).to_equal(kT);
		expect(r.t.exits).to_equal(1);
		expect(r.t.resumes).to_equal(1);                             // the exited scene is told
		expect(r.b.resumes).to_equal(0);                             // and nothing else is
	});

	it("replace_top by the scene itself is one on_reenter, whose default is the exit and the entry", _ {
		Rig r;
		expect(r.st.push({kA, 1})).to_be_true();
		expect(r.st.replace_top({kA, 2})).to_be_true();
		expect(r.a.reenters).to_equal(1);
		expect(r.a.exits).to_equal(1);
		expect(r.a.enters).to_equal(2);
		expect(r.a.arg).to_equal(uint16_t(2));

		expect(r.st.replace_top({kB})).to_be_true(); // another scene: the plain exit
		expect(r.a.reenters).to_equal(1);
		expect(r.a.exits).to_equal(2);
	});

	it("a refused replace_top by the scene itself resumes it", _ {
		Rig r;
		expect(r.st.push({kA, 1})).to_be_true();
		expect(r.st.replace_top({kA, 99})).to_be_false();
		expect(r.a.reenters).to_equal(1);
		expect(r.a.resumes).to_equal(1);
		expect(r.st.top().kind()).to_equal(kA);
	});

	it("replace_root saves and restores POD state by SceneId", _ {
		Rig r;
		expect(r.st.push({kA, 5})).to_be_true();
		expect(r.a.arg).to_equal(uint16_t(5));
		expect(r.st.replace_root({kB})).to_be_true();
		expect(r.a.saves).to_equal(1);
		expect(r.a.exits).to_equal(1);
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.replace_root({kA, 5})).to_be_true();
		expect(r.a.restored).to_equal(uint16_t(5));
		expect(r.a.restores).to_equal(1);
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.root()).to_equal(&r.a);
	});

	it("reset empties the stack and top() is the NullScene", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		r.st.reset();
		expect(r.st.depth()).to_equal(size_t(0));
		expect(r.st.top().kind()).to_equal(SceneKind::Null);
		expect(r.a.exits).to_equal(1);
		expect(r.a.saves).to_equal(0);                               // reset is not a save point
	});

	it("depth is capped at 8", _ {
		Rig r;
		for (uint16_t i = 0; i < kStackDepth; i++) {
			expect(r.st.push({kA, i})).to_be_true();
		}
		expect(r.st.depth()).to_equal(size_t(kStackDepth));
		expect(r.st.push({kA, 8})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(kStackDepth));
		expect(r.a.enters).to_equal(int(kStackDepth));               // the refused push never entered
	});

	it("replace_top swaps the top without touching a state slot", _ {
		Rig r;
		expect(r.st.push({kA, 5})).to_be_true();
		expect(r.st.replace_top({kB})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kB);
		expect(r.a.exits).to_equal(1);
		expect(r.a.saves).to_equal(0);
		// kA's slot was never written, so coming back to it does not restore.
		expect(r.st.replace_root({kA, 7})).to_be_true();
		expect(r.a.restores).to_equal(0);
		expect(r.a.arg).to_equal(uint16_t(7));
	});

	it("replace_top on an empty stack is a plain push", _ {
		Rig r;
		expect(r.st.depth()).to_equal(size_t(0));
		expect(r.st.replace_top({kA, 3})).to_be_true();
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kA);
		expect(r.a.enters).to_equal(1);
		expect(r.a.arg).to_equal(uint16_t(3));
		expect(r.a.exits).to_equal(0);                               // there was nothing to exit
		expect(r.a.resumes).to_equal(0);
	});

	it("a refused replace_top restores and resumes the previous top", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		expect(r.st.replace_top({kA, 99})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(2));
		expect(r.st.top().kind()).to_equal(kB);                // kB is back on top
		expect(r.st.id_at(1)).to_equal(SceneId{kB});           // and so is its id
		expect(r.b.exits).to_equal(1);                               // it was exited before the swap
		expect(r.b.resumes).to_equal(1);                             // and resumed by the rollback
		expect(r.a.enters).to_equal(1);                              // only the original push entered
		expect(r.a.resumes).to_equal(0);                             // the scene beneath was not disturbed
	});

	it("replace_root to the same kind with a different arg restores the kind's slot", _ {
		Rig r;
		expect(r.st.push({kA, 5})).to_be_true();
		expect(r.st.replace_root({kB})).to_be_true();                // saves arg 5 into kA's slot
		expect(r.st.replace_root({kA, 7})).to_be_true();
		// The slot is keyed by SceneKind, not by SceneId, so the saved state comes back whatever
		// the new arg says -- and on_enter, which ran first, is what re-targeted the scene.
		expect(r.a.restores).to_equal(1);
		expect(r.a.restored).to_equal(uint16_t(5));
		expect(r.a.arg).to_equal(uint16_t(7));
	});

	it("replace_root leaves a scene's state alone when its slot is invalid", _ {
		Rig r;
		expect(r.st.push({kA, 5})).to_be_true();
		expect(r.st.replace_root({kB})).to_be_true();
		expect(r.b.restores).to_equal(0);                            // kB's slot has never been saved
		expect(r.st.depth()).to_equal(size_t(1));
		expect(r.st.top().kind()).to_equal(kB);
	});

	it("an unregistered kind cannot be pushed", _ {
		Rig r;
		expect(r.reg.find(kUnregistered)).to_be_null();
		expect(r.reg.find(SceneKind::Popup)).to_be_null();
		expect(r.st.push({kUnregistered})).to_be_false();
		expect(r.st.depth()).to_equal(size_t(0));
		expect(r.st.replace_root({kUnregistered})).to_be_false();
		expect(r.st.replace_top({kUnregistered})).to_be_false();
	});

	it("reset exits the stack top first", _ {
		Rig r;
		expect(r.st.push({kA})).to_be_true();
		expect(r.st.push({kB})).to_be_true();
		r.st.reset();
		expect(r.b.exit_at).to_equal(0);
		expect(r.a.exit_at).to_equal(1);
	});

	it("every operation marks the stack changed, once", _ {
		Rig r;
		expect(r.st.changed_since_last_query()).to_be_false();
		r.st.push({kA});
		expect(r.st.changed_since_last_query()).to_be_true();
		expect(r.st.changed_since_last_query()).to_be_false();
		r.st.pop();
		expect(r.st.changed_since_last_query()).to_be_true();
		r.st.reset();
		expect(r.st.changed_since_last_query()).to_be_true();
	});

	it("scenes() and id_at() report the stack root first", _ {
		Rig r;
		expect(r.st.push({kA, 1})).to_be_true();
		expect(r.st.push({kB, 2})).to_be_true();
		expect(r.st.scenes().size()).to_equal(size_t(2));
		expect(r.st.scenes()[0]).to_equal(&r.a);
		expect(r.st.scenes()[1]).to_equal(&r.b);
		expect(r.st.id_at(0)).to_equal(SceneId{kA, 1});
		expect(r.st.id_at(1)).to_equal(SceneId{kB, 2});
		expect(r.st.id_at(2)).to_equal(SceneId{});             // out of range
	});

	it("NullScene swallows input and draws nothing", _ {
		NullScene null;
		expect(null.kind()).to_equal(SceneKind::Null);

		ButtonSet held;
		deluge::ui::widgets::core::PadMask held_pads{};
		BoardProfile profile{};
		UiContext ctx{held, held_pads, false, false, 0, profile};
		UiEvent ev{};
		ev.kind = UiEvent::Kind::Button;
		ev.button = ButtonId::Back;
		ev.on = true;
		expect(null.handle(ev, ctx).handled).to_be_false();
		expect(null.handle(ev, ctx).actions.empty()).to_be_true();
		expect(null.after_render().handled).to_be_false();

		deluge::ui::test::GridRig grid;
		const std::string before_pads = grid.state();
		null.render_grid(grid.frame);
		expect(grid.state()).to_equal(before_pads);

		deluge::ui::test::Rig48 oled;
		const std::string before_pixels = oled.pbm();
		null.render_oled(SurfaceRole::Main, oled.frame);
		expect(oled.pbm()).to_equal(before_pixels);
	});
});
// clang-format on

DELUGE_SPEC(scene_stack_spec, shell_scene_stack)
