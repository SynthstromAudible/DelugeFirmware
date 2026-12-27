#include "gui/ui/shell_host/engine_view.h"

#include "definitions_cxx.hpp"
#include "instruments/float/drawing/resonator_drawing.h"
#include "instruments/float/drawing/warp_drawing.h"
#include "instruments/float/drawing/wfm_drawing.h"
#include "io/midi/mapping_index_stale.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "plugin/types/engine_drawing.h"
#include "plugin/types/engine_view.h"
#include "processing/dx7/dx_patch.h"
#include "processing/engines/engine_watch.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/multi_range/multi_range.h"
#include "synth/engines/drawing/classic_drawing.h"
#include "synth/engines/drawing/frame_cache.h"
import deluge.instruments.modern.audio.rows;
#include "ui/scenes/bind/ports/engine_view.h"

import std.compat;

namespace deluge::gui::shell_host {
namespace {

using deluge::plugin::DrawingKind;
using deluge::plugin::EngineKind;
using deluge::plugin::EngineView;
using deluge::ui::scenes::bind::DrawingRequest;
using deluge::ui::scenes::bind::EngineDrawing;
using deluge::ui::scenes::bind::EngineLive;
namespace classic = deluge::synth::drawing;
namespace floats = deluge::instruments::fp::drawing;

/// The synth @p owner names in the current song; null when gone (or not a synth: kit drums are not watched yet).
Sound* sound_of(const project::OwnerId& owner) {
	if (currentSong == nullptr || owner.kind != project::OwnerId::Kind::INSTRUMENT) {
		return nullptr;
	}
	Sound* found = nullptr;
	model::for_each_output(*currentSong, [&](Output& output) {
		if (found == nullptr && output.type == OutputType::SYNTH && output.id() == owner.id) {
			found = static_cast<SoundInstrument*>(&output);
		}
	});
	return found;
}

bool is_float(EngineKind kind) {
	return kind == EngineKind::FloatWarp || kind == EngineKind::FloatWfm || kind == EngineKind::FloatResonator;
}

/// What @p r draws for an engine of @p kind: the table beside that engine's drawing functions.
DrawingKind drawing_of(EngineKind kind, DrawingRequest r) {
	switch (kind) {
	case EngineKind::FloatWarp:
		return r.turned ? floats::warp_drawing_for(r.param_id) : floats::warp_overview();
	case EngineKind::FloatWfm:
		return r.turned ? floats::wfm_drawing_for(r.param_id) : floats::wfm_overview();
	case EngineKind::FloatResonator:
		return r.turned ? floats::resonator_drawing_for(r.param_id) : floats::resonator_overview();
	default:
		return r.turned ? classic::drawing_for(kind, r.param_id) : classic::overview_for(kind);
	}
}

/// A classic sound's drawing data from @p view (its params and extra).
class ClassicFill {
public:
	ClassicFill(Sound& sound, const EngineView& view, EngineDrawing& out)
	    : sound_{&sound}, values_{view.params.data(), view.param_count}, extra_{view.extra}, out_{&out} {}

	void fill(DrawingRequest r) {
		switch (out_->kind) {
		case DrawingKind::CyclePair:
			classic::source_cycle(sound_->oscType(0), values_, 0, out_->a);
			classic::source_cycle(sound_->oscType(1), values_, 1, out_->b);
			break;
		case DrawingKind::Cycle:
			classic::ring_cycle(sound_->oscType(0), sound_->oscType(1), values_, out_->a);
			classic::source_cycle(sound_->oscType(0), values_, 0, out_->b);
			break;
		case DrawingKind::TurnedCycle: {
			const uint8_t source = classic::turned_source(r.param_id);
			classic::source_cycle(sound_->oscType(source), values_, source, out_->a);
			break;
		}
		case DrawingKind::OpBoxes:
			op_boxes();
			break;
		case DrawingKind::Sample:
			std::ranges::copy(std::span{extra_}.first(out_->marks.size()), out_->marks.begin());
			break;
		case DrawingKind::Table:
		case DrawingKind::TurnedTable:
			table(r.turned ? classic::turned_source(r.param_id) : 0);
			break;
		default:
			break;
		}
	}

private:
	void op_boxes() {
		if (sound_->getSynthMode() == SynthMode::Fm) {
			std::array<classic::OpBoxLevel, 4> boxes{};
			classic::fm_boxes(values_, extra_, boxes);
			put_boxes(std::span{boxes});
			return;
		}
		const DxPatch* patch = sound_->dx7Patch.get();
		// The patch's algorithm byte, 0 to 31 (dx7::Voice reads it from the same place)
		constexpr std::size_t kAlgorithmByte = 134;
		const uint8_t algorithm = patch != nullptr ? patch->params[kAlgorithmByte] : 0;
		std::array<classic::OpBoxLevel, 6> boxes{};
		std::array<classic::DxLink, 8> links{};
		uint8_t link_count = 0;
		int8_t feedback = -1;
		classic::dx7_boxes(algorithm, extra_, boxes, links, link_count, feedback);
		put_boxes(std::span{boxes});
		for (uint8_t k = 0; k < link_count; ++k) {
			out_->grid[2 * k] = links[k].from;
			out_->grid[(2 * k) + 1] = links[k].to;
		}
		out_->y = link_count;
		out_->z = feedback;
	}

