/// @file
/// @brief A preview scope: what a browser lands while it is open is one step when it commits, and nothing when it is
///        cancelled, the redo history as the browser found it.

#include "app/guest.h"
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "effects/settings.h"
#include "effects/state.h"
#include "effects/words.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "plugin/types/setting.h"
#include "ports/host_ports.h"
#include "processing/sound/sound.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "support/menu_over_root_up.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string_view>
#include <utility>

#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.transaction;

namespace spec = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
using deluge::edits::PreviewCancel;
using deluge::effects::DelayType;
using deluge::project::SlotAddress;

namespace {

/// The session view as the root UI for the leg's life, no menu up.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// @brief The session view as the root UI with the guest up over it, as a browser is, for the leg's life.
struct BrowserUp {
	BrowserUp() {
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
		(void)deluge::ui::scenes::spec::open_menu_over_root();
	}
	~BrowserUp() { deluge::app::take_down_uis(); }
	BrowserUp(const BrowserUp&) = delete;
	BrowserUp& operator=(const BrowserUp&) = delete;
	BrowserUp(BrowserUp&&) = delete;
	BrowserUp& operator=(BrowserUp&&) = delete;
};

/// @brief Runs a write; its undo is the versions of the records it writes.
class Run final : public deluge::edits::ReversibleEdit {
public:
	explicit Run(std::function<void()> write) : write_{std::move(write)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& /*ctx*/) override {
		write_();
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::function<void()> write_;
};

/// @return The steps the history holds on @p time's side.
std::size_t steps(TimeType time = BEFORE) {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[time]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

/// @brief The effect menu at @p path set to @p menu for the sound @p where names, through the app's sink.
bool effect_menu(const bind::Addresses& where, std::string_view path, int32_t menu) {
	return deluge::ports::host_ports().writes->write(
	    {.target = {.kind = bind::Target::Kind::EFFECT, .path = path}, .where = where, .menu_value = menu});
}

/// @brief The delay type set to @p word.
bool delay_type(const bind::Addresses& where, std::string_view word) {
	const auto& row = *deluge::plugin::find_setting(deluge::effects::kEffectSettings, "delay/type");
	return effect_menu(where, "delay/type",
	                   deluge::plugin::to_menu(row, deluge::plugin::stored_value(row, word).value_or(0)));
}

/// @brief A synth song made current with no history, its two settings the legs write: torn down in reverse.
struct SynthRig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	SlotAddress slot{SlotAddress::Kind::OUTPUT, *f.instrument->id()};
	bind::Addresses where{.slot = slot};
	SynthRig() {
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
	}
	~SynthRig() {
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	}
	SynthRig(const SynthRig&) = delete;
	SynthRig& operator=(const SynthRig&) = delete;
	SynthRig(SynthRig&&) = delete;
	SynthRig& operator=(SynthRig&&) = delete;

	[[nodiscard]] DelayType delay() const { return deluge::bridge::soundAt(*f.song, slot)->effects().delay.type; }
	[[nodiscard]] bool ping_pong() const { return deluge::bridge::soundAt(*f.song, slot)->effects().delay.ping_pong; }
	bool toggle_ping_pong() { return effect_menu(where, "delay/pingPong", ping_pong() ? 0 : 1); }

	/// @brief Two steps, the newer undone: one step to undo, one to redo.
	void history_with_redo() {
		(void)delay_type(where, "digital");
		(void)toggle_ping_pong();
		(void)actionLogger.revert(BEFORE, false, false);
	}

	/// @brief Lands the delay type @p word in @p scope's step.
	Error land(deluge::edits::PreviewScope& scope, std::string_view word) {
		deluge::edits::Context ctx{*f.song, f.song->project};
		Run run{[&] { (void)delay_type(where, word); }};
		return deluge::edits::apply(ctx, run, scope.step());
	}
};

} // namespace

// clang-format off
describe preview_scope("a preview scope", ${
	it("keeps the redo history when it is cancelled", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		const DelayType before = r.delay();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		expect(scope.landed()).to_be_true();
		expect(scope.cancel()).to_equal(PreviewCancel::Restored);
		expect(r.delay()).to_equal(before);
		expect(steps()).to_equal(std::size_t{1});
		expect(steps(AFTER)).to_equal(std::size_t{1});
		expect(scope.is_open()).to_be_false();
	});

	it("is one step when it commits, and ends the redo history", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		expect(r.land(scope, "digital")).to_equal(Error::NONE);
		scope.commit();
		expect(steps()).to_equal(std::size_t{2});
		expect(steps(AFTER)).to_equal(std::size_t{0});
	});

