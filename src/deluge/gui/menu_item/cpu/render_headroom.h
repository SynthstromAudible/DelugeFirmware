/*
 * Copyright (c) 2026 Deluge Community Firmware contributors
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */
#pragma once

#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/integer.h"
#include "gui/ui_timer_manager.h"
#include "processing/engines/audio_engine.h"

#include <cstdint>
#include <limits>

namespace deluge::gui::menu_item::cpu {

/// How close the audio render has come to not keeping up, since the menu was opened: the fewest samples that were
/// still queued for the codec when a render started, how many renders started nearly too late, and how many times the
/// codec ran out
class RenderHeadroom final : public HorizontalMenu {
public:
	class Stat final : public Integer {
	public:
		enum class Kind { MIN_QUEUED, NEAR_MISSES, UNDERRUNS };

		Stat(RenderHeadroom& headroom, Kind kind, l10n::String name, l10n::String columnLabel)
		    : Integer(name), headroom_(headroom), kind_(kind), column_label_(columnLabel) {}

		void beginSession(MenuItem*) override {
			Integer::beginSession(nullptr);
			headroom_.startTimer();
		}

		ActionResult timerCallback() override { return headroom_.timerCallback(); }
		void selectEncoderAction(int32_t) override {}
		bool selectEncoderActionIsPermitted() override { return false; }

		void getColumnLabel(StringBuf& label) override { label.append(l10n::getView(column_label_)); }

		void readCurrentValue() override { setValue(statValue()); }

	private:
		int32_t statValue() const {
			auto const& stats = AudioEngine::renderHeadroom;
			switch (kind_) {
			case Kind::MIN_QUEUED:
				return stats.renders == 0 ? 0 : static_cast<int32_t>(stats.minQueued);
			case Kind::NEAR_MISSES:
				return static_cast<int32_t>(stats.nearMisses);
			case Kind::UNDERRUNS:
				return static_cast<int32_t>(stats.underruns);
			}
			return 0;
		}

		[[nodiscard]] int32_t getMaxValue() const override { return std::numeric_limits<int32_t>::max(); }
		[[nodiscard]] deluge::gui::menu_item::RenderingStyle getRenderingStyle() const override {
			return deluge::gui::menu_item::RenderingStyle::NUMBER;
		}

		RenderHeadroom& headroom_;
		Kind kind_;
		l10n::String column_label_;
	};

	RenderHeadroom(l10n::String name, l10n::String title)
	    : HorizontalMenu(name, title, {&min_queued_, &near_misses_, &underruns_}, HorizontalMenu::Layout::FIXED),
	      min_queued_(*this, Stat::Kind::MIN_QUEUED, l10n::String::STRING_FOR_MIN_SAMPLES_QUEUED,
	                  l10n::String::STRING_FOR_MIN),
	      near_misses_(*this, Stat::Kind::NEAR_MISSES, l10n::String::STRING_FOR_NEAR_MISSES,
	                   l10n::String::STRING_FOR_NEAR),
	      underruns_(*this, Stat::Kind::UNDERRUNS, l10n::String::STRING_FOR_UNDERRUNS,
	                 l10n::String::STRING_FOR_UNDERRUNS_SHORT) {}

	void beginSession(MenuItem* navigatedBackwardFrom) override {
		AudioEngine::resetRenderHeadroom();
		HorizontalMenu::beginSession(navigatedBackwardFrom);
		startTimer();
	}

	ActionResult timerCallback() override {
		if (renderingStyle() == RenderingStyle::HORIZONTAL) {
			renderUIsForOled();
		}
		else {
			getCurrentItem()->readValueAgain();
		}
		startTimer();
		return ActionResult::DEALT_WITH;
	}

private:
	static constexpr uint32_t kRefreshIntervalMs = 500;

	void startTimer() { uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kRefreshIntervalMs); }

	Stat min_queued_;
	Stat near_misses_;
	Stat underruns_;
};

} // namespace deluge::gui::menu_item::cpu
