// The one write path, through the app: an edit applied with no undo step to hold it, which writes a lane's nodes,
// leaves a history that no longer matches the lanes, so the history goes at the job's settle; an edit that changes only
// a lane's value (no nodes) leaves the history as it is.
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <tuple>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;

namespace {

/// What the spec's edit does to its lane.
enum class Write : uint8_t { Nodes, ValueOnly };

/// An edit that writes one lane the spec holds: a node at 0, or its clip value only.
class WriteLane final : public deluge::edits::ReversibleEdit {
public:
	WriteLane(deluge::project::DocAutoParam& lane, Write write) : lane_{&lane}, write_{write} {}

	[[nodiscard]] std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& /*ctx*/) override {
		if (write_ == Write::Nodes) {
			std::ignore = lane_->write_nodes().insertSorted(0);
		}
		else {
			lane_->clip_offset += 1;
		}
		return deluge::edits::make_inverse<WriteLane>(*lane_, write_);
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	deluge::project::DocAutoParam* lane_;
	Write write_;
};

/// One step in the history: a record of the spec's edit, closed.
/// @return Whether the step opened and holds the record.
bool record_one_step(deluge::edits::Context& ctx, deluge::project::DocAutoParam& lane) {
	Action* const step = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
	if (step == nullptr) {
		return false;
	}
	WriteLane edit{lane, Write::ValueOnly};
	const bool recorded = deluge::edits::apply(ctx, edit, step) == Error::NONE;
	actionLogger.closeAction(ActionType::RECORD);
	return recorded;
}

} // namespace

// clang-format off
describe lane_write_path("lane writes the history cannot hold", ${
	it("drops the history after an edit with no step writes a lane's nodes", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::project::DocAutoParam lane;
		expect(record_one_step(ctx, lane)).to_be_true();
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();

		WriteLane edit{lane, Write::Nodes};
		expect(deluge::edits::apply(ctx, edit, nullptr)).to_equal(Error::NONE);
		actionLogger.settle();
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		spec::make_current(nullptr);
	});

	it("keeps the history after an edit with no step changes only a lane's value", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::project::DocAutoParam lane;
		expect(record_one_step(ctx, lane)).to_be_true();

		WriteLane edit{lane, Write::ValueOnly};
		expect(deluge::edits::apply(ctx, edit, nullptr)).to_equal(Error::NONE);
		actionLogger.settle();
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(lane_write_path_spec, lane_write_path)
