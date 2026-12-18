// clang-format off
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "ui/scenes/services/load_save_presenter.h"

#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;
using deluge::ui::scenes::services::LoadSavePresenter;

namespace {
std::vector<std::string> g_seen;
void observe(const Notice& n, NoticeTurn turn) {
	if (turn != NoticeTurn::Pushed) { return; }
	g_seen.push_back(std::to_string(int(n.kind)) + ":" + n.text + ":" + std::to_string(int(n.error_code)));
}
void reset() {
	Notice drop{};
	while (notices().pop(drop)) {}
	g_seen.clear();
	set_notice_observer(&observe);
}
} // namespace

describe load_save_presenter("services::LoadSavePresenter", $ {
	it("ignores outcomes it does not present", _ {
		reset();
		LoadSavePresenter p;
		p.on_outcome({OutcomeKind::OutputTypeBlink, BlinkOutcome{0, kNoId}});
		expect(g_seen.size()).to_equal(size_t{0});
		set_notice_observer(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(load_save_presenter_spec, load_save_presenter)
