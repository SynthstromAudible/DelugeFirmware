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

// The model's host hooks for the device and the host app: model memory comes from the fast heap, as the app's
// fast_allocator containers' does; running out throws the app's out-of-memory exception, so the app's handlers catch
// it; and a structural edit of a container the render walks in the model (deluge::bridge::holdsRender()) excludes
// the render exactly as AudioExcludedSection does. Every structural edit reports to the structural-edit probe.

#include "definitions.h"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "playback/move_section.h"
#include "processing/engines/model_retire.h"
#include "project/edit_guard.h"
#include "project/model_memory.h"
#include "util/exceptions.h"
#include "util/render_model_writes.h"
#include "util/structural_edit_probe.h"
import std.compat;

namespace deluge::project {

[[noreturn]] void model_out_of_memory() {
	throw deluge::exception::BAD_ALLOC;
}

} // namespace deluge::project

extern "C" void* deluge_model_alloc(std::size_t bytes, std::size_t alignment) noexcept {
	deluge::note_model_allocation();
	return deluge::memory::alloc_fast(bytes, alignment);
}

extern "C" void deluge_model_free(void* p, std::size_t /*alignment*/) noexcept {
	deluge::memory::dealloc(p);
}

extern "C" void deluge_model_retire(deluge::project::RetireLink* link) noexcept {
	// The render may be reading a published payload the interaction tier lets go of. The storage tier builds models
	// the render does not read yet, and the render holds no payload: theirs go at once.
	if (deluge_tier_current() != DELUGE_TIER_INTERACTION) {
		link->destroy(link);
		return;
	}
	AudioEngine::retireModel(link);
}

namespace deluge::bridge {

/// @brief The probe's container for an edit of @p kind.
constexpr StructuralContainer containerOf(project::ModelEdit kind) {
	using project::ModelEdit;
	switch (kind) {
	case ModelEdit::ParamStore:
		return StructuralContainer::PARAM_STORE;
	case ModelEdit::NodeKernel:
		return StructuralContainer::NODE_KERNEL;
	case ModelEdit::NodesAtIndex:
	case ModelEdit::LaneNodes:
		return StructuralContainer::LANE_NODES;
	case ModelEdit::RowRecord:
		return StructuralContainer::ROW_RECORD;
	case ModelEdit::RowListUnwalked:
		return StructuralContainer::ROW_LIST;
	case ModelEdit::Settings:
		return StructuralContainer::SETTINGS_RECORD;
	case ModelEdit::ClipRecord:
		return StructuralContainer::CLIP_RECORD;
	case ModelEdit::Nodes:
	case ModelEdit::Records:
	case ModelEdit::RowList:
		break;
	}
	return StructuralContainer::ORDERED_POS_VECTOR;
}

/// @brief Whether an edit of @p kind holds the render off: as the probe's rule for its container says. The render reads
/// lanes, param stores, note rows' records and melodic clips' row lists only through what is published to it, so their
/// edits run with it live; it still walks a kit's or a take's row list, the records and the topology in the model.
constexpr bool holdsRender(project::ModelEdit kind) {
	return deluge::holdsRender(containerOf(kind));
}

static_assert(holdsRender(project::ModelEdit::Nodes) && holdsRender(project::ModelEdit::Records)
              && holdsRender(project::ModelEdit::RowList));
// The render still writes a clip's records on its tick: W4 moves those writes off it and flips this
static_assert(holdsRender(project::ModelEdit::ClipRecord));
static_assert(!holdsRender(project::ModelEdit::LaneNodes) && !holdsRender(project::ModelEdit::NodeKernel)
              && !holdsRender(project::ModelEdit::NodesAtIndex) && !holdsRender(project::ModelEdit::ParamStore)
              && !holdsRender(project::ModelEdit::RowRecord) && !holdsRender(project::ModelEdit::Settings)
              && !holdsRender(project::ModelEdit::RowListUnwalked));

} // namespace deluge::bridge

