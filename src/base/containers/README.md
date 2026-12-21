# deluge.base.containers

Containers the standard library lacks, for code on every layer: free of the device heaps (each takes its allocator as
a parameter) and of any platform header, so they build for the device and the host alike.

- `segmented_vector.cppm` — `SegmentedVector<T, N, Alloc>`: a growable vector in fixed segments whose elements never
  move, for state one thread grows while another holds references into it.

`fixed_vector.h`, at the base root, joins this directory when it is rewritten as a module.

Built into `deluge_base_modules` (`src/base/CMakeLists.txt`) until the base concerns get their own libraries; specs in
`tests/unit/base/containers/`.
