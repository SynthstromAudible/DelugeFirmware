/// @file
/// @brief `bind::NoteClipboard` and the pattern files: the host's clipboard on the live instrument clip view's synth
///        song, each copy's and paste's notes, popups and undo step asserted on literal values that `main`'s
///        `InstrumentClipView` gave for the same gestures (frozen before the clipboard moved); the pattern file written
///        compared byte for byte with the one `main` wrote, and read back over the window, on top and in its own
///        width; the automation view's editor's clipboard; and the clip view's gestures asserted to reach the port
///        through a recording fake. On `tests/fixtures/card-pattern.card`.
///
/// The synth song's rows r1, r2 and r3 are pitches 62, 65 and 69 on pad rows 1, 3 and 5, a square 24 ticks and the
/// clip 384 long: r1 has notes at 48, 72 and 336, r2 at 120 and 288, r3 at 216, each a square long.

#include "support/pattern_card.h"
#include "support/popup_capture.h"

#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "io/file.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/note_clipboard.h"

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/note_edit_fakes.h"
#include "support/note_edit_rig.h"

#include "cppspec.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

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
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	const ModelStackWithAutoParam* stack = deluge::bridge::paramStackFollowingTake(*currentSong, *address, memory);
	const deluge::project::DocAutoParam* doc = stack != nullptr ? stack->doc() : nullptr;
	if (doc == nullptr) {
		return "no lane";
	}
	std::string out;
	for (const auto& node : doc->nodes) {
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

/// @brief The clip view's clipboard gestures sent to @p fake while it lives.
struct Routed {
	explicit Routed(RecordingNoteClipboard& fake) { host::route_note_clipboard(&fake); }
	~Routed() { host::route_note_clipboard(nullptr); }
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
///        24 ticks on pitch 60 at 0 and one of 12 on pitch 64 at 48, both at velocity 64: `pattern_card.h`'s PAT000.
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
                                     "\t\t\tnoteDataWithSplitProb=\"0x0000000000000018400000000000\" />\n"
                                     "\t\t<noteRow\n"
                                     "\t\t\tnumNotes=\"1\"\n"
                                     "\t\t\tyNote=\"64\"\n"
                                     "\t\t\tyDisplay=\"2\"\n"
                                     "\t\t\tnoteDataWithSplitProb=\"0x000000300000000C400000000000\" />\n"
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
		setRootUILowLevel(&instrumentClipView);
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] = zoom;
		actionLogger.deleteAllLogs();
		return *synth->clip;
	}
};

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
	const Error error = host::read_pattern(*activeDeserializer, host::shown_clip_window(), paste);
	(void)activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	return std::format("{} | {} | {} {} | z{} len{}", static_cast<int32_t>(error), fx::notes_of(&clip),
	                   ne::undo_steps(), newest_step_type().value_or(-1),
	                   currentSong->persistentView.xZoom[NAVIGATION_CLIP], clip.loopLength());
}

} // namespace

// clang-format off
describe note_clipboard_group("scenes::bind NoteClipboard, the host's clipboard and pattern files", $ {
	it("copies a window's notes and pastes them over one twice as wide, scaled to it, in one step undo takes away", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		bind::NoteClipboard& clipboard = host::note_clipboard();

		expect(clipboard.copy_notes(window(0, 192), false)).to_be_true();
		expect(clipboard.holds_notes()).to_be_true();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes copied"});

		expect(clipboard.paste_notes(window(0, 384), true)).to_be_true();
		// Each note's position and length doubled; the window cleared first, r1's last note and r3's with it
		expect(notes()).to_equal(std::string{"62:96+48@60 62:144+48@60 65:240+48@80"});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes pasted"});
		expect(ne::undo_steps()).to_equal(1);
		expect(newest_step_type()).to_equal(kNotesPaste);

		(void)actionLogger.undo();
		expect(notes()).to_equal(std::string{kSynthNotes});
	});

	it("pastes on top of the window's notes without overwriting", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		bind::NoteClipboard& clipboard = host::note_clipboard();

		expect(clipboard.copy_notes(window(0, 96), false)).to_be_true();
		expect(clipboard.paste_notes(window(0, 192), false)).to_be_true();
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
		bind::NoteClipboard& clipboard = host::note_clipboard();

		// A window with no notes copies no rows, and says it copied
		expect(clipboard.copy_notes(window(0, 16), false)).to_be_true();
		expect(clipboard.holds_notes()).to_be_false();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Notes copied"});

		expect(clipboard.paste_notes(window(0, 384), true)).to_be_false();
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
		bind::NoteClipboard& clipboard = host::note_clipboard();

		expect(clipboard.copy_automation(window(0, 384), 1)).to_be_true();
		expect(clipboard.holds_automation()).to_be_true();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation copied"});

		expect(clipboard.paste_automation(window(0, 192), 0)).to_be_true();
		expect(lane(0)).to_equal(std::string{kResonancePasted});
		expect(lane(1)).to_equal(std::string{kLpfLane});
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation pasted"});
		expect(ne::undo_steps()).to_equal(painted + 1);
		expect(newest_step_type()).to_equal(kAutomationPaste);

		(void)actionLogger.undo();
		expect(lane(0)).to_equal(std::string{"-"});
	});

	it("keeps the automation editor's clipboard its own: the knobs' copy does not reach its paste", _ {
		KnobRun run;
		run.paint_frequency();
		const std::optional<deluge::project::ParamAddress> frequency = deluge::gui::ui::root_knobs::knob_address(1);
		const std::optional<deluge::project::ParamAddress> resonance = deluge::gui::ui::root_knobs::knob_address(0);

		host::copy_lane_automation(std::nullopt, 0, 384);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: No automation to copy"});
		expect(host::note_clipboard().copy_automation(window(0, 384), 1)).to_be_true();
		(void)run.popups();
		expect(host::paste_lane_automation(resonance, 0, 192)).to_be_false();
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: No automation to paste"});
		expect(lane(0)).to_equal(std::string{"-"});

		host::copy_lane_automation(frequency, 0, 384);
		expect(run.popups()).to_equal(std::vector<std::string>{"popup: Automation copied"});
		expect(host::paste_lane_automation(resonance, 0, 192)).to_be_true();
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
			host::write_pattern(w, host::shown_clip_window(), false);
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
});
// clang-format on

DELUGE_SPEC(note_clipboard_spec, note_clipboard_group)
