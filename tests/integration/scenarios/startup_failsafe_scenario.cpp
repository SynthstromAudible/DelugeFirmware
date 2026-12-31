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
/// @brief Host-only C ABI for the startup fail-safe gate: drive the REAL fail-safe and require that
///        none of its file I/O begins on the interaction tier.
///
/// ## What it drives, and what it deliberately does not
///
/// The fail-safe's happy path ends in `songLoader.beginLoad()`, a song load that takes every UI down and
/// brings a root UI back, and this harness has no UI stack and no root UI. The scenario therefore drives the
/// **song-missing** path: startup mode `LASTOPENED` with no startup song recorded and no
/// `SONGS/DEFAULT.XML`, which reaches the canary creation, all the existence checks and the cleanup
/// unlink, and then returns without touching the UI.
///
/// That is not a reduced test. Those are five of the fail-safe's file operations, and which TIER they
/// run on — the whole subject of this gate — does not depend on which branch reached them.
///
/// ## `SF-TIER` is the evidence; the rest is context
///
/// It must be zero, and it is the only check that shows which tier the fail-safe's I/O ran on.
/// `SF-CHANNEL` is reported and not asserted here: a build without the byte channel honestly answers
/// 0, so it is `tests/integration/checks/startup_failsafe.py` that requires it non-zero.

#include "libdeluge/file_io.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"

#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "libdeluge/file_bytes.h"
#include "storage/byte_channel.h"
#include "storage/flash_storage.h"
#include "storage/startup_song.h"
#include "storage/startup_song_policy.h"

#include <cstdint>
#include <cstdio>

// The headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded `printf_`.
// That implementation emits through `putchar_`, which the Rust BSP builds do not define -- this harness
// links the Rust BSP and has no provider, so the alias turns every line this file writes into an
// undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(startup_failsafe);

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// The template the fail-safe falls back to, and creates when there is none. Every path it is looked for at is removed
/// before the run so the song-missing path is reached rather than the load.
constexpr const char* kDefaultSong = deluge::storage::kTemplatePaths[0];

void unlinkTemplates() {
	for (const char* path : deluge::storage::kTemplatePaths) {
		(void)deluge::io::unlink(path);
	}
}

/// Every stage has a `*Check` successor that runs one tick later.
///
/// Not decoration. After boot the fail-safe's operations are channel-backed, so the work is only
/// ENQUEUED when the entry point runs -- it executes when the channel's task next runs.
/// Reading the result in the same tick reads the state from before the operation and reports success
/// for something that has not happened.
enum class Stage : uint8_t {
	Fixture,
	FixtureCheck,
	Drive,
	DriveCheck,
	Tier,
	GiveUpArm,
	GiveUpDrive,
	GiveUpCheck,
	TemplateArm,
	TemplateDrive,
	TemplateCheck,
	Summary,
	Done,
};

/// How many ticks the machine gets to finish before the gate calls it wedged.
///
/// Comfortably above the machine's own worst case, which is `kMaxPendingTicks` per phase across six
/// phases when the channel accepts requests and never answers them. A cap below that would report a
/// legitimate slow fallback as a wedge, which is a gate failing for the wrong reason -- and it only
/// costs harness ticks in runs that are failing anyway.
constexpr int32_t kMaxDriveTicks = 5000;

/// How long the give-up stage holds every byte-channel operation, in milliseconds of the harness's virtual clock. Far
/// past the machine's 600-tick stall bound (each tick sleeps at least 1 ms) and past the stage's own drive bound below,
/// so a machine that gives up finishes well inside that bound and one that keeps waiting runs into it.
constexpr uint32_t kGiveUpLatencyMs = 30000;

/// How long the drive stage holds every byte-channel operation, in milliseconds of virtual time.
///
/// The machine runs on its own job, as often as the channel answers, so with an instant channel it can pass through
/// several phases between two scenario ticks. Holding each operation for several ticks keeps every phase -- the canary
/// write, and the window between it and the cleanup unlink -- in view of @ref observeCanaryOrdering, which samples once
/// per tick.
constexpr uint32_t kDriveLatencyMs = 20;

/// How many ticks the give-up stage gets: well above the 600-tick stall bound, well below the latency above.
constexpr int32_t kMaxGiveUpTicks = 2000;

Stage g_stage = Stage::Fixture;
/// Whether the machine has been observed in its canary-write phase yet.
bool g_sawCanaryPhase = false;
/// Whether the canary was readable ON THE CARD at the instant the machine left that phase. -1 until
/// the transition is observed, so a run that never reached it cannot look like a pass.
int32_t g_canaryOnCard = -1;
/// `illegalInline()` when the stage being measured began.
int32_t g_illegalBefore = 0;
/// The interaction-tier count the give-up stage started from.
int32_t g_giveUpTierBefore = 0;

