# deluge_resources

The shared resource provider: leases on float wavetables, built-in or read from WAV files, keyed by kind and path,
built off the audio tier and published once whole. The float instrument requests a table through the plugin
contract's `ResourceService` (`plugin/resource_service.h`); the desktop plugin serves its own leases from this
provider when the DAW has none.

Rules: include only `plugin/`, `dsp/`, `base/`, `serialization/` and the standard library (`scripts/layers.toml`,
library `plugin-resources`). A request and a release run on the main thread, a lease's `view` on any thread (acquire
loads); a build runs on the `JobRunner`, never on the audio tier. The provider reaches the host only through `seams.h`
(`JobRunner`, the file source, the table memory): the desktop's seams (`host_seams.{h,cpp}`: a worker thread, the
disk, the heap) are desktop-only, so the device build skips the library and `check_tidy`/`check_shape` skip
`host_seams.*`.

## Layout

| path | what it is |
|---|---|
| `resource_provider.{h,cpp}` | `ResourceProvider`: leases, reference counts, builds queued on the runner, built-ins kept until the provider goes |
| `seams.h` | the host seams a build runs through: who runs it, where a file's samples come from, where a table's memory lives |
| `host_seams.{h,cpp}` | the desktop's seams: one worker thread, files from disk, the heap |
| `wav_reader.{h,cpp}` | a small WAV reader for wavetable files: channel 0 and its cycle length |
