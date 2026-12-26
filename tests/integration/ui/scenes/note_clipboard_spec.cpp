/// @file
/// @brief `bind::NoteClipboard` and the pattern files: the host's clipboard on the live instrument clip view's synth
///        song, each copy's and paste's notes, popups and undo step asserted on literal values that `main`'s
///        `InstrumentClipView` gave for the same gestures; the pattern file written
///        compared byte for byte with the one `main` wrote, and read back over the window, on top, in its own width
///        (the clip shortened or lengthened to it), onto a kit's selected drum alone, and as a preview; a kit's rows
///        pasted each onto its own; the automation view's editor's clipboard; and the clip view's gestures asserted
///        to reach the port through a recording fake. A paste over a window away from the view's scroll is the port's
///        own (main pasted only over the shown window), asserted on the notes' arithmetic. On
///        `tests/fixtures/card-pattern.card`.
///
/// The synth song's rows r1, r2 and r3 are pitches 62, 65 and 69 on pad rows 1, 3 and 5, a square 24 ticks and the
/// clip 384 long: r1 has notes at 48, 72 and 336, r2 at 120 and 288, r3 at 216, each a square long.

#include "definitions_cxx.hpp"
#include "libdeluge/file_io.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/action/action_type.h"
#include "project/param_address.h"
#include "support/pattern_card.h"
#include "support/popup_capture.h"

#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/automation_edits.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "io/file.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "support/clip_note_rig.h"
#include "support/lane_values.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "ui/shell/profile.h"

#include "definitions_cxx.hpp"
#include "modulation/action/action_type.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include <expected>
#include <span>

#include "storage/load/pattern_io.h"
#include "ui/scenes/services/clipboard_notices.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace fx = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
namespace host = deluge::gui::shell_host;
using cn::Steps;
using deluge::ui::scenes::spec::RecordingNoteClipboard;
using deluge::ui::shell::ButtonId;

namespace {

/// @brief The synth song's notes before any paste.
constexpr const char* kSynthNotes = "62:48+24@60 62:72+24@60 62:336+24@60 65:120+24@80 65:288+24@80 69:216+24@100";

/// @brief The undo step types the clipboard files, as numbers.
const std::optional<int32_t> kNotesPaste{static_cast<int32_t>(ActionType::NOTES_PASTE)};
const std::optional<int32_t> kAutomationPaste{static_cast<int32_t>(ActionType::AUTOMATION_PASTE)};

/// @return The newest undo step's type, as a number; none for an empty log.
std::optional<int32_t> newest_step_type() {
	const Action* newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr ? std::optional{static_cast<int32_t>(newest->type)} : std::nullopt;
}

/// @return [@p start, @p end) of the current clip.
bind::ClipWindow window(int32_t start, int32_t end) {
	return {.clip = {.clip_id = getCurrentInstrumentClip()->id()}, .start = start, .end = end};
}

/// @return The current clip's notes, `pitch:pos+length@velocity`.
std::string notes() {
	return fx::notes_of(getCurrentInstrumentClip());
}

/// @return The nodes of the lane of the param on gold knob @p knob, `pos=value`; `-` for none.
std::string lane(int32_t knob) {
	const std::optional<deluge::project::ParamAddress> address = deluge::gui::ui::root_knobs::knob_address(knob);
	if (!address) {
		return "no param";
	}
	const std::optional<deluge::bridge::LaneTarget> found = deluge::bridge::lane_following_take(*currentSong, *address);
	const deluge::project::DocAutoParam* doc =
	    found && found->auto_param != nullptr ? deluge::bridge::doc_of(*found) : nullptr;
	if (doc == nullptr) {
		return "no lane";
	}
	std::string out;
	for (const auto& node : deluge::test::resolved_nodes(*doc)) {
		out += std::format("{}{}={}", out.empty() ? "" : " ", node.pos, node.value);
	}
	return out.empty() ? "-" : out;
}

/// @brief The low-pass frequency's lane on the synth song as `KnobRun::paint_frequency` paints it.
constexpr const char* kLpfLane = "45=268435456 48=905969664 72=268435456 141=268435456 144=-905969664 168=268435456 "
                                 "237=268435456 240=1543503872 264=268435456";
/// @brief The resonance's lane once the frequency's [0, 384) is pasted onto its [0, 192).
constexpr const char* kResonancePasted =
    "0=268435456 23=268435456 24=905969664 36=268435456 71=268435456 72=-905969664 84=268435456 119=268435456 "
    "120=1543503872 132=268435456 192=-1577058304 383=-1577058304";

/// @brief The synth song on the live clip views as the differential drives them, a mod button and a gold knob's push
///        routed as the button routine routes them, the popups recorded.
struct KnobRun {
	ne::Rig rig{ne::SongKind::SYNTH};
	cn::LiveSide live{rig};
	uint32_t at_ms = 0;
	std::optional<fx::PopupCapture> capture;

