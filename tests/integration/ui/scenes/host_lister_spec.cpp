/// @file
/// @brief The host lister against legacy's catalogue on the same card: the same entries in the same order for each
///        kind and step, the default folder fallen back to and made, BY_PATH present and missing, UP_LEVEL at the top,
///        a request replaced and dropped. On `tests/fixtures/card-pattern.card`, with a folder each example writes;
///        specs never finish booting, so each open is direct and the listing lands on its first poll.

#include "support/pattern_card.h"

#include "gui/ui/shell_host/listing_kinds.h"
#include "gui/ui/shell_host/shell_host.h"
#include "io/file.hpp"
#include "storage/file_catalogue.h"
#include "storage/file_item.h"
#include "ui/scenes/bind/ports/lister.h"

#include "cppspec.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace host = deluge::gui::shell_host;
namespace fx = deluge::ui::scenes::spec;

/// The folder the examples list, rewritten by each.
constexpr std::string_view kDir = "LISTER";

/// @brief An empty document at @p path.
void touch(const std::string& path) {
	fx::write_document(path, [](Serializer&) {});
}

/// @brief Write `LISTER`: files of each kind, a folder named as a file, another folder, a dot-file and a stranger.
void write_folder() {
	(void)deluge::io::mkdir(std::string{kDir});
	fx::empty_folder(kDir);
	for (const char* name :
	     {"SONG002.XML", "song000.XML", "B.XML", "C4.WAV", "a3.WAV", "BANK.SYX", "NOTE.TXT", ".HIDDEN.XML"}) {
		touch(std::format("{}/{}", kDir, name));
	}
	(void)deluge::io::mkdir(std::format("{}/B", kDir));
	(void)deluge::io::mkdir(std::format("{}/SUB", kDir));
	touch(std::format("{}/SUB/INNER.XML", kDir));
}

/// @return Legacy's catalogue's entries for @p spec's folder, a folder's marked with `/`; or its error as `!<code>`.
/// The
///        reference: the read, sort and duplicate pass legacy's browsers list with, over a folder smaller than its
///        window.
std::vector<std::string> through_catalogue(const bind::ListingSpec& spec) {
	using deluge::storage::FileCatalogue;
	FileCatalogue::currentDir = spec.path;
	const Error error = FileCatalogue::readFileItemsForFolder(
	    nullptr, spec.allow_folders, host::extensions_of(spec.kinds), nullptr, FILE_ITEMS_MAX_NUM_ELEMENTS,
	    CATALOG_SEARCH_RIGHT, spec.interpret_note_names);
	std::vector<std::string> out;
	if (error != Error::NONE) {
		out.emplace_back(std::format("!{}", static_cast<int>(error)));
		return out;
	}
	FileCatalogue::sortFileItems(spec.interpret_note_names);
	if (!spec.allow_folders_sharing_name_with_file) {
		FileCatalogue::deleteFolderAndDuplicateItems(Availability::ANY);
	}
	for (const FileItem& item : FileCatalogue::fileItems) {
		out.emplace_back(item.filename + (item.isFolder ? "/" : ""));
	}
	FileCatalogue::emptyFileItems();
	return out;
}

/// @return The lister's entries for @p spec, as `through_catalogue` spells them; @p outcome gets its outcome.
std::vector<std::string> through_lister(const bind::ListingSpec& spec, bind::ListingOutcome* outcome = nullptr,
                                        std::string* dir = nullptr) {
	bind::Lister& l = host::lister();
	l.request(spec);
	bind::ListerPoll p = l.poll();
	for (int i = 0; i < 4 && p == bind::ListerPoll::Waiting; ++i) {
		p = l.poll(); // the default folder's stages
	}
	if (outcome != nullptr) {
		*outcome = l.outcome();
	}
	std::vector<std::string> out;
	if (p == bind::ListerPoll::Failed) {
		out.emplace_back(std::format("!{}", l.outcome().error.value_or(0)));
		return out;
	}
	const bind::FolderListing listing = l.take();
	if (dir != nullptr) {
		*dir = std::string{listing.dir()};
	}
	for (std::size_t i = 0; i < listing.size(); ++i) {
		out.emplace_back(std::string{listing.at(i)->name} + (listing.at(i)->folder ? "/" : ""));
	}
	return out;
}

bind::ListingSpec open_of(std::string path, bind::FileKinds kinds) {
	bind::ListingSpec s;
	s.step = bind::ListingStep::OPEN;
	s.path = std::move(path);
	s.kinds = kinds;
	return s;
}

} // namespace