/// Observe the ordering guarantee: by the time the machine leaves its canary-write phase, everything
/// downstream leads to the load, so the canary must ALREADY be on the card.
///
/// Checked by opening the file, not by asking the machine -- asking the machine would only confirm
/// that it believes the write landed, which is the very thing under test. Called every tick; see
/// @ref kDriveLatencyMs for why every phase lasts long enough to be seen.
void observeCanaryOrdering() {
	if (deluge::storage::startupSongAwaitingCanary()) {
		g_sawCanaryPhase = true;
		return;
	}
	if (!g_sawCanaryPhase || g_canaryOnCard >= 0) {
		return;
	}
	const char* path = deluge::storage::startupSongCanaryPath();
	auto canary = deluge::io::File::open(path, DELUGE_FILE_READ);
	g_canaryOnCard = canary.has_value() ? 1 : 0;
	if (canary.has_value()) {
		(void)canary->close();
	}
}
int32_t g_templateTierBefore = 0;
bool g_templateCreated = false;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SF"};
/// The wait of the leg running; each leg that waits starts its own.
Wait g_wait{g_report, "the fail-safe machine finishing", kMaxDriveTicks};

void runTick() {
	switch (g_stage) {
	case Stage::Fixture:
		// LASTOPENED with no startup song recorded, and no template to fall back to. That combination
		// reaches the canary creation, every existence check and the cleanup unlink, and returns
		// before a root view opens -- which this harness cannot survive, having no views.
		FlashStorage::defaultStartupSongMode = StartupSongMode::LASTOPENED;
		unlinkTemplates();
		g_stage = Stage::FixtureCheck;
		break;

	case Stage::FixtureCheck:
		g_stage = Stage::Drive;
		break;

	case Stage::Drive:
		// The REAL entry point, never the layer underneath it: this gate's whole subject is which
		// tier that entry point does its I/O on, so a gate that reached past it would test a path
		// the product never takes.
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		deluge_file_bytes_set_latency_ms(kDriveLatencyMs);
		g_wait = Wait{g_report, "the fail-safe machine finishing", kMaxDriveTicks};
		deluge::storage::armStartupSong();
		g_stage = Stage::DriveCheck;
		break;

	case Stage::DriveCheck:
		// The machine is phased now, so one tick is not enough: wait until it has finished before
		// reading the tier count, or the count would be read partway through and report whatever
		// happened to have run. Bounded so a wedged machine fails the gate rather than hanging it.
		if (g_wait.poll(deluge::storage::startupSongIdle()) == WaitState::Pending) {
			break;
		}
		deluge_file_bytes_set_latency_ms(0);
		g_stage = Stage::Tier;
		break;

	case Stage::Tier: {
		// Reported, never asserted here: a build without the channel honestly answers 0, and failing on
		// that would fail that build for doing exactly what it is supposed to do.
		// `tests/integration/checks/startup_failsafe.py` is what requires this to be non-zero.
		const int32_t confirmed = deluge::storage::startupSongCanaryConfirmed() ? 1 : 0;
		printf("SF-ORDER canaryOnCard=%d confirmedBeforeAdvancing=%d\n", g_canaryOnCard, confirmed);
		if (confirmed != 1) {
			// The half that can be tested. The card check below proves the canary is THERE; this
			// proves the machine WAITED for it rather than reaching that state by luck, which on a
			// host where the channel completes within a tick is the only way to tell the two apart.
			g_report.fail("ORDER the machine advanced past the canary write without a terminal answer");
		}
		if (g_canaryOnCard != 1) {
			// THE ORDERING GUARANTEE. A canary that has not landed when the machine allows the load to
			// proceed is precisely the failure the fail-safe exists to prevent: the device dies
			// mid-load, no canary survives, and the next boot retries the same song.
			g_report.fail("ORDER the canary was not on the card when the load was allowed to proceed");
		}
		printf("SF-CHANNEL served=%d\n", deluge::storage::bytes::channelServedOps());

		const int32_t violations = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Startup);
		printf("SF-TIER violations=%d\n", violations);
		if (violations != 0) {
			// Fail-safe I/O on the interaction tier is the defect this gate exists to catch.
			g_report.fail("TIER startup fail-safe I/O ran on the interaction tier");
		}
		const int32_t inlineRan = deluge::storage::bytes::inlineRuns();
		printf("SF-INLINE ok=%d ran=%d\n", (int)(inlineRan == 0), (int)inlineRan);
		if (inlineRan != 0) {
			g_report.fail("INLINE a settings read still took the blocking arm");
		}
		const int32_t illegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		printf("SF-ILLEGAL illegal=%d\n", illegal);
		if (illegal != 0) {
			g_report.fail("ILLEGAL a fail-safe operation was refused for want of a legal place to run");
		}
		g_stage = Stage::TemplateArm;
		break;
	}

	case Stage::GiveUpArm:
		// The channel accepts the machine's first request and then sits on it far past the stall bound. After boot
		// there is nowhere legal to redo it, so the machine must give up: presence Unusable, no canary written, and
		// the machine finished.
		// This scenario is compiled into every app build, but the knob exists only on the host.
		deluge_file_bytes_set_latency_ms(kGiveUpLatencyMs);
		(void)deluge::io::unlink(deluge::storage::startupSongCanaryPath());
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		g_giveUpTierBefore = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Startup);
		g_wait = Wait{g_report, "the give-up stage finishing", kMaxGiveUpTicks};
		deluge::storage::armStartupSong();
		g_stage = Stage::GiveUpDrive;
		break;

	case Stage::GiveUpDrive:
		if (g_wait.poll(deluge::storage::startupSongIdle()) == WaitState::Pending) {
			break;
		}
		g_stage = Stage::GiveUpCheck;
		break;

	case Stage::GiveUpCheck: {
		deluge_file_bytes_set_latency_ms(0);
		const bool finished = !g_wait.expired();
		const int32_t illegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		const int32_t tier =
		    deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Startup) - g_giveUpTierBefore;
		auto canary = deluge::io::File::open(deluge::storage::startupSongCanaryPath(), DELUGE_FILE_READ);
		const bool canaryOnCard = canary.has_value();
		if (canary.has_value()) {
			(void)canary->close();
		}
		printf("SF-GIVEUP ticks=%d finished=%d illegal=%d tier=%d canary=%d latencyMs=%u\n", g_wait.ticks(),
		       (int)finished, illegal, tier, (int)canaryOnCard, (unsigned)kGiveUpLatencyMs);
		if (illegal != 1) {
			g_report.fail("GIVEUP expected exactly one refused operation (the stalled existence check), got %d",
			              illegal);
		}
		if (tier != 0) {
			g_report.fail("GIVEUP startup fail-safe I/O ran on the interaction tier while giving up");
		}
		if (canaryOnCard) {
			g_report.fail("GIVEUP a canary is on the card though the machine could not tell whether one was there");
		}
		g_stage = Stage::Summary;
		break;
	}

	case Stage::TemplateArm:
		// The one Missing branch that WRITES. StartupSongMode::TEMPLATE makes `usingTemplate` true, which is what
		// routes CheckCanary -> CheckTemplate at all (`nextStartupPhase` (`startup_song_policy.cpp`)); with no canary
		// and no template on the card, CheckTemplate answers Missing and the machine CREATES the template --
		// StartupPhase::WriteTemplate, which stages the document and writes it through the byte channel.
		//
		// Nothing reached this before: the existing legs run LASTOPENED, so `usingTemplate` is false and
		// CheckTemplate is skipped entirely -- the template write was never reached by this gate without
		// this leg.
		FlashStorage::defaultStartupSongMode = StartupSongMode::TEMPLATE;
		unlinkTemplates();
		(void)deluge::io::unlink(deluge::storage::startupSongCanaryPath());
		g_templateTierBefore = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Startup);
		g_wait = Wait{g_report, "the template leg finishing", kMaxDriveTicks};
		deluge::storage::armStartupSong();
		g_stage = Stage::TemplateDrive;
		break;

	case Stage::TemplateDrive:
		// Catch the template the moment it lands, then REMOVE it again. The claim of this leg is that the
		// write happens off the interaction tier -- but leaving the file there sends the machine on through
		// CheckSong to BeginLoad, and opening a root view is what this harness cannot survive (see Fixture). The
		// canary write sits between those phases, which is the window this uses.
		if (!g_templateCreated
		    && deluge::io::presence_from_open(deluge::io::File::open(kDefaultSong, DELUGE_FILE_READ)).value_or(false)) {
			g_templateCreated = true;
			(void)deluge::io::unlink(kDefaultSong);
		}
		if (g_wait.poll(deluge::storage::startupSongIdle()) == WaitState::Pending) {
			break;
		}
		g_stage = Stage::TemplateCheck;
		break;

	case Stage::TemplateCheck: {
		const bool finished = !g_wait.expired();
		const bool made = g_templateCreated;
		const int32_t tier =
		    deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Startup) - g_templateTierBefore;
		printf("SF-TEMPLATE finished=%d created=%d tier=%d ticks=%d\n", (int)finished, (int)made, (int)tier,
		       (int)g_wait.ticks());
		if (!made) {
			g_report.fail("TEMPLATE no template was created, so this leg proves nothing");
		}
		if (tier != 0) {
			g_report.fail("TEMPLATE the template write ran on the interaction tier");
		}
		g_stage = Stage::GiveUpArm;
		break;
	}

	case Stage::Summary:
		g_report.printResult();
		// Piped into a script stdout is block-buffered and the harness exits without flushing C
		// stdio, so without this the entire gate output vanishes while the run reports success.
		fflush(stdout);
		g_summaryPrinted = true;
		g_stage = Stage::Done;
		break;

	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_startup_failsafe_begin(void) {
	// Line-buffer stdout: piped into a script it is block-buffered by default. See the flush above.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Fixture;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_sawCanaryPhase = false;
	g_canaryOnCard = -1;
	g_illegalBefore = 0;
	g_giveUpTierBefore = 0;
}

bool deluge_scenario_startup_failsafe_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_startup_failsafe_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	// No direct call to deluge::storage::startupSongRoutine() here: this harness's `app_loop` task runs the real
	// "startup failsafe" job, which runs only when arming, a phase change, the channel's answer or its stall bound's
	// deadline asks for it. Pumping it from here every tick would let the gate pass with those requests deleted.
	observeCanaryOrdering();
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_startup_failsafe_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_startup_failsafe_failures(void) {
	return g_report.failures();
}

} // extern "C"
