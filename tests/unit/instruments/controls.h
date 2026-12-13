// The views' controls as a user works them, beyond the buttons, pads and encoders automation_view.h has: the
// automation editor's and the clip view's gestures which the gesture tests and the freeze tests share, and a device
// setting held for a test.
#pragma once
#include "automation_view.h"
#include "gui/views/instrument_clip_view.h"

namespace {
// A device setting, e.g. whether the clip view's shift moves automation, set for as long as this lives.
class SettingFor {
public:
	SettingFor(bool& setting, bool value) : setting_(setting), before_(setting) { setting = value; }
	~SettingFor() { setting_ = before_; }
	SettingFor(const SettingFor&) = delete;
	SettingFor& operator=(const SettingFor&) = delete;
	SettingFor(SettingFor&&) = delete;
	SettingFor& operator=(SettingFor&&) = delete;

private:
	bool& setting_;
	bool before_;
};

// The automation editor: a pad held and another pressed, drawing a ramp between them.
inline void longPress(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
	automationView.padAction(x0, y0, 127);
	automationView.padAction(x1, y1, 127);
	automationView.padAction(x1, y1, 0);
	automationView.padAction(x0, y0, 0);
}
// Shift and the horizontal encoder: the clip a step longer or shorter.
inline void shorten(int32_t steps) {
	press(button::SHIFT);
	automationView.horizontalEncoderAction(steps);
	release(button::SHIFT);
	finishAnimations();
}
// The vertical encoder held and the horizontal turned: the shown parameter's automation shifted a step.
inline void shiftAuto(int32_t steps) {
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(steps);
	release(button::Y_ENC);
}
// A pad held and a gold knob turned: the pad's step set.
inline void knobOnHeld(int32_t x, int32_t y, int32_t knob, int32_t turn) {
	automationView.padAction(x, y, 127);
	holdOn();
	automationView.modEncoderAction(knob, turn);
	automationView.padAction(x, y, 0);
}
// Learn and a gold knob pressed copies the shown parameter's automation; with shift too, pastes it; shift and a gold
// knob pressed deletes it.
inline void copyAuto() {
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
}
inline void pasteAuto() {
	press(button::SHIFT);
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	release(button::SHIFT);
}
inline void deleteAuto() {
	press(button::SHIFT);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::SHIFT);
}
// Shift and the horizontal encoder pressed: the clip's length doubled, in the automation view or the clip view.
inline void doubleClip() {
	press(button::SHIFT);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::SHIFT);
	finishAnimations();
}

// The clip view's pads: a note pad, and an audition pad, the sidebar's right column.
class ClipViewPads {
public:
	static void note(int32_t x, int32_t y) {
		instrumentClipView.padAction(x, y, 127);
		instrumentClipView.padAction(x, y, 0);
	}
	// A note held and both gold knobs turned, which for a parameter a note can't lock automates the note's region
	// (View::modEncoderAction_existentParam()).
	static void turnOnNote(int32_t x, int32_t y, int32_t turn) {
		instrumentClipView.padAction(x, y, 127);
		holdOn();
		instrumentClipView.modEncoderAction(0, turn);
		instrumentClipView.modEncoderAction(1, -turn);
		instrumentClipView.padAction(x, y, 0);
	}
	// An audition pad held and the horizontal encoder turned: the row a step longer or shorter than its clip
	// (InstrumentClipView::editNoteRowLength()).
	static void rowLength(int32_t y, int32_t steps) {
		instrumentClipView.padAction(kDisplayWidth + 1, y, 127);
		instrumentClipView.horizontalEncoderAction(steps);
		instrumentClipView.padAction(kDisplayWidth + 1, y, 0);
		finishAnimations();
	}
	static void audition(int32_t y) {
		instrumentClipView.padAction(kDisplayWidth + 1, y, 127);
		instrumentClipView.padAction(kDisplayWidth + 1, y, 0);
	}
};
} // namespace
