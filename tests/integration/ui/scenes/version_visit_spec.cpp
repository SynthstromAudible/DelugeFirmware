/// @file
/// @brief A version visit: what it writes is one step it holds off the history, linked after the steps other gestures
///        make meanwhile when it commits, and put back part by part when it is cancelled.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/settings.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/version_visit.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "project/instrument_slot.h"
#include "project/topology/ids.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.serialization.value;

namespace spec = deluge::ui::scenes::spec;
using deluge::edits::VersionVisit;
using deluge::edits::VisitCancel;
using deluge::project::SlotAddress;

namespace {

/// The session view as the root UI for the leg's life: steps open only on a root view.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// @return The steps the history holds on @p time's side.
std::size_t steps(TimeType time = BEFORE) {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[time]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

/// @brief A synth song made current with no history: torn down in reverse.
struct SynthRig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	SlotAddress slot{SlotAddress::Kind::OUTPUT, *f.instrument->id()};
	deluge::edits::Context ctx{*f.song, f.song->project};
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

	/// @return The synth's setting at @p path, as its file text.
	[[nodiscard]] std::string setting(std::string_view path) const {
		const auto value =
		    deluge::instruments::classic::setting_value(deluge::bridge::soundAt(*f.song, slot)->state(), path);
		return value ? std::string{value->scalar_text()} : std::string{};
	}
	/// @brief Writes @p path as @p text in @p visit.
	Error visit_write(VersionVisit& visit, std::string_view path, std::string_view text) {
		deluge::edits::SetEngineSetting edit{slot, std::string{path},
		                                     deluge::serialization::Value::make_text(std::string{text})};
		return visit.write(ctx, edit);
	}
	/// @brief A gesture's write of @p path as @p text: a step of its own.
	Error gesture_write(std::string_view path, std::string_view text) {
		deluge::edits::SetEngineSetting edit{slot, std::string{path},
		                                     deluge::serialization::Value::make_text(std::string{text})};
		return deluge::edits::apply(
		    ctx, edit,
		    deluge::edits::StepOpening{.type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED});
	}
	/// @brief Writes @p path as @p text with no step of its own: it folds, or goes to the frame open around it.
	Error free_write(std::string_view path, std::string_view text) {
		deluge::edits::SetEngineSetting edit{slot, std::string{path},
		                                     deluge::serialization::Value::make_text(std::string{text})};
		return deluge::edits::apply(ctx, edit);
	}
	/// @brief Two gesture steps, the newer undone: one step to undo, one to redo.
	void history_with_redo() {
		(void)gesture_write("osc2/type", "sine");
		(void)gesture_write("polyphonic", "mono");
		(void)actionLogger.revert(BEFORE, false, false);
	}
};

/// @return @p song's sound at @p slot's setting at @p path, as its file text.
std::string setting_at(Song& song, SlotAddress slot, std::string_view path) {
	const auto value = deluge::instruments::classic::setting_value(deluge::bridge::soundAt(song, slot)->state(), path);
	return value ? std::string{value->scalar_text()} : std::string{};
}

/// @brief The setting at @p path of @p song's sound at @p slot written as @p text: in @p visit, or with none as a
///        gesture's step of its own.
Error write_at(Song& song, SlotAddress slot, std::string_view path, std::string_view text, VersionVisit* visit) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetEngineSetting edit{slot, std::string{path},
	                                     deluge::serialization::Value::make_text(std::string{text})};
	if (visit != nullptr) {
		return visit->write(ctx, edit);
	}
	return deluge::edits::apply(
	    ctx, edit,
	    deluge::edits::StepOpening{.type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// @brief A kit song with two sound drums, whose sounds are records of their own, made current with no history.
struct KitRig {
	spec::SongFixture f = spec::make_kit_song();
	Song* saved = currentSong;
	SlotAddress a{};
	SlotAddress b{};
	KitRig() {
		SoundDrum* const first = spec::add_drum<SoundDrum>(f);
		SoundDrum* const second = spec::add_drum<SoundDrum>(f);
		spec::activate(f);
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
		a = SlotAddress{SlotAddress::Kind::DRUM, *first->id()};
		b = SlotAddress{SlotAddress::Kind::DRUM, *second->id()};
	}
	~KitRig() {
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	}
	KitRig(const KitRig&) = delete;
	KitRig& operator=(const KitRig&) = delete;
	KitRig(KitRig&&) = delete;
	KitRig& operator=(KitRig&&) = delete;
	[[nodiscard]] std::string setting(SlotAddress slot) const { return setting_at(*f.song, slot, "osc1/type"); }
	Error write(SlotAddress slot, std::string_view text, VersionVisit* visit) {
		return write_at(*f.song, slot, "osc1/type", text, visit);
	}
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

} // namespace

// clang-format off
describe version_visit("a version visit", ${
	it("a commit links one step after a step made during the visit", _ {
		const ViewUp view;
		KitRig k;
		const std::string old_a = k.setting(k.a);
		{
			VersionVisit visit{ActionType::TRACK_EDIT};
			expect(visit.open(*k.f.song)).to_be_true();
			expect(k.write(k.a, "square", &visit)).to_equal(Error::NONE);
			expect(k.write(k.b, "sine", nullptr)).to_equal(Error::NONE);
			visit.commit();
		}
		expect(steps()).to_equal(std::size_t{2});
		expect(std::to_underlying(actionLogger.firstAction[BEFORE]->type)).to_equal(std::to_underlying(ActionType::TRACK_EDIT));
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{k.setting(k.a), k.setting(k.b)}).to_equal(std::pair{old_a, std::string{"sine"}});
	});

	it("a committed step's undo is not refused by a step during the visit that changed the same part, which keeps that change", _ {
		const ViewUp view;
		SynthRig r;
		VersionVisit visit{ActionType::TRACK_EDIT};
		expect(visit.open(*r.f.song)).to_be_true();
		expect(r.visit_write(visit, "osc1/type", "square")).to_equal(Error::NONE);
		expect(r.gesture_write("osc2/type", "sine")).to_equal(Error::NONE);
		visit.commit();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{r.setting("osc1/type"), r.setting("osc2/type")})
		    .to_equal(std::pair{std::string{"square"}, std::string{"sine"}});
	});

	it("a cancel leaves no trace and keeps the redo history", _ {
		const ViewUp view;
		SynthRig r;
		r.history_with_redo();
		const std::string old_type = r.setting("osc1/type");
		VersionVisit visit{ActionType::TRACK_EDIT};
		expect(visit.open(*r.f.song)).to_be_true();
		expect(r.visit_write(visit, "osc1/type", "square")).to_equal(Error::NONE);
		expect(visit.cancel()).to_equal(VisitCancel::PutBack);
		expect(r.setting("osc1/type")).to_equal(old_type);
		expect(std::pair{steps(), steps(AFTER)}).to_equal(std::pair{std::size_t{1}, std::size_t{1}});
		expect(visit.is_open()).to_be_false();
	});

	it("a cancel keeps a record changed since by another step and puts back the rest", _ {
		const ViewUp view;
		spec::SongFixture kit = spec::make_kit_song();
		Song* const saved = currentSong;
		SoundDrum* const first = spec::add_drum<SoundDrum>(kit);
		SoundDrum* const second = spec::add_drum<SoundDrum>(kit);
		spec::activate(kit);
		spec::make_current(kit.song);
		actionLogger.deleteAllLogs();
		const SlotAddress a{SlotAddress::Kind::DRUM, *first->id()};
		const SlotAddress b{SlotAddress::Kind::DRUM, *second->id()};
		const std::string old_a = setting_at(*kit.song, a, "osc1/type");
		{
			VersionVisit visit{ActionType::TRACK_EDIT};
			expect(visit.open(*kit.song)).to_be_true();
			expect(write_at(*kit.song, a, "osc1/type", "square", &visit)).to_equal(Error::NONE);
			expect(write_at(*kit.song, b, "osc1/type", "square", &visit)).to_equal(Error::NONE);
			expect(write_at(*kit.song, b, "osc1/type", "sine", nullptr)).to_equal(Error::NONE);
			expect(visit.cancel()).to_equal(VisitCancel::Partly);
		}
		expect(std::pair{setting_at(*kit.song, a, "osc1/type"), setting_at(*kit.song, b, "osc1/type")})
		    .to_equal(std::pair{old_a, std::string{"sine"}});
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("a cancel undoes a held AddNoteRow", _ {
		const ViewUp view;
		spec::SongFixture kit = spec::make_kit_song();
		Song* const saved = currentSong;
		(void)spec::add_drum<SoundDrum>(kit);
		spec::activate(kit);
		spec::make_current(kit.song);
		actionLogger.deleteAllLogs();
		const int32_t rows = static_cast<int32_t>(std::ssize(kit.clip->noteRows));
		{
			deluge::edits::Context ctx{*kit.song, kit.song->project};
			VersionVisit visit{ActionType::TRACK_EDIT};
			expect(visit.open(*kit.song)).to_be_true();
			deluge::edits::AddNoteRow add{deluge::project::ClipId{kit.clip->id()}, 0, std::nullopt};
			expect(visit.apply(ctx, add)).to_equal(Error::NONE);
			expect(static_cast<int32_t>(std::ssize(kit.clip->noteRows))).to_equal(rows + 1);
			expect(visit.cancel()).to_equal(VisitCancel::PutBack);
		}
		expect(std::pair{static_cast<int32_t>(std::ssize(kit.clip->noteRows)), steps()}).to_equal(std::pair{rows, std::size_t{0}});
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	});

	it("adopt_newest takes an open preview's step into the visit", _ {
		const ViewUp view;
		SynthRig r;
		const std::string old_type = r.setting("osc1/type");
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		Run land{[&] { (void)r.free_write("osc1/type", "square"); }};
		expect(deluge::edits::apply(r.ctx, land, scope.step())).to_equal(Error::NONE);
		expect(steps()).to_equal(std::size_t{1});
		VersionVisit visit{ActionType::TRACK_EDIT};
		expect(visit.open(*r.f.song)).to_be_true();
		expect(visit.adopt_newest()).to_be_true();
		expect(std::pair{steps(), actionLogger.preview_open()}).to_equal(std::pair{std::size_t{0}, false});
		expect(visit.cancel()).to_equal(VisitCancel::PutBack);
		expect(r.setting("osc1/type")).to_equal(old_type);
		expect(steps()).to_equal(std::size_t{0});
	});

	it("a history wipe drops an open visit", _ {
		const ViewUp view;
		SynthRig r;
		VersionVisit visit{ActionType::TRACK_EDIT};
		expect(visit.open(*r.f.song)).to_be_true();
		expect(r.visit_write(visit, "osc1/type", "square")).to_equal(Error::NONE);
		actionLogger.deleteAllLogs();
		expect(visit.is_open()).to_be_false();
		expect(visit.cancel()).to_equal(VisitCancel::Dropped);
		expect(steps()).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(version_visit_spec, version_visit)
