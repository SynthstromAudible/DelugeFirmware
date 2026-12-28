/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "hid/encoder_input.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/threshold_readout.h"
#include "gui/ui/ui.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/screensaver.h"
#include "hid/encoders.h"
#include "hid/led/pad_timing.h"
#include "libdeluge/encoder_io.h"
#include "model/song/song.h"
#include "ports/view.h"
#include "processing/stem_export/stem_export.h"
#include "storage/load/song_loader.h"

import std.compat;

using deluge::storage::load::songLoader;

namespace deluge::hid::encoders {

static uint32_t timeNextSDTestAction = 0;
static int32_t nextSDTestDirection = 1;

/// The select turn being actioned: see selectTurnTimeUs().
static uint64_t selectTurnTimeUs_ = 0;

uint64_t selectTurnTimeUs() {
	return selectTurnTimeUs_;
}

/// The select encoder's turns since the last call: see splitIntoTurns().
/// @return How many turns were written.
static size_t takeSelectTurns(std::span<TimedDetents, DELUGE_ENCODER_EDGE_RUNS + 1> turns) {
	DelugeEncoderEdges runs[DELUGE_ENCODER_EDGE_RUNS];
	const uint8_t n = deluge_encoder_take_timed_quadrature_edges(3, runs, DELUGE_ENCODER_EDGE_RUNS);
	return splitIntoTurns(select, std::span<const DelugeEncoderEdges>{runs, n}, turns);
}

/// Queue the gold encoder's runs the board has decoded at \p index, each at the time it was decoded.
static void takeTimedEdges(ContinuousEncoder& encoder, uint8_t index) {
	DelugeEncoderEdges runs[DELUGE_ENCODER_EDGE_RUNS];
	const uint8_t n = deluge_encoder_take_timed_quadrature_edges(index, runs, DELUGE_ENCODER_EDGE_RUNS);
	for (uint8_t i = 0; i < n; i++) {
		encoder.applyEdges(runs[i].edges, static_cast<double>(runs[i].time_us) / 1'000'000.0);
	}
}

void interpretEncodersTask() {
	interpretEncoders();
}

void tempoTurned(UI& ui, int8_t detents, bool encoder_pressed, bool shift_pressed) {
	// The shell's UIs hand every turn they do not take to the global controls themselves. With every UI taken down by a
	// song load (the empty stack) nothing would: the turn goes to the global controls from here, so the tempo turns
	// whatever is up, as `main`'s `interpretEncoders` turned it.
	if (ui.tempoEncoderAction(detents, encoder_pressed, shift_pressed) == ActionResult::NOT_DEALT_WITH
	    && deluge::ports::view::between_songs() && deluge::gui::ui::routeTempoTurn(detents)) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

bool interpretEncoders() {
	// Fold the quadrature edges the board has decoded since last time into each encoder.
	// Detent reduction (DetentedEncoder) and gold-knob velocity (ContinuousEncoder) happen in
	// applyEdges; this runs in task context now, not the ISR. The select encoder and the gold knobs take their edges
	// with the time each run was decoded, which their acceleration is computed on. The board's edge index order
	// matches EncoderName: 0=scrollY 1=scrollX 2=tempo 3=select 4=mod1 5=mod0.
	functionEncoderAt(0).applyEdges(deluge_encoder_take_quadrature_edges(0)); // scrollY
	functionEncoderAt(1).applyEdges(deluge_encoder_take_quadrature_edges(1)); // scrollX
	functionEncoderAt(2).applyEdges(deluge_encoder_take_quadrature_edges(2)); // tempo
	takeTimedEdges(modEncoderAt(1), 4);                                       // mod1
	takeTimedEdges(modEncoderAt(0), 5);                                       // mod0

	// do not interpret encoders when stem export is underway
	if (stemExport.processStarted) {
		return false;
	}
	// The select encoder's runs wait on the board meanwhile, each with its time.
	std::array<TimedDetents, DELUGE_ENCODER_EDGE_RUNS + 1> selectTurns;
	const size_t selectTurnCount = takeSelectTurns(selectTurns);

	bool anything = false;

#if SD_TEST_MODE_ENABLED
	if (playbackHandler.isEitherClockActive() && (int32_t)(AudioEngine::audioSampleTimer - timeNextSDTestAction) >= 0) {

		if (getRandom255() < 96)
			nextSDTestDirection *= -1;
		getCurrentUI()->selectEncoderAction(nextSDTestDirection);

		int32_t random = getRandom255();

		timeNextSDTestAction = AudioEngine::audioSampleTimer + ((random) << 6); // * 44 / 13;
		anything = true;
	}
#endif

	for (int32_t e = 0; e < (int32_t)kNumFunctionEncoders - 1; e++) {
		// 0=scrollY 1=scrollX 2=tempo; select is actioned below, a turn at a time
		DetentedEncoder* const funcPtrs[] = {&scrollY, &scrollX, &tempo};

		auto& fe = *funcPtrs[e];
		if (fe.pending()) {
			anything = true;

			int32_t detentDelta = fe.take();

			// Handlers that take int8_t (tempo, select) get a saturating narrowing cast so that very fast
			// spinning cannot overflow the parameter type.  Horizontal/vertical actions take int32_t and
			// receive the full accumulated delta for natural acceleration.
			auto saturatedDelta = static_cast<int8_t>(std::clamp(detentDelta, (int32_t)-128, (int32_t)127));

			switch (e) {

			case 1: // scrollX
				getCurrentUI()->horizontalEncoderAction(detentDelta);
				break;

			case 0: // scrollY
				if (Buttons::isShiftButtonPressed() && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
					deluge::gui::ui::showPadBrightness(deluge::hid::pad_timing::step_dimmer(detentDelta));
				}
				else {
					getCurrentUI()->verticalEncoderAction(detentDelta);
				}
				break;

			case 2: // tempo
				tempoTurned(*getCurrentUI(), saturatedDelta, Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC),
				            Buttons::isShiftButtonPressed());
				break;
			}
		}
	}

	// Select: each run of edges that completed a detent is one of `main`'s turns, which its encoder task takes as the
	// edges arrive, actioned on the time the board decoded it (selectTurnTimeUs()).
	for (const TimedDetents& turn : std::span{selectTurns}.first(selectTurnCount)) {
		anything = true;
		const auto saturatedDelta = static_cast<int8_t>(std::clamp(turn.detents, (int32_t)-128, (int32_t)127));
		selectTurnTimeUs_ = turn.timeUs;
		if (Buttons::isButtonPressed(deluge::hid::button::CLIP_VIEW)) {
			if (const std::optional<int32_t> ms = deluge::hid::pad_timing::step_refresh_time(saturatedDelta)) {
				deluge::gui::ui::showPadRefreshTime(*ms);
			}
		}
		else if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
			if (currentSong) {
				deluge::gui::ui::threshold_readout::turn(*currentSong, saturatedDelta);
			}
		}
		// With every UI taken down by a load, the select encoder sets the armed swap's loop count.
		else if (deluge::ports::view::between_songs()) {
			songLoader.armedSelectEncoderAction(saturatedDelta);
		}
		else {
			getCurrentUI()->selectEncoderAction(saturatedDelta);
		}
		selectTurnTimeUs_ = 0;
	}

	// Mod knobs: each run the board decoded is one of `main`'s turns, on its own time.
	for (int32_t e = 0; e < 2; e++) {
		// 0=mod0 (lower gold), 1=mod1 (upper gold)
		if (modEncoderAt(e).actionTurns([e](int8_t offset) { getCurrentUI()->modEncoderAction(e, offset); })) {
			anything = true;
		}
	}

	if (anything) {
		deluge::hid::display::Screensaver::noteActivity();
	}

	return anything;
}

} // namespace deluge::hid::encoders
