/// @file
/// @brief A step holds the owner records its edits replace, as pairs of versions, and undoes them part by part.

#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "support/song_fixture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;

namespace {

/// A model-only output record beside the fixture's instrument.
constexpr uint32_t kOther = 9001;

/// @brief Renames outputs; its undo is the versions of the records it writes.
class Rename final : public deluge::edits::ReversibleEdit {
public:
	explicit Rename(std::vector<std::pair<uint32_t, std::string>> names) : names_{std::move(names)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		for (const auto& [id, name] : names_) {
			ctx.model.output_structure.write(id)->identity.write().name = name;
		}
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::vector<std::pair<uint32_t, std::string>> names_;
};

/// @brief Changes nothing, its inverse another: a record of the step between two renames.
class Touch final : public deluge::edits::ReversibleEdit {
public:
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& /*ctx*/) override {
		return deluge::edits::make_inverse<Touch>();
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
};

/// A view as the root UI for the leg's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { changeRootUI(&sessionView); }
	~ViewUp() { nullifyUIs(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return @p id's name in @p song's model.
std::string name_of(Song& song, uint32_t id) {
	return song.project.output_structure.find(id)->identity->name;
}

/// @brief Sets @p id's name under @p kind, as no step records it.
void name_under(Song& song, LaneWrite kind, uint32_t id, const std::string& name) {
	const LaneWriteScope scope{kind};
	song.project.output_structure.write(id)->identity.write().name = name;
}

/// @brief Applies @p edit in a step of its own; the step it opened, in @p step.
Error in_new_step(Song& song, deluge::edits::ReversibleEdit& edit, Action** step = nullptr) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED}, step);
}

/// @brief Applies @p edit into @p step.
Error in_step(Song& song, deluge::edits::ReversibleEdit& edit, Action* step) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(ctx, edit, step);
}

/// @return How many records @p step holds.
int records_in(const Action* step) {
	int n = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		++n;
	}
	return n;
}

} // namespace

// clang-format off
describe record_pairs("a step's owner records as pairs of versions", ${
	it("undoes and redoes an output record's change by its versions", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename rename{{{id, "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
		expect(redo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(std::string{"renamed"});
	});

	it("an undo keeps a part changed since by a write no step recorded", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename rename{{{id, "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime};
			f.song->project.output_structure.write(id)->arrangement.write().muted_in_arrangement = true;
		}
		expect(undo()).to_equal(true);
		const deluge::project::DocOutput& now = *f.song->project.output_structure.find(id);
		expect(std::pair{now.identity->name, now.arrangement->muted_in_arrangement}).to_equal(std::pair{was, true});
	});

	it("refuses where a part the step changed has changed since", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Rename rename{{{id, "renamed"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, rename, &step)).to_equal(Error::NONE);
		name_under(*f.song, LaneWrite::Runtime, id, "since");
		expect(undo()).to_equal(false);
		expect(static_cast<const void*>(actionLogger.firstAction[BEFORE])).to_equal(static_cast<const void*>(step));
		expect(name_of(*f.song, id)).to_equal(std::string{"since"});
	});

	it("a refused step changes nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		name_under(*f.song, LaneWrite::Fresh, kOther, "other");
		Rename rename{{{id, "first"}, {kOther, "second"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		name_under(*f.song, LaneWrite::Runtime, kOther, "since");
		expect(undo()).to_equal(false);
		expect(std::pair{name_of(*f.song, id), name_of(*f.song, kOther)})
		    .to_equal(std::pair{std::string{"first"}, std::string{"since"}});
	});

	it("a step's pre-check judges a record by what its newer records leave", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename first{{{id, "one"}}};
		Touch between;
		Rename second{{{id, "two"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, first, &step)).to_equal(Error::NONE);
		expect(in_step(*f.song, between, step)).to_equal(Error::NONE);
		expect(in_step(*f.song, second, step)).to_equal(Error::NONE);
		expect(records_in(step)).to_equal(3);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
	});

	it("an edit with no step holds nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Rename rename{{{id, "renamed"}}};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, rename, nullptr)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(name_of(*f.song, id)).to_equal(std::string{"renamed"});
	});

	it("a merged run keeps the oldest version", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename first{{{id, "one"}}};
		Rename second{{{id, "two"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, first, &step)).to_equal(Error::NONE);
		expect(in_step(*f.song, second, step)).to_equal(Error::NONE);
		expect(records_in(step)).to_equal(1);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
		expect(redo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(std::string{"two"});
	});

	it("the budget counts the changed parts only", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Touch touch;
		Action* step = nullptr;
		expect(in_new_step(*f.song, touch, &step)).to_equal(Error::NONE);
		const std::size_t held = actionLogger.undo_memory_bytes();
		Rename rename{{{id, "renamed"}}};
		expect(in_step(*f.song, rename, step)).to_equal(Error::NONE);
		const std::size_t grown = actionLogger.undo_memory_bytes() - held;
		const std::size_t parts = sizeof(deluge::project::DocOutput) + sizeof(deluge::project::OutputIdentity);
		expect(grown).to_equal(sizeof(ConsequenceEdit) + sizeof(deluge::edits::RecordPairs)
		                       + sizeof(deluge::project::VersionPair<uint32_t, deluge::project::DocOutput>) + parts);
	});
});
// clang-format on

DELUGE_SPEC(record_pairs_spec, record_pairs)
