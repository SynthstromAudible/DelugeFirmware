/// @file
/// @brief The note turns' rule (`services/note_turns.h`) over a NoteEdits that answers set values: which detent of a
///        gesture changes rather than shows, by the surface that owns note edits, and what the readout then shows.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
#include "ui/scenes/services/note_turns.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace notify = deluge::base::notify;
namespace project = deluge::project;
namespace services = deluge::ui::scenes::services;
namespace bind = deluge::ui::scenes::bind;

namespace {

/// @brief A NoteEdits whose turns record their write mode and answer set values.
struct AnsweringNoteEdits final : bind::NoteEdits {
	std::vector<bind::TurnWrite> writes;
	bind::SeenVelocity seen;
	std::optional<bind::TurnValue> value;
	std::expected<std::optional<bind::TurnValue>, bind::ErrorCode> row_value = std::optional<bind::TurnValue>{};

	[[nodiscard]] std::optional<uint8_t> velocity(project::NoteSpan /*notes*/) const override { return std::nullopt; }
	[[nodiscard]] std::optional<uint8_t> probability(project::NoteSpan /*notes*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<project::Iterance> iterance(project::NoteSpan /*notes*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<project::FillMode> fill(project::NoteSpan /*notes*/) const override {
		return std::nullopt;
	}
	bind::SeenVelocity turn_velocity(std::span<const project::NoteSpan> /*notes*/, int32_t /*offset*/,
	                                 bind::TurnWrite write) override {
		writes.push_back(write);
		return seen;
	}
	std::optional<bind::TurnValue> change_notes(std::span<const project::NoteSpan> /*notes*/,
	                                            project::NoteParamChange /*change*/, bind::TurnWrite write) override {
		writes.push_back(write);
		return value;
	}
	[[nodiscard]] std::optional<uint8_t> row_probability(project::RowAddress /*row*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<project::Iterance> row_iterance(project::RowAddress /*row*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<project::FillMode> row_fill(project::RowAddress /*row*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<project::SequenceDirection> row_direction(project::RowAddress /*row*/) const override {
		return std::nullopt;
	}
	std::expected<std::optional<bind::TurnValue>, bind::ErrorCode>
	change_row(project::RowAddress /*row*/, project::RowParamChange /*change*/, bind::TurnWrite write) override {
		writes.push_back(write);
		return row_value;
	}
	void set_row_direction(project::RowAddress /*row*/, project::SequenceDirection /*direction*/) override {}
};

/// @brief Each notice pushed since the last call, as kind:text:error:string id; the queue emptied.
std::vector<std::string> pushed() {
	std::vector<std::string> out;
	notify::Notice taken{};
	while (notify::notices().pop(taken)) {
		out.push_back(std::to_string(int(taken.kind)) + ":" + taken.text + ":" + std::to_string(int(taken.error_code))
		              + ":" + std::to_string(int(taken.string_id)));
	}
	return out;
}

constexpr bind::TurnWrite kRead = bind::TurnWrite::Read;
constexpr bind::TurnWrite kChange = bind::TurnWrite::Change;
const project::NoteSpan kNote{.row = project::NoteRowAddress{}, .pos = 0, .length = 0};
const project::RowAddress kRow = project::PitchRow{.clip = project::ClipId{1}, .pitch = 60};

} // namespace

// clang-format off
describe note_turns("services note turns", $ {
	before_each([] { (void)pushed(); });

	it("shows a held note's velocity on the first detent and changes it while the readout is up", _ {
		services::NoteEditSession session;
		session.take(services::NoteSurface::CLIP_GRID);
		AnsweringNoteEdits edits;
		edits.seen = bind::SeenVelocity{uint8_t{64}};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::VELOCITY, .offset = 1});
		expect(pushed()).to_equal(std::vector<std::string>{"1:Velocity: 64:0:0"});
		edits.seen = bind::SeenVelocity{uint8_t{65}};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::VELOCITY, .offset = 1});
		expect(edits.writes).to_equal(std::vector{kRead, kChange});
		expect(pushed()).to_equal(std::vector<std::string>{"1:Velocity: 65:0:0"});
	});

	it("changes velocity on the automation view's first detent and shows one value nowhere, mixed ones as a direction", _ {
		services::NoteEditSession session;
		session.take(services::NoteSurface::AUTOMATION_NOTES);
		AnsweringNoteEdits edits;
		edits.seen = bind::SeenVelocity{uint8_t{65}};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::VELOCITY, .offset = 1});
		expect(edits.writes).to_equal(std::vector{kChange});
		expect(pushed().size()).to_equal(size_t{0});
		edits.seen = bind::SeenVelocity{bind::MixedVelocities{}};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::VELOCITY, .offset = -1});
		expect(pushed().size()).to_equal(size_t{1});
	});

	it("shows probability first, changes it while its readout is up, and words it", _ {
		services::NoteEditSession session;
		session.take(services::NoteSurface::CLIP_GRID);
		AnsweringNoteEdits edits;
		edits.value = bind::TurnValue{.value = 20};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::PROBABILITY, .offset = -1});
		expect(pushed()).to_equal(std::vector<std::string>{"1:Probability 100%:0:0"});
		expect(session.readout().kind()).to_equal(std::optional{services::ReadoutKind::Probability});
		edits.value = bind::TurnValue{.value = 19};
		services::turn_notes(edits, session, std::span{&kNote, 1}, {.param = project::NoteParam::PROBABILITY, .offset = -1});
		expect(edits.writes).to_equal(std::vector{kRead, kChange});
		expect(pushed()).to_equal(std::vector<std::string>{"1:Probability 95%:0:0"});
	});

	it("changes a row's fill on a first detent while a param readout is up, and shows nothing for a row it cannot turn", _ {
		services::NoteEditSession session;
		session.take(services::NoteSurface::CLIP_GRID);
		session.readout().show("FILL", services::ReadoutKind::Fill);
		(void)pushed();
		AnsweringNoteEdits edits;
		services::turn_row(edits, session, kRow, {.param = project::RowParam::FILL, .offset = 1});
		expect(edits.writes).to_equal(std::vector{kChange});
		expect(pushed().size()).to_equal(size_t{0});
	});

	it("shows the error a row change ran into", _ {
		services::NoteEditSession session;
		session.take(services::NoteSurface::CLIP_GRID);
		AnsweringNoteEdits edits;
		edits.row_value = std::unexpected{bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)}};
		services::turn_row(edits, session, kRow, {.param = project::RowParam::PROBABILITY, .offset = 1});
		expect(pushed()).to_equal(std::vector<std::string>{
		    "0::" + std::to_string(int(deluge::Error::INSUFFICIENT_RAM)) + ":0"});
	});
});
// clang-format on

DELUGE_SPEC(note_turns_spec, note_turns)
