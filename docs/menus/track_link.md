Makes a track's knobs and parameter menus edit every clip of the track at once. Found in the Actions menu of a sound,
kit, kit row, audio clip or MIDI clip. On by default: every new track starts with it on, and so does every track of a
song saved before Track Link existed.

- With Track Link on, turning a knob or a learned MIDI controller, or editing a parameter, changes the track's shared
  value, which every clip of the track follows. A clip set differently from the others keeps its difference, and its
  automation keeps its shape, moving with the shared value.
- Turning Track Link on or off doesn't change any values.
- Recording automation, and editing automation steps, still changes only the clip being edited.
- A patch cable added with Track Link on is added to every clip of the track. If a clip of the track has no free
  patch cable slot, it's added to none, showing Too many patch cables.
- A learned MIDI controller or MIDI Follow moved while the song file is being written, after any audio files are
  collected, changes its parameter once it's written, as if moved then, so the file keeps the track's shared values
  as they were when writing began. The knobs and buttons already wait for a save to finish. Recording automation
  still records at once, where it's played, as does MIDI played into a clip, e.g. a CC a MIDI clip records; each is
  saved if that value hasn't been saved yet.
- Track Link is saved with the track in the song.
