# app

The application: one `App` (`app.h`) owning the UI's services over the shell they serve, and the ui pass a scheduler
runs it by.

## The App

`App` builds the services (MIDI learn, mod knobs, global controls, the load/save and edit presenters) over one shell
and installs them into it (`install_services`). It also holds what the scenes share rather than what the shell ticks:
the note edit session and the arrangement's follow. A spec builds its own `App` over its own shell; the firmware's is
`application()` (`composition.h`), composed at boot after `setupBlankSong()`, since the services read the song.

## The ui pass

`App::ui_pass(now_ms)` is the whole of the UI's turn:

1. The settings menu's hold time, read again.
2. The stem-export fact: while an export runs, the lowering drops pads and encoders, and buttons still pass, so
   BACK can cancel it.
3. The board's event queue, each event lowered into the shell (`Shell::on_board_event`).
4. Each encoder's timed runs of edges, on the profile's ordinals (`BoardProfile::encoder_by_index`).
5. The tick: the shell's own (a spec's `App`), or the one the host set (`App::set_tick`).
6. The engine's decisions from what the pass left held (`send_engine_decisions`).

It answers the shell's next deadline, absolute on the pass's clock; none means wait for input.

## The entry

`entry.h` is a scheduler's view of the pass. `deluge_app_ui_pass` runs it and answers the delay to arm
(`rearm.h`: an absolute deadline as a wrap-safe delay, floored at 1 ms). `register_ui_job` adds the pass to the app
loop as its "ui" job, woken by input and the encoders, and sets what surrounds it:

* **The tick.** Between songs the pass routes the input itself; otherwise input asks the UI host's own job
  (`UiHost`, `app/ui_host.h`) to tick soon, the root view's tick or the guest's, whichever has the shell
  (`app/hosts.h`).
* **The load window.** While a song load has taken the UI down, LOAD and SELECT are the load's
  (`Shell::set_load_window_hooks`), as main's dispatch had it.
* **The export fact.** `stemExport.processStarted`.
* **The host forwards and the root knobs.** The root views' claims and knob presentation, in the shell's routing.
* **The remote display.** The frames the shell sends, mirrored over MIDI SysEx.
