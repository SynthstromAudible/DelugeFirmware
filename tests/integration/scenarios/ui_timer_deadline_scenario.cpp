/*
 * Copyright © 2026 Synthstrom Audible Limited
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

/// @file
/// @brief The UI runs at its deadlines: the "ui tick" job runs a few dozen times a second rather than polling
/// (UT-RATE), and a legacy timer set earlier than the "ui tick" job's pending run fires at its own time, not at that
/// run (UT-EARLIER).
///
/// Gate ui-timer-deadline:
///     the UI runs at its deadlines instead of polling: over about half a second of the sample clock the "ui tick" job
///     must run between 30 and 400 times a second (UT-RATE) -- often enough for the graphics routine's 15 ms frame, and
///     far below the 1,250 a second it polled at. A 2 ms legacy timer set with every other timer at least 600 samples
///     (13.6 ms) off must fire within 344 samples of being set -- its own 2 ms plus two blocks -- not at the "ui
///     routine" job's pending run (UT-EARLIER, ui_timer_earlier_deadline): setTimer brings the job's pending run
///     forward to the new timer's time.

#include "definitions_cxx.hpp"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"

#include "gui/ui_timer_manager.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

// See staging_release_scenario.cpp: the app's printf alias has no provider in this harness.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(ui_timer_deadline);

namespace {

using deluge::runtime::appLoop;
using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// Driver steps (about 2 virtual ms each) after boot before anything is measured, so boot's own timers have settled.
/// A precondition window with no condition to poll, so a count to elapse rather than a wait.
constexpr int32_t kSettleTicks = 100;
/// Driver steps the job's run count is measured over for UT-RATE: the window the rate is defined over, not a condition
/// to wait for.
constexpr int32_t kRateTicks = 250;
/// UT-RATE's bounds, in runs per second of the sample clock. The graphics routine alone runs every 15 ms (about 67 a
/// second), so the job must run at least this often or the frames have stopped. Polling, the UI ran every 0.8 ms,
/// over 1,000 times a second.
constexpr int64_t kMinRunsPerSecond = 30;
constexpr int64_t kMaxRunsPerSecond = 400;
/// The timer UT-EARLIER sets: when it fires the routine does nothing with it, so the probe only marks its own time.
constexpr TimerName kProbe = TimerName::METER_INDICATOR_BLINK;
constexpr int32_t kProbeMs = 2;
/// How far ahead, in samples, every other timer must be when the probe is set (about 13.6 ms), so the job's pending
/// run is that far off too.
constexpr int32_t kMinLeadSamples = 600;
/// The latest the probe may fire, in samples after it was set: its own 2 ms plus two blocks, one for the sample clock
/// to pass its time and one for this scenario to see it. A probe that waited for the job's pending run fires at least
/// kMinLeadSamples less a block after it was set; the job may run up to a block before a deadline on the sample
/// clock, which moves a block at a time.
constexpr int32_t kMaxFireSamples = kProbeMs * 44 + 2 * 128;
static_assert(kMaxFireSamples < kMinLeadSamples - 128);
/// Ticks to find a moment with that lead, and ticks for the probe to fire: the budgets of the two waits below.
constexpr int32_t kArmTicks = 500;
constexpr int32_t kFireTicks = 50;

enum class Stage : uint8_t { Settle, Rate, Arm, Fire, Done };

Stage g_stage = Stage::Settle;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"UT"};
/// Driver steps counted by the two fixed windows (settle and rate).
int32_t g_ticks = 0;
/// The wait of the stage in progress: the moment to arm the probe, then the probe firing.
Wait g_wait{g_report, "a moment with every timer at least 600 samples off", kArmTicks};
uint32_t g_runsAtStart = 0;
uint32_t g_samplesAtStart = 0;
uint32_t g_probeSetAt = 0;
int32_t g_lead = 0;

/// The "ui tick" job.
deluge::runtime::JobId uiTick() {
	for (deluge::runtime::JobId id = 0; id < appLoop.size(); ++id) {
		if (std::strcmp(appLoop.stats(id).name, "ui tick") == 0) {
			return id;
		}
	}
	return deluge::runtime::kNoJob;
}

uint32_t jobRuns() {
	const deluge::runtime::JobId id = uiTick();
	return id == deluge::runtime::kNoJob ? 0 : appLoop.stats(id).runs;
}

/// The time to the soonest active timer, in samples; INT32_MAX when none is active.
int32_t soonestTimer() {
	int32_t soonest = INT32_MAX;
	for (int32_t i = 0; i < static_cast<int32_t>(TimerName::NUM_TIMERS); i++) {
		const Timer& timer = uiTimerManager.getTimer(static_cast<TimerName>(i));
		if (timer.active) {
			soonest = std::min(soonest, static_cast<int32_t>(timer.triggerTime - AudioEngine::audioSampleTimer));
		}
	}
	return soonest;
}

void runTick() {
	switch (g_stage) {
	case Stage::Settle:
		if (++g_ticks >= kSettleTicks) {
			g_ticks = 0;
			g_runsAtStart = jobRuns();
			g_samplesAtStart = AudioEngine::audioSampleTimer;
			g_stage = Stage::Rate;
		}
		break;

	case Stage::Rate: {
		if (++g_ticks < kRateTicks) {
			break;
		}
		// A stats reset mid-window only lowers the count, which the upper bound tolerates.
		const int64_t runs = static_cast<int64_t>(jobRuns()) - g_runsAtStart;
		const int64_t samples = static_cast<uint32_t>(AudioEngine::audioSampleTimer - g_samplesAtStart);
		const int64_t perSecond = samples > 0 ? runs * kSampleRate / samples : 0;
		printf("UT-RATE runs=%lld samples=%lld perSecond=%lld\n", static_cast<long long>(runs),
		       static_cast<long long>(samples), static_cast<long long>(perSecond));
		if (perSecond < kMinRunsPerSecond) {
			g_report.fail("the ui tick ran too seldom for the graphics routine's 15 ms frame");
		}
		if (perSecond > kMaxRunsPerSecond) {
			g_report.fail("the ui tick runs far more often than it is due: it is still polling");
		}
		g_wait = Wait{g_report, "a moment with every timer at least 600 samples off", kArmTicks};
		g_stage = Stage::Arm;
		break;
	}

	// Set the probe while every other timer is that far off, so the job's pending run is too.
	case Stage::Arm: {
		bool armed = false;
		if (!uiTimerManager.isTimerSet(kProbe)) {
			g_lead = soonestTimer();
			armed = g_lead >= kMinLeadSamples;
		}
		switch (g_wait.poll(armed)) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_probeSetAt = AudioEngine::audioSampleTimer;
			uiTimerManager.setTimer(kProbe, kProbeMs);
			g_wait = Wait{g_report, "the 2 ms probe timer firing", kFireTicks};
			g_stage = Stage::Fire;
			break;
		case WaitState::Expired:
			// The check reads this line.
			printf("UT-EARLIER armed=0\n");
			g_stage = Stage::Done;
			break;
		}
		break;
	}

	case Stage::Fire: {
		const bool fired = !uiTimerManager.isTimerSet(kProbe);
		if (g_wait.poll(fired) == WaitState::Pending) {
			break;
		}
		const auto elapsed = static_cast<int32_t>(AudioEngine::audioSampleTimer - g_probeSetAt);
		printf("UT-EARLIER armed=1 fired=%d lead=%d elapsed=%d max=%d\n", fired ? 1 : 0, static_cast<int>(g_lead),
		       static_cast<int>(elapsed), static_cast<int>(kMaxFireSamples));
		if (fired && elapsed > kMaxFireSamples) {
			g_report.fail("a timer set earlier than the job's pending run waited for that run");
		}
		g_stage = Stage::Done;
		break;
	}

	case Stage::Done:
		g_report.printResult();
		g_summaryPrinted = true;
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_ui_timer_deadline_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Settle;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_ticks = 0;
	g_wait = Wait{g_report, "a moment with every timer at least 600 samples off", kArmTicks};
}

bool deluge_scenario_ui_timer_deadline_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_ui_timer_deadline_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	g_stepDone = true;
}

bool deluge_scenario_ui_timer_deadline_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_ui_timer_deadline_failures(void) {
	return g_report.failures();
}

} // extern "C"