// clang-format off
describe host_lister("the host lister", $ {
	before_each([] { write_folder(); });

	it("lists XML files and folders as the catalogue does, dropping the folder named as a file", _ {
		const bind::ListingSpec spec = open_of(std::string{kDir}, bind::FileKinds::XML);
		expect(through_lister(spec)).to_equal(through_catalogue(spec));
		expect(through_lister(spec)).to_equal(std::vector<std::string>{"B.XML", "song000.XML", "SONG002.XML", "SUB/"});
	});

	it("keeps the folder named as a file when the browser allows it, as the catalogue does", _ {
		bind::ListingSpec spec = open_of(std::string{kDir}, bind::FileKinds::XML);
		spec.allow_folders_sharing_name_with_file = true;
		expect(through_lister(spec)).to_equal(through_catalogue(spec));
	});

	it("lists audio files in note order when asked, as the catalogue does", _ {
		bind::ListingSpec spec = open_of(std::string{kDir}, bind::FileKinds::AUDIO);
		spec.interpret_note_names = true;
		expect(through_lister(spec)).to_equal(through_catalogue(spec));
		spec.interpret_note_names = false;
		expect(through_lister(spec)).to_equal(through_catalogue(spec));
	});

	it("lists SysEx banks, and no folders when they are not wanted, as the catalogue does", _ {
		bind::ListingSpec spec = open_of(std::string{kDir}, bind::FileKinds::SYX);
		spec.allow_folders = false;
		expect(through_lister(spec)).to_equal(through_catalogue(spec));
		expect(through_lister(spec)).to_equal(std::vector<std::string>{"BANK.SYX"});
	});

	it("goes into a folder below the one it is in", _ {
		bind::ListingSpec spec;
		spec.step = bind::ListingStep::INTO_FOLDER;
		spec.base_dir = std::string{kDir};
		spec.path = "SUB";
		std::string dir;
		expect(through_lister(spec, nullptr, &dir)).to_equal(std::vector<std::string>{"INNER.XML"});
		expect(dir).to_equal(std::format("{}/SUB", kDir));
	});

	it("goes up a level, naming the folder left, and refuses at the top", _ {
		bind::ListingSpec spec;
		spec.step = bind::ListingStep::UP_LEVEL;
		spec.base_dir = std::format("{}/SUB", kDir);
		bind::ListingOutcome out;
		std::string dir;
		expect(through_lister(spec, &out, &dir).empty()).to_be_false();
		expect(out.entered_text).to_equal(std::string{"SUB"});
		expect(dir).to_equal(std::string{kDir});
		spec.base_dir = std::string{kDir};
		expect(through_lister(spec)).to_equal(
		    std::vector<std::string>{std::format("!{}", static_cast<int>(Error::NO_FURTHER_DIRECTORY_LEVELS_TO_GO_UP))});
	});

	it("lists the folder holding a file by its path, naming the file", _ {
		bind::ListingSpec spec;
		spec.step = bind::ListingStep::BY_PATH;
		spec.path = std::format("{}/B.XML", kDir);
		bind::ListingOutcome out;
		std::string dir;
		expect(through_lister(spec, &out, &dir).size()).to_equal(std::size_t{4});
		expect(out.entered_text).to_equal(std::string{"B.XML"});
		expect(dir).to_equal(std::string{kDir});
	});

	it("fails a path to a file that is not there, or in a folder that is not, as FILE_NOT_FOUND", _ {
		const std::vector<std::string> missing{std::format("!{}", static_cast<int>(Error::FILE_NOT_FOUND))};
		bind::ListingSpec spec;
		spec.step = bind::ListingStep::BY_PATH;
		spec.default_dir = std::string{kDir};
		spec.path = std::format("{}/NOT_THERE.XML", kDir);
		expect(through_lister(spec)).to_equal(missing);
		spec.path = "NO_SUCH_FOLDER/B.XML";
		expect(through_lister(spec)).to_equal(missing);
	});

	it("falls back to the default folder when the one asked for is missing", _ {
		bind::ListingSpec spec = open_of("NO_SUCH_FOLDER", bind::FileKinds::XML);
		spec.default_dir = std::string{kDir};
		std::string dir;
		expect(through_lister(spec, nullptr, &dir)).to_equal(through_catalogue(open_of(std::string{kDir}, bind::FileKinds::XML)));
		expect(dir).to_equal(std::string{kDir});
	});

	it("makes the default folder when it is missing too, and lists it empty", _ {
		const std::string made = std::format("{}/MADE", kDir);
		bind::ListingSpec spec = open_of("NO_SUCH_FOLDER", bind::FileKinds::XML);
		spec.default_dir = made;
		std::string dir;
		expect(through_lister(spec, nullptr, &dir).empty()).to_be_true();
		expect(dir).to_equal(made);
		expect(deluge::io::Directory::open(made).has_value()).to_be_true();
	});

	it("reports a missing folder with no default as FOLDER_DOESNT_EXIST", _ {
		expect(through_lister(open_of("NO_SUCH_FOLDER", bind::FileKinds::XML)))
		    .to_equal(std::vector<std::string>{std::format("!{}", static_cast<int>(Error::FOLDER_DOESNT_EXIST))});
	});

	it("lists the folder it is in again on a reload", _ {
		bind::ListingSpec spec;
		spec.step = bind::ListingStep::RELOAD;
		spec.base_dir = std::string{kDir};
		expect(through_lister(spec)).to_equal(through_catalogue(open_of(std::string{kDir}, bind::FileKinds::XML)));
	});

	it("answers Idle with nothing asked, and after a request is dropped", _ {
		bind::Lister& l = host::lister();
		l.drop();
		expect(static_cast<int>(l.poll())).to_equal(static_cast<int>(bind::ListerPoll::Idle));
		l.request(open_of(std::string{kDir}, bind::FileKinds::XML));
		l.drop();
		expect(static_cast<int>(l.poll())).to_equal(static_cast<int>(bind::ListerPoll::Idle));
	});

	it("shows every file name it passes to the observer, folders not", _ {
		struct Names final : bind::NameObserver {
			std::vector<std::string> seen;
			void restart() override { seen.clear(); }
			void observe(std::string_view n) override { seen.emplace_back(n); }
		} names;
		bind::ListingSpec spec = open_of(std::string{kDir}, bind::FileKinds::XML);
		spec.observer = &names;
		(void)through_lister(spec);
		expect(names.seen.size()).to_equal(std::size_t{3});
	});
});
// clang-format on

DELUGE_SPEC(host_lister_spec, host_lister)