	void put_boxes(std::span<const classic::OpBoxLevel> boxes) {
		for (std::size_t k = 0; k < boxes.size(); ++k) {
			out_->marks[k] = boxes[k].level;
			out_->carriers |= boxes[k].carrier ? static_cast<uint8_t>(1U << k) : 0;
		}
	}

	/// Source @p s's wavetable's cached frames, and its position from the wave index.
	void table(uint8_t s) {
		MultiRange* range = sound_->sourceResources[s].getRange(60);
		const AudioFileHolder* holder = range != nullptr ? range->getAudioFileHolder() : nullptr;
		const classic::FrameCache* cache =
		    holder != nullptr && holder->audioFile != nullptr ? classic::frame_cache_for(holder->audioFile) : nullptr;
		if (cache == nullptr) {
			out_->kind = DrawingKind::None; // a table not built yet draws nothing
			return;
		}
		for (std::size_t k = 0; k < cache->frames.size(); ++k) {
			std::ranges::copy(cache->frames[k], out_->frames.begin() + static_cast<std::ptrdiff_t>(k * 128));
		}
		out_->frame_count = static_cast<uint8_t>(cache->frames.size());
		out_->x = classic::table_position(values_, s);
	}

	Sound* sound_;
	std::span<const float> values_;
	std::span<const float> extra_;
	EngineDrawing* out_;
};

/// A float layer's drawing data from @p view: its row values and extra. Warp's cycles need the instrument's own sound,
/// which no track holds yet: they draw empty until the float instrument is a track's sound.
void fill_float(const EngineView& view, DrawingRequest r, EngineDrawing& out) {
	const std::span<const float> values{view.params.data(), view.param_count};
	const auto value = [&](uint32_t id) { return id < values.size() ? values[id] : 0.0F; };
	switch (out.kind) {
	case DrawingKind::OpGrid: {
		std::array<float, 36> depth{};
		std::array<float, 6> output{};
		floats::wfm_grid(values, depth, output, out.carriers);
		out.grid = depth;
		std::ranges::copy(output, out.marks.begin());
		break;
	}
	case DrawingKind::ResonatorString:
		floats::resonator_string(values, view.extra[0], 1.0F, out.a);
		out.x = value(instruments::modern::audio::rows::kResonatorPosition);
		break;
	case DrawingKind::TurnedDecay:
		out.x = value(r.param_id);
		out.y = floats::resonator_decay_point(values);
		break;
	case DrawingKind::TurnedModes:
	case DrawingKind::TurnedSignedDepth:
	case DrawingKind::TurnedTable:
		out.x = value(r.param_id);
		break;
	default:
		break;
	}
}

class HostEngineView final : public deluge::ui::scenes::bind::EngineViewPort {
public:
	void watch(project::OwnerId sound, uint8_t layer) override {
		processing::watch({.sound = sound, .layer = layer, .any = true, .serial = ++serial_});
		watched_ = sound;
		watching_ = true;
		song_ = songGeneration(); // an owner id is the song's own: another song's same id is another sound
		record_ = {};             // the last sound's record is not this one's
	}

	void unwatch() override {
		processing::watch({.serial = ++serial_});
		watching_ = false;
		record_ = {};
	}

	[[nodiscard]] EngineLive live() const override {
		refresh();
		return {.sounding = watching_ && song_ == songGeneration() && record_.sounding, .sequence = sequence_};
	}

	void draw(DrawingRequest r, EngineDrawing& out) override {
		out = {};
		if (watching_ && song_ != songGeneration()) {
			unwatch(); // the song it watched is gone
		}
		if (!watching_) {
			return;
		}
		refresh();
		Sound* sound = sound_of(watched_);
		if (record_.sounding && is_float(record_.kind)) {
			out.kind = drawing_of(record_.kind, r);
			fill_float(record_, r, out);
			return;
		}
		if (sound == nullptr) {
			return; // gone, or never a synth
		}
		EngineView view{};
		if (record_.sounding) {
			view = record_;
		}
		else {
			// Nothing sounds: the knobs, as a voice would start from them
			ParamManagerForTimeline* manager = sound->playedParams();
			if (manager == nullptr) {
				return;
			}
			std::array<int32_t, classic::kLocalParams> finals{};
			sound->restingLocalFinals(*manager, finals);
			view.kind = sound->engineViewKind();
			view.param_count = static_cast<uint16_t>(classic::kLocalParams);
			std::ranges::transform(finals, view.params.begin(), [](int32_t w) { return static_cast<float>(w); });
			std::ranges::fill(view.extra, std::numeric_limits<float>::quiet_NaN());
		}
		out.kind = drawing_of(view.kind, r);
		ClassicFill{*sound, view, out}.fill(r);
	}

private:
	/// Takes the newest record, if one came, and its count.
	void refresh() const {
		auto& slot = processing::engine_view_observation();
		if (std::optional<EngineView> newest = slot.take_new(); newest.has_value() && newest->watch == serial_) {
			record_ = *newest;
		}
		sequence_ = slot.sequence();
	}

	project::OwnerId watched_{};
	bool watching_ = false;
	uint32_t serial_ = 0; ///< Counts watches and unwatches; a record made under an earlier one is dropped.
	uint32_t song_ = 0;   ///< The song generation the watch was made in.
	mutable EngineView record_{};
	mutable uint32_t sequence_ = 0;
};

} // namespace

deluge::ui::scenes::bind::EngineViewPort& engine_view() {
	static HostEngineView host;
	return host;
}

} // namespace deluge::gui::shell_host
