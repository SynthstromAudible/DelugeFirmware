/// @file
/// @brief The host's preset saver: what it tells the save browser about what it is bound to, how each of the document
///        saver's endings reaches the browser, and the folder it makes. On `tests/fixtures/card-preset-browsers.card`;
///        the saves run through the document save's seam, so nothing is written but the folder.

#include "project/lane_write_scope.h"
#include "support/song_fixture.h"

#include "gui/ui/shell_host/preset_save_port.h"
#include "io/file.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/save/document_jobs.h"
#include "storage/save/document_save_seam.h"
#include "storage/save/document_saver.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/song_save.h"

#include "definitions_cxx.hpp"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/song_save.h"
#include <expected>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
namespace seams = deluge::gui::save::seams;

seams::DocumentSaveAnswer g_answer = seams::DocumentSaveAnswer::Saved;

constexpr seams::DocumentSaveCalls kAnswering{
    .save = [](std::string_view /*path*/, bool /*may_overwrite*/) { return g_answer; },
};

/// @brief A synth song, current; the synth is BASS in SYNTHS, and the port is bound to it.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	Scope() {
		song.instrument->name = "BASS";
		song.instrument->dirPath = "SYNTHS";
		fx::make_current(song.song);
		deluge::gui::shell_host::bind_preset_save({.kind = deluge::gui::save::DocumentKind::InstrumentPreset,
		                                           .output_type = OutputType::SYNTH,
		                                           .instrument = song.instrument,
		                                           .clip = song.clip});
		seams::set_document_save_calls(kAnswering);
	}
	~Scope() {
		seams::set_document_save_calls({});
		fx::make_current(saved);
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

/// @return The outcome of saving the bound synth as `SYNTHS/<name>` with the seam answering @p answer.
std::optional<bind::SaveOutcome> save_answered(seams::DocumentSaveAnswer answer, const std::string& name) {
	g_answer = answer;
	bind::PresetSave& port = deluge::gui::shell_host::preset_save();
	(void)port.take_outcome();
	const auto started = port.save({.dir = "SYNTHS", .name = name, .may_overwrite = false});
	if (!started.has_value()) {
		return std::nullopt;
	}
	return port.take_outcome();
}

int result_of(const std::optional<bind::SaveOutcome>& outcome) {
	return outcome.has_value() ? static_cast<int>(outcome->result) : -1;
}

} // namespace

// clang-format off
describe preset_save_port("the host's preset saver", $ {
	it("tells the browser the bound instrument's name, folder and the preset extension", _ {
		Scope scope;
		bind::PresetSave& port = deluge::gui::shell_host::preset_save();
		expect(std::string{port.target_name()}).to_equal(std::string{"BASS"});
		expect(std::string{port.target_dir()}).to_equal(std::string{"SYNTHS"});
		expect(std::string{port.extension()}).to_equal(std::string{".XML"});
	});

	it("reports each of the saver's endings as the browser reads them", _ {
		Scope scope;
		expect(result_of(save_answered(seams::DocumentSaveAnswer::Saved, "ONE"))).to_equal(static_cast<int>(bind::SaveResult::Saved));
		expect(result_of(save_answered(seams::DocumentSaveAnswer::Exists, "TWO"))).to_equal(static_cast<int>(bind::SaveResult::Exists));
		const std::optional<bind::SaveOutcome> failed = save_answered(seams::DocumentSaveAnswer::Failed, "THREE");
		expect(result_of(failed)).to_equal(static_cast<int>(bind::SaveResult::Failed));
	});

	it("reports SAME NAME as a failure with no error code: another synth in the song holds the slot", _ {
		Scope scope;
		(void)fx::add_session_synth(scope.song, "HELD");
		const std::optional<bind::SaveOutcome> refused = save_answered(seams::DocumentSaveAnswer::Saved, "HELD");
		expect(result_of(refused)).to_equal(static_cast<int>(bind::SaveResult::Failed));
		const bool has_error = refused.has_value() && refused->error.has_value();
		expect(has_error).to_be_false();
	});

	it("refuses a second save while one runs", _ {
		Scope scope;
		seams::set_document_save_calls({}); // a real save, which runs over later steps
		bind::PresetSave& port = deluge::gui::shell_host::preset_save();
		expect(port.save({.dir = "SYNTHS", .name = "RUNNING", .may_overwrite = false}).has_value()).to_be_true();
		expect(port.in_flight()).to_be_true();
		const auto second = port.save({.dir = "SYNTHS", .name = "SECOND", .may_overwrite = false});
		expect(second.has_value()).to_be_false();
		if (!second.has_value()) {
			expect(static_cast<int>(second.error())).to_equal(static_cast<int>(bind::SaveRefusal::InFlight));
		}
		for (int32_t i = 0; i < 10000 && documentSaver.inFlight(); ++i) {
			documentSaver.routine();
		}
		expect(result_of(port.take_outcome())).to_equal(static_cast<int>(bind::SaveResult::Saved));
		(void)deluge::io::unlink("SYNTHS/RUNNING.XML"); // the card stays as the other examples expect it
	});

	it("tells the browser a kit row's sound's name and path", _ {
		fx::SongFixture kit = fx::make_kit_song();
		Song* const saved = currentSong;
		fx::make_current(kit.song);
		SoundDrum* const drum = fx::add_drum<SoundDrum>(kit);
		deluge::edits::laneSettingFor(*drum, "name", deluge::serialization::Value::make_text(std::string{"KICK"}));
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			drum->set_path("SYNTHS/DRUMS");
		}
		NoteRow* const row = kit.clip->getNoteRowForDrum(drum);
		deluge::gui::shell_host::bind_preset_save({.kind = deluge::gui::save::DocumentKind::KitRow,
		                                           .output_type = OutputType::SYNTH,
		                                           .drum = drum,
		                                           .params = row != nullptr ? &row->paramManager : nullptr});
		bind::PresetSave& port = deluge::gui::shell_host::preset_save();
		expect(std::string{port.target_name()}).to_equal(std::string{"KICK"});
		expect(std::string{port.target_dir()}).to_equal(std::string{"SYNTHS/DRUMS"});
		fx::make_current(saved);
	});

	it("makes a folder, answering once and then no more", _ {
		Scope scope;
		bind::PresetSave& port = deluge::gui::shell_host::preset_save();
		expect(port.take_make_folder().has_value()).to_be_false();
		port.request_make_folder("SYNTHS/MADE");
		const auto made = port.take_make_folder(); // before boot the folder is made as it is asked for
		expect(made.has_value()).to_be_true();
		if (made.has_value()) {
			expect(made->has_value()).to_be_true();
		}
		expect(port.take_make_folder().has_value()).to_be_false();
		expect(deluge::io::Directory::open("SYNTHS/MADE").has_value()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(preset_save_port_spec, preset_save_port)
