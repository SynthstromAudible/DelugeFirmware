// clang-format off
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/services/edit_presenter.h"

#include <algorithm>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;
using deluge::ui::scenes::services::EditPresenter;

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

describe edit_presenter("services::EditPresenter", $ {
	it("ignores outcomes it does not present", _ {
		reset();
		EditPresenter p;
		p.on_outcome({OutcomeKind::SaveBegan, DocumentOutcome{Document::Song, 0}});
		expect(g_seen.size()).to_equal(size_t{0});
		set_notice_observer(nullptr);
	});

	it("pushes one popup for a session edit's note, and none for a refusal the song shows", _ {
		reset();
		EditPresenter p;
		p.on_outcome({OutcomeKind::SessionEditRefused,
		              RefusalOutcome{static_cast<uint8_t>(deluge::ui::scenes::bind::EditRefusal::NothingThere)}});
		expect(g_seen.size()).to_equal(size_t{0});
		p.on_outcome({OutcomeKind::SessionEditNoted, RefusalOutcome{static_cast<uint8_t>(Refusal::Copied)}});
		expect(g_seen.size()).to_equal(size_t{1});
		if (!g_seen.empty()) {
			expect(g_seen[0].find(":COPIED:")).not_().to_equal(std::string::npos);
		}
		set_notice_observer(nullptr);
	});

	it("names a randomized row's sample in full, as long as a popup's text holds", _ {
		reset();
		EditPresenter p;
		const std::string name = "A_FORTY_CHARACTER_SAMPLE_NAME_FOR_A_ROW_";
		RandomizedOutcome one{.scope = RandomScope::OneRow, .name = {}};
		std::ranges::copy(name, one.name.begin());
		p.on_outcome({OutcomeKind::RowsRandomized, one});
		expect(g_seen).to_equal(std::vector<std::string>{"1:" + name + ":0"});
		set_notice_observer(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(edit_presenter_spec, edit_presenter)
