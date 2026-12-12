Puts the parameter values of the clip being edited back to its track's values: those its instrument was loaded or
saved with, as changed since by Track Link edits. Found in the Actions menu of a sound, kit, kit row, audio clip or
MIDI clip, and of the song. Confirm to reset, or press Back to leave everything as it was. Undo puts the values back.

- Resets the clip's parameter values, including MIDI CCs and patch cable strengths. Expression, e.g. MPE pressure, has
  no value to go back to and is left as it is.
- Patch cables whose track value is zero are removed unless they're automated, and ones the clip lacks are added back.
  A cable added with Track Link on has a track value, so it stays.
- Automation keeps its shape, moving with the value it plays over. The song's tempo automation holds its tempos.
- Only the clip being edited, or the selected kit row, is reset. Other clips of the same track keep their values.
- From the song's Actions menu, only the song's own parameters are reset.
- It resets values only: samples, oscillator types and other settings stay as they are.
