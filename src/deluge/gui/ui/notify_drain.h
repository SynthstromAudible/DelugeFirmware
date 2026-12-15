#pragma once
#include "base/notify/dirty_set.h"

/// @brief Which of the legacy redraw calls a drained DirtySet requires.
struct LegacyRedraw {
	bool main_rows = false, sidebar_rows = false, oled = false;
};

/// @brief Map a drained DirtySet to the legacy redraw calls it implies.
/// @param d The drained dirty set to inspect.
/// @return Which redraw calls to make.
LegacyRedraw legacy_redraw_for(const deluge::base::notify::DirtySet& d);

/// @brief What a drained DirtySet changes before anything is redrawn for it: the drum each kit's MIDI input selected,
///        and the row colours of the root that draws an instrument clip's rows. `drain_notifications` runs it first;
///        a test that drains the legacy consumer itself runs it too, so its pass is the device's.
/// @param d The drained dirty set.
void apply_drained_facts(const deluge::base::notify::DirtySet& d);

/// @brief Bridge onto the legacy renderers: drains the global DirtySet and NoticeQueue and
///        dispatches them to the legacy redraw calls and display-> calls.
///
/// Called at the top of doAnyPendingUIRendering(). [task]
void drain_notifications();

/// @brief The notices half of `drain_notifications`: every queued notice shown on legacy's display now, in order,
///        unless the guest's shell owns them. For a caller about to draw on the display itself, so a cancel queued
///        before its draw does not take the draw down. [task]
void showQueuedNotices();

/// @brief `Notice::Kind::Notification`'s legacy mapping: `display->displayNotification(title, value)`,
///        `HorizontalMenu::displayNotification`'s own call
///        (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
///
/// Both consumers of the notice queue end here: `drain_notifications()` calls it directly, and the
/// shell's `Notices::drain` reaches it through the `NotificationSink` `wireShellNotificationSink()`
/// installs (`gui/ui/shell_notification_sink.h`) -- so which of them pops a notification does not
/// change the call. [task]
/// @param title The NUL-terminated title (legacy's `param_title`).
/// @param value The NUL-terminated value; empty for a title-only notification.
void showNoticeNotification(const char* title, const char* value);

/// @brief `Notice::Kind::CancelNotification`'s legacy mapping: the guarded `cancelPopup()`
///        `HorizontalMenu::switchVisiblePage`/`endSession` make
///        (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`). Reached from both consumers, as
///        `showNoticeNotification` is. [task]
void cancelNoticeNotification();

/// @brief `Notice::Kind::CancelPopup`'s legacy mapping: `display->cancelPopup()`. Reached from both consumers: a popup
///        legacy drew before the guest became current is cancelled by whichever of them pops the cancel.
void cancelNoticePopup();

/// @brief `Notice::Kind::ClearWorking`'s legacy mapping: `display->removeWorkingAnimation()`. Reached from both
///        consumers, as `cancelNoticePopup` is.
void removeNoticeWorking();