	KnobRun() {
		live.enter();
		capture.emplace();
	}
	/// @brief @p steps fed, each 20 ms after the one before, a frame read after each.
	void feed(const Steps& steps) {
		for (const diff::Step& step : steps.s) {
			at_ms += 20;
			live.feed(step, at_ms);
			at_ms += step.wait_ms;
			(void)live.frame(at_ms);
		}
	}
	/// @brief The low-pass frequency painted on three pads of the automation view's editor, then back in the clip
	///        view with MOD 1 selected: the frequency on the upper gold knob (1), the resonance on the lower (0).
	void paint_frequency() {
		feed(Steps{}
		         .tap(ButtonId::Clip)
		         .pad(8, 7)
		         .pad(2, 5)
		         .pad(6, 2)
		         .pad(10, 6)
		         .tap(ButtonId::Clip)
		         .tap(ButtonId::Mod1));
		(void)popups();
	}
	/// @return The popups seen since the last call.
	[[nodiscard]] std::vector<std::string> popups() {
		std::vector<std::string> out = capture->seen();
		capture->clear();
		return out;
	}
};

/// @brief The instrument clip scene's clipboard gestures sent to @p fake while it lives.
struct Routed {
	deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	explicit Routed(RecordingNoteClipboard& fake) {
		ports.note_clipboard = &fake;
		host::route_note_clipboard(&fake); // the gold knobs' pushes reach the clipboard through the host's routing
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	~Routed() {
		host::route_note_clipboard(nullptr);
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&deluge::gui::shell_host::host_ports());
	}
	Routed(const Routed&) = delete;
	Routed& operator=(const Routed&) = delete;
};

/// @return Every byte of the card file @p path.
std::string file_bytes(const char* path) {
	auto file = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!file.has_value()) {
		return "no file";
	}
	std::string out;
	std::array<std::byte, 512> buffer{};
	for (;;) {
		const auto got = file->read(buffer);
		if (!got.has_value() || got->empty()) {
			break;
		}
		for (const std::byte b : *got) {
			out.push_back(static_cast<char>(b));
		}
	}
	return out;
}

/// @brief The pattern file `main` writes for a synth clip's whole screen at a square of 24 ticks, holding a note of
///        24 ticks on pitch 60 at 0 and one of 12 on pitch 64 at 48, both new notes at velocity 64 (default lift,
///        always playing): `pattern_card.h`'s PAT000.
constexpr const char* kPat000Bytes = "<pattern>\n"
                                     "\t<attributes\n"
                                     "\t\tpatternVersion=\"0.0.1\"\n"
                                     "\t\tscreenWidth=\"384\"\n"
                                     "\t\tscaleType=\"0\"\n"
                                     "\t\tyNoteOfBottomRow=\"60\" />\n"
                                     "\t<noteRows>\n"
                                     "\t\t<noteRow\n"
                                     "\t\t\tnumNotes=\"1\"\n"
                                     "\t\t\tyNote=\"60\"\n"
                                     "\t\t\tyDisplay=\"0\"\n"
                                     "\t\t\tnoteDataWithSplitProb=\"0x0000000000000018404014000000\" />\n"
                                     "\t\t<noteRow\n"
                                     "\t\t\tnumNotes=\"1\"\n"
                                     "\t\t\tyNote=\"64\"\n"
                                     "\t\t\tyDisplay=\"2\"\n"
                                     "\t\t\tnoteDataWithSplitProb=\"0x000000300000000C404014000000\" />\n"
                                     "\t</noteRows>\n"
                                     "</pattern>\n";

