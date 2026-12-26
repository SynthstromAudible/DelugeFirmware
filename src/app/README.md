# app

The application: one `App` (`app.h`) owning the UI's services over the shell they serve, and the ui pass a scheduler
runs it by.

## The App

`App` builds the services (MIDI learn, mod knobs, global controls, the load/save and edit presenters) over one shell
and installs them into it (`install_services`). It also holds what the scenes share rather than what the shell ticks:
the note edit session and the arrangement's follow. A spec builds its own `App` over its own shell; the firmware's is
`legacy_app()` (`composition.h`), composed at boot after `setupBlankSong()`, since the services read the song.

## The ui pass

`App::ui_pass(now_ms)` is the whole of the UI's turn:

1. The settings menu's hold time, read again.
2. A board host, if one is set, may take the pass's input itself (the song-load window, below).
3. The stem-export fact: while an export runs, the lowering drops pads and encoders, and buttons still pass, so
   BACK can cancel it.
4. The board's event queue, each event lowered into the shell (`Shell::on_board_event`), after any board observer.
5. Each encoder's timed runs of edges, on the profile's ordinals (`BoardProfile::encoder_by_index`).
6. The tick: the shell's own, or a host's that runs it with what surrounds it.

It answers the shell's next deadline, absolute on the pass's clock; none means wait for input.

## The entry

`entry.h` is a scheduler's view of the pass. `deluge_app_ui_pass` runs it and answers the delay to arm
(`rearm.h`: an absolute deadline as a wrap-safe delay, floored at 1 ms). `register_ui_job` adds the pass to the app
loop as its "ui" job, woken by input and the encoders, and gives the board to the shell, which then also runs
legacy's pre-arms and BACK's long press.

What the host still supplies around the pass, each set by `register_ui_job`:

* **The tick host.** The shell still ticks inside the legacy runtime that hosts it (`ShellRuntime`); a pass that
  lowered input asks that runtime to tick soon.
* **The board observer.** It keeps what legacy still reads of the board: the held buttons, pads and SHIFT, a touch for
  the screensaver, and SHIFT's LED.
* **The host forwards and the root knobs.** The legacy root views' claims and knob presentation, run in the shell's
  routing.
* **The load window.** While a song load has taken every legacy UI down, the board is the load's, as main's dispatch
  had it: the host takes the pass's input to legacy's global handling and lowers none of it.
* **The export fact.** `stemExport.processStarted`.

`hand_input_to_legacy` undoes all of it, for a test that drives legacy's input handlers itself.
