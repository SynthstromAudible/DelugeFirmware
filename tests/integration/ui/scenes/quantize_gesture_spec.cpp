/// @file
/// @brief The tempo encoder's quantize gesture: the amount a turn moves and holds, the turns that change nothing, and
///        the release that ends it.

#include "base/notify/notice_queue.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/quantize_gesture.h"

// The fakes before CppSpec, whose macros their bodies would otherwise meet
#include "support/note_edit_fakes.h"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::project::ClipAddress;
using deluge::project::NoteRowAddress;
using deluge::ui::scenes::services::QuantizeGesture;
using Calls = std::vector<std::string>;

constexpr NoteRowAddress kRow{.clip = deluge::project::ClipId{0}, .row = deluge::project::NoteRowId{3}};

/// @brief The amounts a run of turns of @p offsets leaves, a missing one where a turn changed nothing.
std::vector<std::optional<int8_t>> amounts_after(QuantizeGesture& g, std::initializer_list<int8_t> offsets,
                                                 deluge::ui::scenes::spec::RecordingClipEdits& edits) {
	std::vector<std::optional<int8_t>> out;
	for (const int8_t offset : offsets) {
		const std::optional<QuantizeGesture::Turn> t = g.turn(offset, ClipAddress{}, std::nullopt, 48, edits);
		out.push_back(t.transform([](const QuantizeGesture::Turn& turn) { return turn.amount; }));
	}
	return out;
}

} // namespace

// clang-format off
describe quantize_gesture("scenes/services QuantizeGesture", ${
	it("starts at no amount, moving no notes", _ {
		QuantizeGesture g;
		g.start();
		expect(g.running()).to_be_true();
		expect(g.amount()).to_equal(int8_t{0});
	});

	it("steps the amount by each turn, held at a full quantize and a full humanize", _ {
		QuantizeGesture g;
		deluge::ui::scenes::spec::RecordingClipEdits edits;
		g.start();
		using A = std::optional<int8_t>;
		expect(amounts_after(g, {3, 4, 5, 1, -2}, edits))
		    .to_equal(std::vector<A>{A{3}, A{7}, A{10}, std::nullopt, A{8}});
		QuantizeGesture h;
		h.start();
		expect(amounts_after(h, {-6, -6, -1, 2}, edits)).to_equal(std::vector<A>{A{-6}, A{-10}, std::nullopt, A{-8}});
	});

	it("quantizes the rows it is given at the running amount, or every row with none", _ {
		QuantizeGesture g;
		deluge::ui::scenes::spec::RecordingClipEdits edits;
		g.start();
		const std::vector<NoteRowAddress> rows{kRow};
		(void)g.turn(2, ClipAddress{}, std::span<const NoteRowAddress>{rows}, 48, edits);
		(void)g.turn(1, ClipAddress{}, std::nullopt, 24, edits);
		expect(edits.calls).to_equal(Calls{"quantize 0 0.3 +2 48", "quantize 0 all +3 24"});
	});

	it("ends at the last audition's release, stopping the host's quantize at each", _ {
		QuantizeGesture g;
		deluge::ui::scenes::spec::RecordingClipCommands commands;
		g.start();
		g.release(ClipAddress{}, /*auditions_left=*/true, commands);
		expect(g.running()).to_be_true();
		g.release(ClipAddress{}, /*auditions_left=*/false, commands);
		expect(g.running()).to_be_false();
		expect(commands.calls).to_equal(Calls{"stop_quantize 0", "stop_quantize 0"});
	});

	it("takes its popup down at the release that ends it, while the popup is still its own", _ {
		using deluge::base::notify::Notice;
		Notice n{};
		const auto drain = [&] { while (deluge::base::notify::notices().pop(n)) {} };
		const auto cancels = [&] {
			bool cancel = false;
			while (deluge::base::notify::notices().pop(n)) {
				cancel = cancel || n.kind == Notice::Kind::CancelPopup;
			}
			return cancel;
		};
		deluge::ui::scenes::services::NoteEditSession session;
		deluge::ui::scenes::spec::RecordingClipEdits edits;
		deluge::ui::scenes::spec::RecordingClipCommands commands;

		QuantizeGesture held;
		held.tempo_turn(1, deluge::ui::scenes::services::QuantizeReach::All, ClipAddress{}, session, 24, edits, &commands);
		drain();
		commands.quantize_stops = false; // another audition is held: quantize, and its popup, stay
		held.release(ClipAddress{}, /*auditions_left=*/true, commands);
		expect(cancels()).to_be_false();
		commands.quantize_stops = true;
		held.release(ClipAddress{}, /*auditions_left=*/false, commands);
		expect(cancels()).to_be_true();

		QuantizeGesture replaced;
		replaced.tempo_turn(1, deluge::ui::scenes::services::QuantizeReach::All, ClipAddress{}, session, 24, edits,
		                    &commands);
		deluge::base::notify::notice_text("SAVED");
		drain();
		replaced.release(ClipAddress{}, /*auditions_left=*/false, commands);
		expect(cancels()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(quantize_gesture_spec, quantize_gesture)