/// @brief The pattern card written; the song current before put back after.
struct PatternScope {
	Song* const saved = currentSong;
	std::optional<fx::SongFixture> synth;

	PatternScope() { fx::write_card(); }
	~PatternScope() {
		actionLogger.deleteAllLogs();
		nullifyUIs();
		fx::make_current(saved);
	}
	PatternScope(const PatternScope&) = delete;
	PatternScope& operator=(const PatternScope&) = delete;

	/// @brief A fresh synth song over the clip view at a square of @p zoom ticks, with no undo steps.
	InstrumentClip& fresh(uint32_t zoom) {
		synth.emplace(fx::make_synth_song());
		fx::make_current(synth->song);
		setRootUILowLevel(&instrumentClipRootView());
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
		actionLogger.deleteAllLogs();
		return *synth->clip;
	}
};

/// @return The open pattern document read over the clip view's shown window as @p paste says, through the read the
///         pattern loader makes, which also says what it pasted: the read's error.
Error read_as_loader(const host::PatternPaste& paste) {
	return deluge::storage::load::pattern_io().read(*activeDeserializer, paste.overwrite, paste.no_scaling,
	                                                paste.preview_only, paste.selected_drum_only);
}

/// @return PAT001 read into a synth clip holding notes of its own (pitch 62 at 12, pitch 60 at 300) at a square of
///         @p zoom ticks, pasted as @p paste says: the read's error, the clip's notes, the undo steps and the newest's
///         type, the zoom and the clip's length after.
std::string read_pat001(PatternScope& scope, uint32_t zoom, host::PatternPaste paste) {
	InstrumentClip& clip = scope.fresh(zoom);
	fx::add_note(&clip, 62, fx::kOwnNotePos, 12);
	fx::add_note(&clip, 60, 300, 12);
	if (StorageManager::openDocumentSynchronously("PATTERNS/MELODIC/PAT001.XML", "pattern", "") != Error::NONE) {
		return "not opened";
	}
	const Error error = read_as_loader(paste);
	(void)activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	return std::format("{} | {} | {} {} | z{} len{}", static_cast<int32_t>(error), fx::notes_of(&clip),
	                   ne::undo_steps(), newest_step_type().value_or(-1),
	                   currentSong->persistentView.xZoom[NAVIGATION_CLIP], clip.loopLength());
}

/// @return The current clip's notes, the undo steps, the newest's type and whether it is open for more, the zoom and
///         the clip's length, and the popups @p run saw since the last read.
std::string clip_state(ne::TwinRun& run) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const Action* newest = actionLogger.firstAction[BEFORE];
	std::string popups;
	for (const std::string& popup : run.popups()) {
		popups += "[" + popup + "]";
	}
	return std::format("{} | {} {} open{} | z{} len{} | {}", fx::notes_of(clip), ne::undo_steps(),
	                   newest_step_type().value_or(-1), newest != nullptr ? int32_t{newest->openForAdditions} : -1,
	                   currentSong->persistentView.xZoom[NAVIGATION_CLIP], clip->loopLength(), popups);
}

/// @brief Set the clip view's square to @p zoom ticks, so its shown window is [0, 16 * @p zoom).
void zoom_to(uint32_t zoom) {
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
}

/// @brief The clip view's shown window written as the pattern file @p path: its selected drum's row alone with
///        @p selected_drum_only.
void write_shown(const std::string& path, bool selected_drum_only) {
	fx::write_document(path, [selected_drum_only](Serializer& w) {
		(void)host::write_pattern(w, host::shown_clip_window(), selected_drum_only);
	});
}

/// @return The pattern file @p path read over the clip view's shown window as @p paste says, and the read's error.
int32_t read_shown(const char* path, host::PatternPaste paste) {
	if (StorageManager::openDocumentSynchronously(path, "pattern", "") != Error::NONE) {
		return -1;
	}
	const Error error = read_as_loader(paste);
	(void)activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	return static_cast<int32_t>(error);
}

