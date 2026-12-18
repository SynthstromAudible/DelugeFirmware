/// @file
/// @brief The host's song-browser ports over the real loader, saver and preview reader, on
///        `tests/fixtures/card-song-browsers.card`. The scenes harness never finishes booting, so the preview is read
///        inline. The save's machine is the integration scenarios' to drive (this harness's song is not one a save can
///        serialise); here the saver's test seam answers each save, so what is checked is the port: the request it
///        hands the saver and the outcome it reads back from the saver's events.

#include "gui/ui/shell_host/song_browser_ports.h"
#include "model/song/song.h"
#include "storage/load/song_browser_seams.h"

#include <optional>
#include <string>
#include <string_view>

#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"

#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"
#include <expected>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;

namespace seams = deluge::gui::load::seams;

std::string g_saved_path;
bool g_overwrite = false;
seams::SongSaveAnswer g_answer = seams::SongSaveAnswer::Saved;

constexpr seams::SongBrowserCalls kSaver{
    .save_song =
        [](std::string_view path, bool may_overwrite, bool /*collect*/) {
	        g_saved_path = path;
	        g_overwrite = may_overwrite;
	        return g_answer;
        },
};

/// @brief The seam installed for one example, and taken out after it.
struct SaverSeam {
	SaverSeam() { seams::set_song_browser_calls(kSaver); }
	~SaverSeam() { seams::set_song_browser_calls({}); }
	SaverSeam(const SaverSeam&) = delete;
	SaverSeam& operator=(const SaverSeam&) = delete;
};

int result_of(const std::optional<bind::SaveOutcome>& out) {
	return out.has_value() ? static_cast<int>(out->result) : -1;
}

constexpr int kSaved = static_cast<int>(bind::SaveResult::Saved);
constexpr int kExists = static_cast<int>(bind::SaveResult::Exists);

} // namespace

// clang-format off
describe song_ports("the song browser ports", $ {
	it("reports no load in flight, and names the current song as the save browser opens on it", _ {
		expect(static_cast<int>(deluge::gui::shell_host::song_load().state())).to_equal(static_cast<int>(bind::LoadState::Idle));
		currentSong->setSongFullPath("SONGS/SONG001.XML");
		bind::SongSave& save = deluge::gui::shell_host::song_save();
		expect(std::string{save.song_dir()}).to_equal(std::string{"SONGS"});
		expect(std::string{save.song_name()}).to_equal(std::string{"SONG001"});
		expect(std::string{save.save_extension()}).to_equal(std::string{".json"});
	});

	it("reads a song's preview, and answers an error for a song that is not there", _ {
		bind::SongPreview& preview = deluge::gui::shell_host::song_preview();
		preview.request("SONGS/SONG001.XML");
		const auto read = preview.take();
		expect(read.has_value()).to_be_true();
		if (read.has_value()) {
			expect(read->has_value()).to_be_true();
		}
		expect(preview.take().has_value()).to_be_false();
		preview.request("SONGS/NOSUCH.XML");
		const auto missing = preview.take();
		expect(missing.has_value()).to_be_true();
		if (missing.has_value()) {
			expect(missing->has_value()).to_be_false();
		}
	});

	it("hands the saver the file the request names, and reads each answer back as the save's outcome", _ {
		SaverSeam seam;
		bind::SongSave& save = deluge::gui::shell_host::song_save();
		g_answer = seams::SongSaveAnswer::Saved;
		expect(save.save({.dir = "SONGS", .name = "SPECSAVE"}).has_value()).to_be_true();
		expect(g_saved_path).to_equal(std::string{"SONGS/SPECSAVE.json"});
		expect(g_overwrite).to_be_false();
		expect(result_of(save.take_outcome())).to_equal(kSaved);
		expect(save.take_outcome().has_value()).to_be_false();

		g_answer = seams::SongSaveAnswer::Exists;
		expect(save.save({.dir = "SONGS", .name = "SPECSAVE"}).has_value()).to_be_true();
		expect(result_of(save.take_outcome())).to_equal(kExists);

		g_answer = seams::SongSaveAnswer::Saved;
		expect(save.save({.dir = "SONGS", .name = "SPECSAVE", .may_overwrite = true}).has_value()).to_be_true();
		expect(g_overwrite).to_be_true();
		expect(result_of(save.take_outcome())).to_equal(kSaved);

		g_answer = seams::SongSaveAnswer::Failed;
		expect(save.save({.dir = "SONGS", .name = "SPECSAVE"}).has_value()).to_be_true();
		const std::optional<bind::SaveOutcome> failed = save.take_outcome();
		expect(result_of(failed)).to_equal(static_cast<int>(bind::SaveResult::Failed));
		if (failed.has_value()) {
			expect(failed->error.has_value()).to_be_true();
		}
	});
});
// clang-format on

DELUGE_SPEC(song_ports_spec, song_ports)