	it("keeps the redo history when it commits with nothing landed", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		scope.commit();
		expect(steps()).to_equal(std::size_t{1});
		expect(steps(AFTER)).to_equal(std::size_t{1});
	});

	it("refuses undo and redo while it is open", _ {
		const ViewUp view;
		SynthRig r;
		expect(actionLogger.allowedToDoReversion()).to_be_true();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(actionLogger.allowedToDoReversion()).to_be_false();
		scope.commit();
		expect(actionLogger.allowedToDoReversion()).to_be_true();
	});

	it("is let go by a history wipe, the redo it set aside with it", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		actionLogger.deleteAllLogs(); // a song load's
		expect(actionLogger.preview_open()).to_be_false();
		expect(scope.cancel()).to_equal(PreviewCancel::PutBack);
		expect(steps(AFTER)).to_equal(std::size_t{0});
	});

	it("undoes on cancel what it landed after a history wipe, and leaves the rest to be put back", _ {
		const ViewUp view;
		SynthRig r;
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		const DelayType wiped_on = r.delay();
		actionLogger.deleteAllLogs(); // a failed record's
		expect(r.land(scope, "digital")).to_equal(Error::NONE);
		expect(scope.cancel()).to_equal(PreviewCancel::PutBack);
		expect(r.delay()).to_equal(wiped_on);
		expect(steps()).to_equal(std::size_t{0});
	});

	it("gives the redo history back on cancel when a landing that changed nothing left no step", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		(void)actionLogger.getNewAction(ActionType::TRACK_EDIT, ActionAddition::NOT_ALLOWED);
		actionLogger.drop_newest_step_if_empty(); // a load that failed
		expect(scope.cancel()).to_equal(PreviewCancel::Restored);
		expect(steps()).to_equal(std::size_t{1});
		expect(steps(AFTER)).to_equal(std::size_t{1});
	});

	it("folds another gesture's write between two of its landings into its step, which a cancel takes back", _ {
		const ViewUp view;
		SynthRig r;
		const DelayType before = r.delay();
		const bool ping_pong = r.ping_pong();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		expect(r.toggle_ping_pong()).to_be_true();
		expect(r.land(scope, "digital")).to_equal(Error::NONE);
		expect(steps()).to_equal(std::size_t{1});
		expect(scope.cancel()).to_equal(PreviewCancel::Restored);
		expect(r.delay()).to_equal(before);
		expect(r.ping_pong()).to_equal(ping_pong);
		expect(steps()).to_equal(std::size_t{0});
	});

	it("puts back on cancel a write no gesture made while it was open", _ {
		const ViewUp view;
		SynthRig r;
		const DelayType delay = r.delay();
		const bool ping_pong = r.ping_pong();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		deluge::project::CapturedVersions captured;
		{
			deluge::project::Transaction transaction{r.f.song->project};
			const deluge::edits::RecordInto recording{transaction};
			{
				const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Edit};
				(void)r.toggle_ping_pong();
			}
			captured = transaction.take();
		}
		deluge::edits::fold_into_newest(*r.f.song, std::move(captured));
		expect(scope.cancel()).to_equal(PreviewCancel::Restored);
		expect(r.delay()).to_equal(delay);
		expect(r.ping_pong()).to_equal(ping_pong);
	});

	it("opens its own steps over the view, and no other kind", _ {
		SynthRig r;
		BrowserUp browser;
		expect(deluge::app::guest().is_open()).to_be_true();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(actionLogger.may_open_step(ActionType::TRACK_EDIT)).to_be_true();
		expect(actionLogger.may_open_step(ActionType::NOTE_EDIT)).to_be_false();
		expect(scope.cancel()).to_equal(PreviewCancel::Restored);
	});

	it("breaks the history for a write its step cannot open for, rather than giving it to an older step", _ {
		const ViewUp view;
		SynthRig r;
		(void)delay_type(r.where, "digital");
		expect(steps()).to_equal(std::size_t{1});
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		playbackHandler.recording = RecordingMode::ARRANGEMENT; // no step opens while the arrangement records
		deluge::project::CapturedVersions captured;
		{
			deluge::project::Transaction transaction{r.f.song->project};
			const deluge::edits::RecordInto recording{transaction};
			{
				const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Edit};
				(void)r.toggle_ping_pong();
			}
			captured = transaction.take();
		}
		deluge::edits::fold_into_newest(*r.f.song, std::move(captured));
		playbackHandler.recording = RecordingMode::OFF;
		expect(actionLogger.history_broken()).to_be_true();
		(void)scope.cancel();
	});

	it("stands as a step when a recording's step came after it", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		expect(r.land(scope, "analog")).to_equal(Error::NONE);
		// A recording's step, standing in for a take's: the one kind besides the preview's own that opens while it is
		// open (any other folds into the preview's step)
		expect(actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
		expect(scope.cancel()).to_equal(PreviewCancel::Stands);
		expect(steps()).to_equal(std::size_t{3});
		expect(steps(AFTER)).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(preview_scope_spec, preview_scope)