/// @brief Write @p text as the card file @p path, replacing one there.
void write_text(const std::string& path, std::string_view text) {
	auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
	if (!file.has_value()) {
		return;
	}
	(void)file->write(std::as_bytes(std::span{text}));
	(void)file->close();
}

/// @return A pattern file of one row, on pitch 64, of @p count notes whose hex note data is @p note_data, read over the
///         synth song's clip at a square of 24 ticks with overwrite: the read's error and the clip's notes after.
std::string read_note_data(std::string_view note_data, int32_t count) {
	PatternScope scope;
	InstrumentClip& clip = scope.fresh(24);
	const std::string path = std::format("{}/T22HEX.XML", fx::kMelodic);
	write_text(path, std::format("<pattern>\n"
	                             "\t<attributes\n"
	                             "\t\tpatternVersion=\"0.0.1\"\n"
	                             "\t\tscreenWidth=\"384\"\n"
	                             "\t\tscaleType=\"0\"\n"
	                             "\t\tyNoteOfBottomRow=\"60\" />\n"
	                             "\t<noteRows>\n"
	                             "\t\t<noteRow\n"
	                             "\t\t\tnumNotes=\"{}\"\n"
	                             "\t\t\tyNote=\"64\"\n"
	                             "\t\t\tyDisplay=\"2\"\n"
	                             "\t\t\tnoteDataWithSplitProb=\"{}\" />\n"
	                             "\t</noteRows>\n"
	                             "</pattern>\n",
	                             count, note_data));
	if (StorageManager::openDocumentSynchronously(path.c_str(), "pattern", "") != Error::NONE) {
		return "not opened";
	}
	const Error error = read_as_loader({.overwrite = true});
	(void)activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	return std::format("{} | {}", static_cast<int32_t>(error), fx::notes_of(&clip));
}

/// @return Each top-level tag of the document @p body read as a hex value, -1 where it is not one: `name=value`, in
///         file order.
std::string read_hex_tags(std::string_view body) {
	const PatternScope scope;
	const std::string path = std::format("{}/T22HEXV.XML", fx::kMelodic);
	write_text(path, std::format("<pattern>\n{}</pattern>\n", body));
	if (StorageManager::openDocumentSynchronously(path.c_str(), "pattern", "") != Error::NONE) {
		return "not opened";
	}
	std::string out;
	char const* tag = nullptr;
	while (*(tag = activeDeserializer->readNextTagOrAttributeName())) {
		const std::string name{tag};
		out += std::format("{}{}={}", out.empty() ? "" : " ", name, activeDeserializer->readTagOrAttributeValueHex(-1));
		activeDeserializer->exitTag(name.c_str());
	}
	(void)activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	return out;
}

/// @brief The host's clipboard as a scene uses it: each copy and paste then says what it did, through the scenes'
///        presenter.
struct SayingClipboard {
	bind::NoteClipboard& clipboard;
	bind::CopyResult copy_notes(bind::ClipWindow w, bool selected_drum_only) {
		const bind::CopyResult r = clipboard.copy_notes(w, selected_drum_only);
		deluge::ui::scenes::services::show_copy(r, deluge::ui::scenes::services::ClipboardWhat::Notes);
		return r;
	}
	bind::PasteResult paste_notes(bind::ClipWindow w, bool overwrite) {
		const bind::PasteResult r = clipboard.paste_notes(w, overwrite);
		deluge::ui::scenes::services::show_paste(r, deluge::ui::scenes::services::ClipboardWhat::Notes);
		return r;
	}
	bind::CopyResult copy_automation(bind::ClipWindow w, uint8_t mod_encoder) {
		const bind::CopyResult r = clipboard.copy_automation(w, mod_encoder);
		deluge::ui::scenes::services::show_copy(r, deluge::ui::scenes::services::ClipboardWhat::Automation);
		return r;
	}
	bind::PasteResult paste_automation(bind::ClipWindow w, uint8_t mod_encoder) {
		const bind::PasteResult r = clipboard.paste_automation(w, mod_encoder);
		deluge::ui::scenes::services::show_paste(r, deluge::ui::scenes::services::ClipboardWhat::Automation);
		return r;
	}
	[[nodiscard]] bool holds_notes() const { return clipboard.holds_notes(); }
	[[nodiscard]] bool holds_automation() const { return clipboard.holds_automation(); }
};

