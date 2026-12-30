# deluge_base_notify

The model→UI notification channel: `DirtySet` (facts, pointer-free) and `NoticeQueue`
(presentation requests, copied payloads).

Rules: include nothing but `base/notify/**` and the standard library; `raise*`/`push` are [any]
(atomic, allocation-free, no UI symbols); `drain`/`pop` are [task]. `deluge_base_notify` stores
`int16_t error_code` / `uint16_t string_id`; the typed conversions live in
`src/deluge/util/notify.h`. The layers below the UI raise `Message` codes (`base/notify/message.h`), never words: a code rides in
`string_id` above `kMessageIdBase`, and the UI's text lookup says it where the notice is shown, through the map
`ui/scenes/services/message_text.h` (a code to its `TextId`). The UI raises its own text ids through
`ports/string_notice.h`.

## Usage

**Facts** (`base/notify/dirty_set.h`) — a model-side fact that a redraw is owed, raised from any
context:

```cpp
#include "base/notify/dirty_set.h"

deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
deluge::base::notify::raise_clip(deluge::base::notify::Dirty::ClipContent, session_clip_index);
```

`Clip::notify_content_changed()` (`src/deluge/model/clip/clip.h`) is the usual way to raise
`Dirty::ClipContent`: it looks the clip up in `currentSong->sessionClips` and calls
`raise_clip()` when it finds a session index, `raise()` otherwise.

**Notices** (`base/notify/notice_queue.h`) are presentation requests with a copied payload. The
library's own entry points store plain integers:

```cpp
#include "base/notify/notice_queue.h"

deluge::base::notify::notice_error_code(static_cast<int16_t>(Error::FILE_NOT_FOUND));
deluge::base::notify::notice_text("Undo", deluge::base::notify::Notice::Kind::Console);
deluge::base::notify::notice_string(static_cast<uint16_t>(deluge::ui::l10n::TextId::Undo),
                                    deluge::base::notify::Notice::Kind::Text,
                                    std::to_underlying(deluge::base::notify::PopupType::Swing));
```

Callers almost always want the typed layer instead — `src/deluge/util/notify.h`, which knows
`Error` and `Message` so callers don't cast by hand:

```cpp
#include "util/notify.h"

deluge::base::notify::notice(Error::INSUFFICIENT_RAM);                        // -> error popup + console line
deluge::base::notify::notice(deluge::base::notify::Message::SdCardError, deluge::base::notify::Notice::Kind::Console);
deluge::base::notify::notice("Loading sample failed");                        // computed/literal text, Kind::Text popup
deluge::base::notify::notice_cancel_popup();
deluge::base::notify::notice_working("Loading");
deluge::base::notify::notice_clear_working();
```

A popup type (`base/notify/popup_type.h`'s `PopupType`) travels as its bare value,
`std::to_underlying(PopupType::Swing)`. `popup_type == 0` means "unspecified"; the drain maps that to
`PopupType::General`, not `PopupType::None`.

## The drain

`drain_notifications()` (`src/deluge/ports/notify_drain.cpp`) runs in task context, from the app's
"pending UI" job (`src/app/entry.cpp`, every 20 ms), before that job asks whether the pads' output has room: a notice
is never held back by pad output, and the drain's ring is 16 deep, so one held long enough would be lost. Besides
draining the legacy consumer's `DirtySet` and applying the facts only the host acts on (a kit's MIDI-selected row, the
row colours' device hook, the fill peek), every pass it:

- runs the song actions the song menu left pending and opens stem export's DONE window when one was asked for;
- asks for a whole-screen redraw when a drained fact changes the OLED (`ports::view::redraw_screen`);
- hands `AudioEngine::cull_alert_pending` to `GlobalControls::request_play_alert` and arms the shell's tick — the flag
  has no `Dirty` bit, so the drain checks it unconditionally;
- between songs, shows the notices with no scene up;
- wakes the shell for facts, notices or outcomes it has not yet taken.

A text `Notice` with `persistent` set stays until something removes it (legacy's `numFlashes 0`) instead of timing
out. A popup raised with `notice_popup` carries a `PopupToken`: its owner asks `popup_up(token)` whether that popup is
still up, which turns false once it times out, is cancelled, or anything else takes the one popup slot. A push into
`notices()` takes the slot at once, so a reader in the same frame already sees it.

## Deferred sites

Every model site reports through a notice; `scripts/check_layer_rules.py`'s `model-calls-display` rule keeps the
model off a display of its own. A notice raised on a path that never returns to the tick (a fatal allocation
failure, a contract failure) never drains, so it never shows; each such site is marked
`// NOTIFY-DEFERRED: <reason>` until the shell can show a notice from there.

Two ratchets track the direction per file, and a count may only shrink: `scripts/layers.toml`'s
`model-includes-ui` and `notify-is-leaf` include rules (`scripts/check_layers.py`, baseline
`scripts/layers_baseline.txt`, which also holds `src/ui/gfx` to the standard library), and
`scripts/check_layer_rules.py`'s `model-calls-ui` and `model-calls-display` symbol rows (baseline
`scripts/layer_rules_baseline.txt`).