namespace {

/// Edits begun and not yet ended in the calling context, held or not. Per thread on the host (each thread's edits are
/// its own), a plain global on the device, as the excluded depth is.
#ifdef DELUGE_HOST
thread_local int32_t g_editDepth = 0;
#else
int32_t g_editDepth = 0;
#endif

#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
/// The outermost held edit on the interaction tier: the site it is timed under (a record edit's with the source line
/// that opened it), and when it began.
struct HeldEdit {
	const char* site{nullptr};
	const char* file{nullptr};
	uint32_t line{0};
	uint64_t startUs{0};
};
HeldEdit g_heldEdit{};
/// Edits that excluded the render, since boot (deluge_model_edits_held()).
std::atomic<uint32_t> g_editsHeld{0};

/// The span site an outermost held edit of @p kind (one deluge::bridge::holdsRender() holds) is timed under.
const char* span_site(deluge::project::ModelEdit kind) {
	switch (kind) {
	case deluge::project::ModelEdit::Records:
		return "edit:records";
	default:
		return "edit:nodes";
	}
}
#endif

} // namespace

#ifdef DELUGE_HOST
extern "C" bool deluge_model_edit_enter(uint8_t kind, const char* file, uint32_t line) noexcept {
#else
extern "C" bool deluge_model_edit_enter(uint8_t kind) noexcept {
	[[maybe_unused]] constexpr const char* file = nullptr; // the device keeps no site
	[[maybe_unused]] constexpr uint32_t line = 0;
#endif
	g_editDepth++;
	if (!deluge::bridge::holdsRender(static_cast<deluge::project::ModelEdit>(kind))) {
		return false;
	}
	const bool entered = deluge_audio_exclude_enter();
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	if (entered) {
		g_editsHeld.fetch_add(1, std::memory_order_relaxed);
	}
	if (entered && deluge_audio_excluded_depth() == 1 && deluge_tier_current() == DELUGE_TIER_INTERACTION) {
		const auto edit = static_cast<deluge::project::ModelEdit>(kind);
		const bool sited = edit == deluge::project::ModelEdit::Records && file != nullptr;
		g_heldEdit = {.site = span_site(edit),
		              .file = sited ? file : nullptr,
		              .line = sited ? line : 0,
		              .startUs = deluge::playback::MaskedSpan::nowUs()};
	}
#else
	(void)kind;
#endif
	return entered;
}

extern "C" void deluge_model_edit_exit(bool entered) noexcept {
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	// Timed inside the hold, so the span counts no render block run as it lifts.
	if (entered && deluge_audio_excluded_depth() == 1 && g_heldEdit.site != nullptr) {
		deluge::playback::MaskedSpan::record(
		    g_heldEdit.site, static_cast<uint32_t>(deluge::playback::MaskedSpan::nowUs() - g_heldEdit.startUs),
		    g_heldEdit.file, g_heldEdit.line);
		g_heldEdit = {};
	}
#endif
	deluge_audio_exclude_exit(entered);
	g_editDepth--;
}

extern "C" int32_t deluge_model_edit_depth() noexcept {
	return g_editDepth;
}

extern "C" uint32_t deluge_model_edits_held() noexcept {
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	return g_editsHeld.load(std::memory_order_relaxed);
#else
	return 0;
#endif
}

extern "C" void deluge_model_row_list_reached(bool walked) noexcept {
#ifdef DELUGE_HOST
	if (!walked && deluge::memory::onRenderTier()) {
		deluge::render_row_list_read(); // the render reached a list whose edits no longer hold it
	}
#else
	static_cast<void>(walked);
#endif
}

extern "C" void deluge_model_note_structural_edit(uint8_t kind) noexcept {
	using deluge::project::ModelEdit;
	const auto edit = static_cast<ModelEdit>(kind);
	switch (edit) {
	case ModelEdit::NodesAtIndex:
		deluge::noteIndexedNodeEdit(g_editDepth);
		break;
	case ModelEdit::Nodes:
	case ModelEdit::ParamStore:
	case ModelEdit::NodeKernel:
	case ModelEdit::LaneNodes:
	case ModelEdit::Records:
	case ModelEdit::RowRecord:
	case ModelEdit::RowList:
	case ModelEdit::RowListUnwalked:
	case ModelEdit::Settings:
	case ModelEdit::ClipRecord:
		break;
	}
	deluge::noteStructuralEdit(deluge::bridge::containerOf(edit));
}
