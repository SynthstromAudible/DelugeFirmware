#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/services/auditions.h"

#include <cstdint>
#include <optional>
#include <string>

#include "ui/scenes/services/note_edit_session.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes::services;
using deluge::project::ClipAddress;
using deluge::project::ClipId;
using deluge::project::NoteRowAddress;
using deluge::project::NoteRowId;
using deluge::ui::scenes::bind::AuditionFacts;
using deluge::ui::scenes::bind::AuditionPress;
using deluge::ui::scenes::bind::AuditionTarget;
using deluge::ui::scenes::bind::AuditionVoices;

namespace {

constexpr ClipAddress kClip{.clip_id = 7};

NoteRowAddress row(uint8_t y) {
	return {.clip = ClipId{7}, .row = NoteRowId{y + 1U}};
}

/// Voices that log every call, the session's holds and selections made as the host makes them.
class Voices final : public AuditionVoices {
public:
	explicit Voices(NoteEditSession& session) : session_{&session} {}
	AuditionFacts f{};
	AuditionTarget t{.found = true};
	bool active = true;
	std::string log;

	[[nodiscard]] AuditionFacts facts(ClipAddress) const override { return f; }
	void prepare(ClipAddress, bool close_nudge) override { log += close_nudge ? "prepare(nudge) " : ""; }
	bool make_active(ClipAddress) override { return active; }
	[[nodiscard]] AuditionTarget target(ClipAddress, uint8_t, bool) const override { return t; }
	void range_follow(ClipAddress, uint8_t y) override { log += "range(" + std::to_string(y) + ") "; }
	void record(ClipAddress, uint8_t y, std::optional<uint8_t> v, bool early) override {
		log += "record(" + std::to_string(y) + "," + (v ? std::to_string(*v) : "off") + (early ? ",early" : "") + ") ";
	}
	void hold(ClipAddress, uint8_t y) override { session_->audition_press(y, row(y)); }
	void select(ClipAddress, uint8_t y) override {
		session_->select_row(y, row(y));
		log += "select(" + std::to_string(y) + ") ";
	}
	void let_go(ClipAddress, uint8_t y, bool forget) override {
		log += (forget ? "forget(" : "let_go(") + std::to_string(y) + ") ";
	}
	void sound(ClipAddress, uint8_t y, uint8_t v, uint32_t sync) override {
		log += "sound(" + std::to_string(y) + "," + std::to_string(v) + (sync != 0 ? "," + std::to_string(sync) : "")
		       + ") ";
	}
	void silence(ClipAddress, uint8_t y) override { log += "silence(" + std::to_string(y) + ") "; }
	void preview(bool allowed) override { log += allowed ? "" : "no_preview "; }
	void enter_auditioning() override {}
	void pressed(ClipAddress, uint8_t, bool row_changed) override { log += row_changed ? "menus " : ""; }
	void show(ClipAddress, uint8_t y) override { log += "show(" + std::to_string(y) + ") "; }
	void cancel_popup() override {}
	void auditions_ended() override { log += "ended "; }
	void close_row_edits() override {}
	void auditions_cancelled() override { log += "cancelled "; }
	void render_sidebar(uint32_t) override {}
	void alert_session() override { log += "alert "; }

private:
	NoteEditSession* session_;
};

AuditionPress on(uint8_t y) {
	return {.clip = kClip, .y = y, .on = true, .note_editor = true};
}

AuditionPress off(uint8_t y) {
	return {.clip = kClip, .y = y, .on = false, .note_editor = true};
}

deluge::ui::scenes::services::EditPress pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t length) {
	return {.x = x, .y = y, .row = row(y), .length = length, .velocity = velocity};
}

} // namespace