/// @return The drum on the current kit clip's row @p index.
Drum* drum_on_row(int32_t index) {
	return getCurrentInstrumentClip()->noteRows[index].drum;
}

} // namespace

// clang-format off
describe note_clipboard_group("scenes::bind NoteClipboard, the host's clipboard and pattern files", $ {
	it("copies a window's notes and pastes them over one twice as wide, scaled to it, in one step undo takes away", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		expect(clipboard.copy_notes(window(0, 192), false)).to_equal(bind::CopyResult::Copied);
		expect(clipboard.holds_notes()).to_be_true();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes copied"});

		expect(clipboard.paste_notes(window(0, 384), true)).to_equal(bind::PasteResult::Pasted);
		// Each note's position and length doubled; the window cleared first, r1's last note and r3's with it
		expect(notes()).to_equal(std::string{"62:96+48@60 62:144+48@60 65:240+48@80"});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes pasted"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNotesPaste);

		(void)actionLogger.undo();
		expect(notes()).to_equal(std::string{kSynthNotes});
	});

	it("takes back a paste over half the window it was copied from, scaled to it, with one undo", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		expect(clipboard.copy_notes(window(0, 192), false)).to_equal(bind::CopyResult::Copied);
		actionLogger.deleteAllLogs();
		expect(clipboard.paste_notes(window(0, 96), true)).to_equal(bind::PasteResult::Pasted);
		const std::string pasted = notes();
		expect(ne::undo_steps()).to_equal(1);

		actionLogger.revert(BEFORE, false, false);
		expect(notes()).to_equal(std::string{kSynthNotes});
		actionLogger.revert(AFTER, false, false);
		expect(notes()).to_equal(pasted);
	});

	it("pastes on top of the window's notes without overwriting", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		expect(clipboard.copy_notes(window(0, 96), false)).to_equal(bind::CopyResult::Copied);
		expect(clipboard.paste_notes(window(0, 192), false)).to_equal(bind::PasteResult::Pasted);
		expect(notes()).to_equal(std::string{
		    "62:48+24@60 62:72+24@60 62:96+48@60 62:144+48@60 62:336+24@60 65:120+24@80 65:288+24@80 69:216+24@100"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNotesPaste);
		(void)actionLogger.undo();
		expect(notes()).to_equal(std::string{kSynthNotes});
	});

	it("pastes nothing and files no step with nothing copied", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		// A window with no notes copies no rows, and says it copied
		expect(clipboard.copy_notes(window(0, 16), false)).to_equal(bind::CopyResult::Copied);
		expect(clipboard.holds_notes()).to_be_false();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes copied"});

		expect(clipboard.paste_notes(window(0, 384), true)).to_equal(bind::PasteResult::NothingToPaste);
		expect(notes()).to_equal(std::string{kSynthNotes});
		expect(run.popups()).to_equal(std::vector<std::string>{});
		expect(ne::undo_steps()).to_equal(0);
	});

	it("copies the upper gold knob's automation and pastes it onto the lower's over half the window", _ {
		KnobRun run;
		run.paint_frequency();
		expect(lane(1)).to_equal(std::string{kLpfLane});
		expect(lane(0)).to_equal(std::string{"-"});
		const int32_t painted = ne::undo_steps();
		SayingClipboard clipboard{host::note_clipboard()};

		expect(clipboard.copy_automation(window(0, 384), 1)).to_equal(bind::CopyResult::Copied);
		expect(clipboard.holds_automation()).to_be_true();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation copied"});

		expect(clipboard.paste_automation(window(0, 192), 0)).to_equal(bind::PasteResult::Pasted);
		expect(lane(0)).to_equal(std::string{kResonancePasted});
		expect(lane(1)).to_equal(std::string{kLpfLane});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation pasted"});
		expect(ne::undo_steps()).to_equal(painted + 1);
		expect(newest_step_type()).to_equal(kAutomationPaste);

		(void)actionLogger.undo();
		expect(lane(0)).to_equal(std::string{"-"});
	});

	// #5425's f751ab258: the clip view scrolls past the clip's end to a longer row's page too; the knobs' paste there
	// pastes nothing, leaving no node past the end, and says so
	it("PastingInTheClipViewOnAPagePastTheClipsEndPastesNothing", _ {
		KnobRun run;
		run.paint_frequency();
		SayingClipboard clipboard{host::note_clipboard()};
		expect(clipboard.copy_automation(window(0, 384), 1)).to_equal(bind::CopyResult::Copied);
		(void)run.popups();
		getCurrentInstrumentClip()->setLoopLength(360);
		const std::string before = lane(1);
		const int32_t steps = ne::undo_steps();
		expect(clipboard.paste_automation(window(384, 768), 1)).to_equal(bind::PasteResult::Refused);
		expect(std::tuple{lane(1), ne::undo_steps()}).to_equal(std::tuple{before, steps});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Can't paste automation"});
	});

	it("keeps the automation editor's clipboard its own: the knobs' copy does not reach its paste", _ {
		KnobRun run;
		run.paint_frequency();
		const std::optional<deluge::project::ParamAddress> frequency = deluge::gui::ui::root_knobs::knob_address(1);
		const std::optional<deluge::project::ParamAddress> resonance = deluge::gui::ui::root_knobs::knob_address(0);

		// The editor's windows: 16 columns of 24 ticks (0 to 384) and of 12 (0 to 192).
		constexpr deluge::ui::scenes::bind::LaneWindow kWhole{.x_scroll = 0, .x_zoom = 24};
		constexpr deluge::ui::scenes::bind::LaneWindow kHalf{.x_scroll = 0, .x_zoom = 12};
		deluge::ui::scenes::bind::AutomationEdits& editor = host::automation_edits();
		// Each of the editor's answers said as the automation view says it.
		const auto said_copy = [](bind::CopyResult r) {
			deluge::ui::scenes::services::show_copy(r, deluge::ui::scenes::services::ClipboardWhat::Automation);
			return r;
		};
		const auto said_paste = [](bind::PasteResult r) {
			deluge::ui::scenes::services::show_paste(r, deluge::ui::scenes::services::ClipboardWhat::Automation);
			return r;
		};

		expect(said_copy(editor.copy(*resonance, kWhole))).to_equal(bind::CopyResult::NothingToCopy);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: No automation to copy"});
		expect(SayingClipboard{host::note_clipboard()}.copy_automation(window(0, 384), 1)).to_equal(bind::CopyResult::Copied);
		(void)run.popups();
		expect(said_paste(editor.paste(*resonance, kHalf))).to_equal(bind::PasteResult::NothingToPaste);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: No automation to paste"});
		expect(lane(0)).to_equal(std::string{"-"});

		expect(said_copy(editor.copy(*frequency, kWhole))).to_equal(bind::CopyResult::Copied);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation copied"});
		expect(said_paste(editor.paste(*resonance, kHalf))).to_equal(bind::PasteResult::Pasted);
		expect(lane(0)).to_equal(std::string{kResonancePasted});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation pasted"});
		expect(newest_step_type()).to_equal(kAutomationPaste);
	});

	it("writes the clip's window as the pattern file main writes, byte for byte", _ {
		PatternScope scope;
		InstrumentClip& clip = scope.fresh(24);
		fx::add_note(&clip, 60, 0, 24);
		fx::add_note(&clip, 64, 48, 12);

		fx::write_document("PATTERNS/MELODIC/WRITTEN.XML", [](Serializer& w) {
			(void)host::write_pattern(w, host::shown_clip_window(), false);
		});

		expect(file_bytes("PATTERNS/MELODIC/WRITTEN.XML")).to_equal(std::string{kPat000Bytes});
		expect(file_bytes("PATTERNS/MELODIC/PAT000.XML")).to_equal(std::string{kPat000Bytes});
	});

	it("reads a pattern file over the window, scaled to it, in one pattern paste step", _ {
		PatternScope scope;
		expect(read_pat001(scope, 24, {.overwrite = true}))
		    .to_equal(std::string{"0 | 60:24+24@64 64:72+12@64 | 1 14 | z24 len384"});
	});

	it("reads a pattern file on top of the clip's notes without overwriting", _ {
		PatternScope scope;
		expect(read_pat001(scope, 24, {.overwrite = false}))
		    .to_equal(std::string{"0 | 60:24+24@64 60:300+12@64 62:12+12@64 64:72+12@64 | 1 14 | z24 len384"});
	});

	it("reads a pattern file in its own width, the view zoomed out to show it", _ {
		PatternScope scope;
		expect(read_pat001(scope, 12, {.overwrite = true, .no_scaling = true}))
		    .to_equal(std::string{"0 | 60:24+24@64 64:72+12@64 | 1 14 | z24 len384"});
	});

	it("pastes over a window that does not start at the view's scroll, from the window's start", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		expect(clipboard.copy_notes(window(0, 96), false)).to_equal(bind::CopyResult::Copied);
		expect(clipboard.paste_notes(window(192, 288), true)).to_equal(bind::PasteResult::Pasted);
		// r1's 48 and 72 land at 192 + 48 and 192 + 72; r3's 216, inside the window, is cleared
		expect(notes()).to_equal(std::string{
		    "62:48+24@60 62:72+24@60 62:240+24@60 62:264+24@60 62:336+24@60 65:120+24@80 65:288+24@80"});
	});

	it("pastes a kit's rows each onto its own row, scaled to the window", _ {
		fx::write_card();
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		SayingClipboard clipboard{host::note_clipboard()};

		zoom_to(12);
		expect(clipboard.copy_notes(host::shown_clip_window(), false)).to_equal(bind::CopyResult::Copied);
		zoom_to(24);
		expect(clipboard.paste_notes(host::shown_clip_window(), true)).to_equal(bind::PasteResult::Pasted);
		expect(clip_state(run))
		    .to_equal(std::string{"-32768:96+48@60 -32768:144+48@60 -32768:240+48@80 | 1 13 open1 | z24 len384 | "
		                          "[popup: Notes copied][popup: Notes pasted]"});
	});

	it("reads a drum's pattern onto the selected drum's row alone, that row's window cleared first", _ {
		fx::write_card();
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin();
		Kit* const kit = static_cast<Kit*>(getCurrentInstrumentClip()->output);

		kit->select_drum(drum_on_row(0));
		zoom_to(12);
		write_shown(std::format("{}/T21DRUM.XML", fx::kDrumPatterns), true);
		kit->select_drum(drum_on_row(1));
		zoom_to(24);
		actionLogger.deleteAllLogs();
		(void)run.popups();

		expect(read_shown("PATTERNS/RHYTHMIC/DRUM/T21DRUM.XML", {.overwrite = true, .selected_drum_only = true}))
		    .to_equal(0);
		// The second row's 120 and 288 cleared, the first row's 48 and 72 pasted onto it doubled
		expect(clip_state(run))
		    .to_equal(std::string{"-32768:48+24@60 -32768:72+24@60 -32768:336+24@60 -32768:96+48@60 -32768:144+48@60 "
		                          "-32768:216+24@100 | 1 14 open0 | z24 len384 | [popup: Notes pasted]"});
	});

	it("reads a narrower pattern in its own width: the clip shortened to it, the view zoomed to show it", _ {
		fx::write_card();
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		zoom_to(12);
		write_shown(std::format("{}/T21W192.XML", fx::kMelodic), false);
		zoom_to(24);
		actionLogger.deleteAllLogs();
		(void)run.popups();

		expect(read_shown("PATTERNS/MELODIC/T21W192.XML", {.overwrite = true, .no_scaling = true})).to_equal(0);
		expect(clip_state(run))
		    .to_equal(std::string{"62:48+24@60 62:72+24@60 65:120+24@80 | 2 14 open0 | z12 len192 | "
		                          "[popup: Notes pasted]"});
	});

	it("reads a wider pattern in its own width: the clip lengthened to it, the view zoomed to show it", _ {
		fx::write_card();
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		zoom_to(48);
		write_shown(std::format("{}/T21W768.XML", fx::kMelodic), false);
		zoom_to(24);
		actionLogger.deleteAllLogs();
		(void)run.popups();

		expect(read_shown("PATTERNS/MELODIC/T21W768.XML", {.overwrite = true, .no_scaling = true})).to_equal(0);
		expect(clip_state(run))
		    .to_equal(std::string{"62:48+24@60 62:72+24@60 62:336+24@60 65:120+24@80 65:288+24@80 69:216+24@100 | 2 "
		                          "14 open0 | z48 len768 | [popup: Notes pasted]"});
	});

	it("previews a pattern: its step left open for the next, a popup naming the two widths", _ {
		fx::write_card();
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();

		zoom_to(12);
		actionLogger.deleteAllLogs();
		(void)run.popups();

		expect(read_shown("PATTERNS/MELODIC/PAT001.XML", {.overwrite = true, .preview_only = true})).to_equal(0);
		expect(clip_state(run))
		    .to_equal(std::string{"60:12+12@64 62:336+24@60 64:36+6@64 65:288+24@80 69:216+24@100 | 1 14 open1 | z12 "
		                          "len384 | [popup: 16th-notes -> 32nd-notes]"});
	});

	it("sends the clip view's LEARN + X pushes to the port: copy, paste, and with CROSS SCREEN a paste on top", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		RecordingNoteClipboard fake;
		const Routed routed{fake};

		run.feed(Steps{}
		             .chord({ButtonId::Learn}, ButtonId::XEnc)
		             .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::XEnc)
		             .chord({ButtonId::Shift, ButtonId::CrossScreen}, ButtonId::XEnc)
		             .s);

		const uint32_t clip = getCurrentInstrumentClip()->id();
		expect(fake.calls).to_equal(std::vector<std::string>{std::format("copy_notes {}[0,384)", clip),
		                                                     std::format("paste_notes {}[0,384)", clip),
		                                                     std::format("paste_notes {}[0,384) on-top", clip)});
	});

	it("sends LEARN and a gold knob's push to the port, SHIFT for a paste", _ {
		KnobRun run;
		RecordingNoteClipboard fake;
		const Routed routed{fake};

		run.feed(Steps{}
		             .chord({ButtonId::Learn}, ButtonId::ModEnc1)
		             .chord({ButtonId::Shift, ButtonId::Learn}, ButtonId::ModEnc0));

		const uint32_t clip = getCurrentInstrumentClip()->id();
		expect(fake.calls).to_equal(std::vector<std::string>{std::format("copy_automation {}[0,384) knob 1", clip),
		                                                     std::format("paste_automation {}[0,384) knob 0", clip)});
	});

	context("a pattern file's hex fields", _ {
		it("reads a note written in lower-case hex as its upper-case twin", _ {
			const std::string upper = read_note_data("0x000000300000000C400000000000", 1);
			expect(upper).to_equal(std::string{"0 | 64:48+12@64"});
			expect(read_note_data("0x000000300000000c400000000000", 1)).to_equal(upper);
		});

		it("drops a note with a field that is not hexadecimal, and keeps the row's others", _ {
			expect(read_note_data("0x000000300000000C400000000000000000600000000G400000000000", 2))
			    .to_equal(read_note_data("0x000000300000000C400000000000", 1));
		});

		it("reads a hex value in either case, and the error value for one that is not hexadecimal", _ {
			expect(read_hex_tags("\t<bad>0x12G4</bad>\n\t<upper>0x12F4</upper>\n\t<lower>0x12f4</lower>\n"
			                     "\t<bare>12F4</bare>\n"))
			    .to_equal(std::string{"bad=-1 upper=4852 lower=4852 bare=-1"});
		});
	});
});
// clang-format on

DELUGE_SPEC(note_clipboard_spec, note_clipboard_group)
