#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "support/mocks/fake_surfaces.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.style;
import deluge.ui.shell.profile;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.service;
import deluge.ui.shell.shell;
using namespace deluge::ui::shell;
using deluge::base::notify::OutcomeKind;

namespace {

/// The kind the one test scene registers under.
constexpr SceneKind kBase = SceneKind::FirstApp;

/// @brief The board `test_profile_input`'s matrix is paired with here: `kBoard2`'s two OLEDs.
///
/// Same construction as `tests/unit/ui/shell/tick_spec.cpp`'s `tick_profile` and `tests/unit/ui/shell/flush_spec.cpp`'s
/// `flush_profile`; the surfaces are incidental to this file (nothing here asserts on a pixel), but `Shell::tick` runs
/// its whole render pass every tick and needs somewhere to draw.
BoardProfile outcomes_profile() {
	static constexpr SurfaceRole kRoles[] = {SurfaceRole::Main, SurfaceRole::Aux};
	static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {&deluge::ui::widgets::core::kDelugeStyle48,
	                                                                      &deluge::ui::widgets::core::kDelugeStyle64};
	BoardProfile p = uitest::test_profile_input();
	p.oled_role_by_index = kRoles;
	p.style_by_index = kStyles;
	return p;
}

/// @brief A scene that declines every event, so the routing chain always runs past it into the
///        services -- which is the whole of what this file is about.
class OutcomeScene final : public Scene {
public:
	SceneKind kind() const override { return kBase; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

std::array<Scene*, 18> outcome_table(Scene& base) {
	std::array<Scene*, 18> t{};
	t[static_cast<size_t>(kBase)] = &base;
	return t;
}

class OutcomeLog final : public Service {
public:
	explicit OutcomeLog(std::vector<OutcomeKind>* log) : log_(log) {}
	void on_outcome(const deluge::base::notify::Outcome& o) override { log_->push_back(o.kind); }

private:
	std::vector<OutcomeKind>* log_;
};

} // namespace

// clang-format off
describe shell_outcomes("shell::Shell outcomes", $ {
	it("hands each outcome to every installed service once, in raise order", _ {
		deluge::base::notify::Outcome drop{};
		while (deluge::base::notify::outcomes().pop(drop)) {}
		std::vector<OutcomeKind> a, b;
		OutcomeLog first{&a}, second{&b};
		BoardProfile profile = outcomes_profile();
		OutcomeScene scene;
		std::array<Scene*, 18> table = outcome_table(scene);
		SceneRegistry reg{std::span<Scene* const>{table}};
		uitest::FakeSurfaceSet fake{uitest::kBoard2, profile};
		Shell shell{fake, profile, reg, Services{}, ShellConfig{}};
		shell.set_services(Services{.load_save = &first, .edits = &second});
		shell.init({kBase, 0});
		deluge::base::notify::raise_outcome({OutcomeKind::SaveBegan, deluge::base::notify::DocumentOutcome{}});
		deluge::base::notify::raise_outcome({OutcomeKind::SaveEnded, deluge::base::notify::DocumentOutcome{}});
		shell.tick(0);
		expect(a).to_equal(std::vector{OutcomeKind::SaveBegan, OutcomeKind::SaveEnded});
		expect(b).to_equal(std::vector{OutcomeKind::SaveBegan, OutcomeKind::SaveEnded});
		shell.tick(10);
		expect(a.size()).to_equal(size_t{2});
	});

	it("presents an outcome's notices in the same tick it drains", _ {
		// A service that turns the outcome into a notice: the notice drain right after shows it.
		class Presenter final : public Service {
		public:
			void on_outcome(const deluge::base::notify::Outcome&) override {
				deluge::base::notify::notice_text("Hi", deluge::base::notify::Notice::Kind::Console);
			}
		} presenter;
		deluge::base::notify::Notice drop_n{};
		while (deluge::base::notify::notices().pop(drop_n)) {}
		BoardProfile profile = outcomes_profile();
		OutcomeScene scene;
		std::array<Scene*, 18> table = outcome_table(scene);
		SceneRegistry reg{std::span<Scene* const>{table}};
		uitest::FakeSurfaceSet fake{uitest::kBoard2, profile};
		Shell shell{fake, profile, reg, Services{}, ShellConfig{}};
		shell.set_services(Services{.load_save = &presenter});
		shell.init({kBase, 0});
		deluge::base::notify::raise_outcome({OutcomeKind::Saved, deluge::base::notify::DocumentOutcome{}});
		shell.tick(0);
		expect(deluge::base::notify::notices().size()).to_equal(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(outcomes_spec, shell_outcomes)