// clang-format off
describe auditions_service("services::Auditions", ${
	it("sounds a melodic press at the instrument's default velocity and selects its row", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.default_velocity = 90;
		const AuditionOutcome out = Auditions{s, v}.press(on(3));
		expect(v.log).to_equal(std::string{"sound(3,90) menus "});
		expect(s.row_velocity(3)).to_equal(std::optional<uint8_t>{90});
		expect(out.result.row_changed).to_be_true();
		expect(bool{s.auditioned_rows()[3]}).to_be_true();
	});

	it("sounds at the strike, draws the note code twice and asks to alert SESSION off the active clip", _ {
		NoteEditSession s;
		Voices v{s};
		v.active = false;
		AuditionPress p = on(0);
		p.note_editor = false;
		p.velocity = 33;
		Auditions a{s, v};
		const AuditionOutcome out = a.press(p);
		expect(v.log).to_equal(std::string{"sound(0,33) show(0) show(0) "});
		expect(out.alert_session).to_be_true();
		v.log.clear();
		a.show(p, out, false);
		expect(v.log).to_equal(std::string{"alert "});
	});

	it("holds a SHIFT press silent: nothing sounds and the preview stops", _ {
		NoteEditSession s;
		Voices v{s};
		AuditionPress p = on(2);
		p.silent = true;
		(void)Auditions{s, v}.press(p);
		expect(v.log).to_equal(std::string{"no_preview menus "});
		expect(s.silent()).to_be_true();
		expect(s.row_velocity(2).has_value()).to_be_false();
	});

	it("holds a press silent while the Y encoder is held or the tempo encoder quantizes", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.y_encoder_held = true;
		Auditions a{s, v};
		(void)a.press(on(2));
		v.f.y_encoder_held = false;
		v.f.quantizing = true;
		(void)a.press(on(3));
		expect(v.log).to_equal(std::string{"no_preview menus no_preview menus "});
		expect(s.silent()).to_be_true();
	});

	it("holds a sequenced row silent while a clock runs", _ {
		NoteEditSession s;
		Voices v{s};
		v.t.sequenced = true;
		v.f.clock_active = true;
		(void)Auditions{s, v}.press(on(1));
		expect(s.silent()).to_be_true();
		expect(v.log).to_equal(std::string{"menus "});
	});

	it("averages a row's audition with the edit pads held on it while stopped, and reassess sounds it anew", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.default_velocity = 64;
		Auditions a{s, v};
		(void)a.press(on(4));
		(void)s.press(pad(1, 4, 100, 48));
		(void)s.press(pad(2, 4, 120, 96));
		const std::optional<AuditionVelocity> mean = a.velocity(kClip, 4);
		expect(mean.has_value()).to_be_true();
		if (mean) {
			expect(mean->velocity).to_equal(uint8_t{94});
			expect(mean->sync_length).to_equal(uint32_t{96});
		}
		v.log.clear();
		a.reassess(kClip, 4);
		expect(v.log).to_equal(std::string{"silence(4) sound(4,94,96) "});
		expect(s.row_velocity(4)).to_equal(std::optional<uint8_t>{94});
		v.log.clear();
		a.reassess(kClip, 4);
		expect(v.log).to_equal(std::string{""});
	});

	it("leaves the edit pads out while playing", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.stopped = false;
		Auditions a{s, v};
		(void)s.press(pad(1, 4, 100, 48));
		expect(a.velocity(kClip, 4).has_value()).to_be_false();
	});

	it("reselects and names the other held row when one of two is let go, and ends with the last", _ {
		NoteEditSession s;
		Voices v{s};
		Auditions a{s, v};
		(void)a.press(on(2));
		(void)a.press(on(5));
		v.log.clear();
		(void)a.press(off(5));
		expect(v.log).to_equal(std::string{"let_go(5) silence(5) show(2) select(2) "});
		expect(s.selected_row()->y).to_equal(uint8_t{2});
		v.log.clear();
		(void)a.press(off(2));
		expect(v.log).to_equal(std::string{"let_go(2) silence(2) ended "});
		expect(s.auditioning()).to_be_false();
	});

	it("keeps the selection on a release under a held note", _ {
		NoteEditSession s;
		Voices v{s};
		Auditions a{s, v};
		(void)a.press(on(2));
		(void)a.press(on(5));
		v.log.clear();
		AuditionPress p = off(5);
		p.keep_row = true;
		(void)a.press(p);
		expect(v.log).to_equal(std::string{"let_go(5) silence(5) "});
	});

	it("leaves a sequenced row's note to the sequence on release, unless it drones", _ {
		NoteEditSession s;
		Voices v{s};
		Auditions a{s, v};
		(void)a.press(on(1));
		v.t.sequenced = true;
		v.log.clear();
		(void)a.press(off(1));
		expect(v.log).to_equal(std::string{"let_go(1) ended "});
		v.t.sequenced = false;
		(void)a.press(on(1));
		v.t.sequenced = true;
		v.t.droning = true;
		v.log.clear();
		(void)a.press(off(1));
		expect(v.log).to_equal(std::string{"let_go(1) silence(1) ended "});
	});

	it("records on and off while recording, early in the count-in, and closes the nudge on a release after an edit", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.record = true;
		v.f.default_velocity = 70;
		Auditions a{s, v};
		(void)a.press(on(0));
		s.mark_row_edited();
		(void)a.press(off(0));
		expect(v.log).to_equal(std::string{"record(0,70) sound(0,70) prepare(nudge) record(0,off) let_go(0) silence(0) ended "});
		v.log.clear();
		v.f.count_in = true;
		(void)a.press(on(0));
		expect(v.log).to_equal(std::string{"record(0,70,early) sound(0,70) "});
	});

	it("does not record off the instrument's active clip", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.record = true;
		v.active = false;
		(void)Auditions{s, v}.press(on(0));
		expect(v.log).to_equal(std::string{"sound(0,64) "});
	});

	it("follows the range picker with a synth press", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.synth = true;
		v.f.range_picker = true;
		(void)Auditions{s, v}.press(on(6));
		expect(v.log).to_equal(std::string{"range(6) sound(6,64) menus "});
	});

	it("does nothing on a kit row with no drum", _ {
		NoteEditSession s;
		Voices v{s};
		v.t.found = false;
		expect(Auditions{s, v}.press(on(6)).found).to_be_false();
		expect(v.log).to_equal(std::string{""});
		expect(s.auditioning()).to_be_false();
	});

	it("shows the name of a changed drum", _ {
		NoteEditSession s;
		Voices v{s};
		v.f.kit = true;
		v.t.drum_changed = true;
		AuditionPress p = on(1);
		p.note_editor = false;
		Auditions a{s, v};
		const AuditionOutcome out = a.press(p);
		expect(out.result.drum_changed).to_be_true();
		v.log.clear();
		a.show(p, out, true);
		expect(v.log).to_equal(std::string{"show(1) "});
	});

	it("silences every held row on cancel_all", _ {
		NoteEditSession s;
		Voices v{s};
		Auditions a{s, v};
		(void)a.press(on(2));
		(void)a.press(on(5));
		v.log.clear();
		a.cancel_all(kClip);
		expect(v.log).to_equal(std::string{
		    "let_go(0) let_go(1) let_go(2) let_go(3) let_go(4) let_go(5) let_go(6) let_go(7) silence(2) silence(5) cancelled "});
		expect(s.auditioning()).to_be_false();
	});

	it("cuts the auditions to the selected row's", _ {
		NoteEditSession s;
		Voices v{s};
		Auditions a{s, v};
		(void)a.press(on(2));
		(void)a.press(on(5));
		v.log.clear();
		a.cut_to_one(kClip);
		expect(v.log).to_equal(std::string{"forget(2) silence(2) "});
		expect(bool{s.auditioned_rows()[5]}).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(auditions_spec, auditions_service)
