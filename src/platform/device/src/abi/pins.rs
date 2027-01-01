//! Pins for what this crate's modules do not define themselves, checked against the headers
//! through `sys`: the in-tree crates' exports, those crates' own declarations of header functions,
//! the crate-defined header types' layouts, and every header value a module copies by hand because
//! the plain host build has no `sys`.

// --- The in-tree crates' exports ---

// Only the device build depends on `deluge_base_alloc` directly (as `fs_alloc`).
#[cfg(target_os = "none")]
abi_pin!(in fs_alloc::abi: deluge_heap_create, deluge_alloc, deluge_heap_register_reclaim, deluge_free,
    deluge_realloc, deluge_usable_size, deluge_slab_acquire, deluge_slab_pin, deluge_slab_unpin, deluge_slab_touch,
    deluge_slab_release);
#[cfg(target_os = "none")]
abi_pin!(in fs_alloc: deluge_heap_destroy, deluge_heap_check, deluge_heap_stats);
abi_pin!(in deluge_platform_build_identity: deluge_build_identity);
#[cfg(target_os = "none")]
abi_pin!(in fs_alloc::section: deluge_heap_set_section_hooks);
#[cfg(target_os = "none")]
abi_pin!(in fs_alloc::slab: deluge_slab_create, deluge_slab_create_unmanaged, deluge_slab_set_zero_on_acquire);

abi_pin!(in deluge_audio_format::abi: deluge_audio_header_parser_init, deluge_audio_header_parser_pending,
    deluge_audio_header_parser_feed, deluge_audio_header_parser_located_audio_data,
    deluge_audio_header_parser_container, deluge_audio_header_parser_finish_here,
    deluge_audio_header_accept_as_wavetable);

// The constructor and slab setter take `deluge_base_alloc`'s types, which `sys` binds to that crate only on the
// device, where the device crate depends on it.
#[cfg(target_os = "none")]
abi_pin!(in deluge_storage_resource::abi: deluge_resource_create, deluge_resource_set_slab);
abi_pin!(in deluge_storage_resource::abi: deluge_resource_define_asset,
    deluge_resource_release_asset, deluge_resource_set_construct, deluge_resource_set_evict_tail_first,
    deluge_resource_set_self_protect, deluge_resource_request, deluge_resource_acquire, deluge_resource_try_acquire,
    deluge_resource_mark_ready, deluge_resource_slot_of, deluge_resource_chunk_ident,
    deluge_resource_lease_count_by_slot, deluge_resource_external_lease_count_by_slot, deluge_resource_loader_enqueue,
    deluge_resource_loader_enqueue_owned, deluge_resource_loader_release_owned, deluge_resource_loader_requeue_owned,
    deluge_resource_loader_next, deluge_resource_loader_has_lowest, deluge_resource_loader_has_any,
    deluge_resource_stats, deluge_resource_stats_reset, deluge_resource_adopt, deluge_resource_add_lease,
    deluge_resource_evict_chunk, deluge_resource_release, deluge_resource_reference, deluge_resource_unreference,
    deluge_resource_touch, deluge_resource_mark_dirty);

// The emitter's C functions (`trace.h`), on the device; a host build's are the C++ log sink's.
#[cfg(target_os = "none")]
abi_pin!(in deluge_events_emit::c_abi: deluge_trace_emit, deluge_trace_emit_span, deluge_stat_take,
    deluge_stats_report_now, deluge_stats_set_reporting, deluge_trace_now, deluge_trace_set_level, deluge_trace_drain);
// Only the host app depends on the event renderer.
#[cfg(feature = "host_app")]
abi_pin!(in deluge_events_decode::abi: deluge_events_render_text, deluge_events_render_json, deluge_events_field);

abi_pin!(in deluge_storage_sample_fill: deluge_streaming_set_fill_context);
abi_pin!(in deluge_storage_sample_fill::chunk: deluge_streamed_chunk_payload_offset);

abi_pin!(in deluge_storage_sample_peaks::abi: deluge_peaks_init, deluge_peaks_create, deluge_peaks_retain,
    deluge_peaks_release, deluge_peaks_collect, deluge_peaks_bind_asset, deluge_peaks_unbind_asset, deluge_peaks_reserve,
    deluge_peaks_ensure_level0, deluge_peaks_fold_frames, deluge_peaks_fold_block, deluge_peaks_set_frames,
    deluge_peaks_column, deluge_peaks_of_frames, deluge_peaks_range, deluge_peaks_frames, deluge_peaks_next_unscanned, deluge_peaks_take_create,
    deluge_peaks_take_drop, deluge_peaks_take_feed, deluge_peaks_take_finish, deluge_peaks_take_frames,
    deluge_peaks_sidecar_len, deluge_peaks_sidecar_write, deluge_peaks_sidecar_check, deluge_peaks_sidecar_restore,
    deluge_peaks_sidecar_section, deluge_peaks_complete_level1, deluge_peaks_level1_entries, deluge_peaks_keep_level0,
    deluge_peaks_trim_level0, deluge_peaks_level0_chunks);

abi_pin!(in deluge_storage_sample_reader::abi: deluge_sample_reader_open, deluge_sample_reader_seek,
    deluge_sample_reader_close, deluge_sample_reader_window, deluge_sample_reader_advance, deluge_sample_reader_ok,
    deluge_sample_read, deluge_sample_peek, deluge_sample_invalidate);
abi_pin!(in deluge_storage_sample_reader::reservation: deluge_sample_reserve_open, deluge_sample_reserve_move,
    deluge_sample_reserve_close);

abi_pin!(in deluge_storage_sample_source::abi: deluge_sample_source_open, deluge_sample_region_acquire_ex,
    deluge_sample_region_acquire, deluge_sample_region_state, deluge_sample_region_retain,
    deluge_sample_region_release, deluge_sample_source_close, deluge_sample_source_open_count);

abi_pin!(in deluge_storage_stream::abi: deluge_sample_stream_open,
    deluge_sample_stream_open_at, deluge_sample_stream_close, deluge_sample_stream_set_geometry,
    deluge_sample_stream_get_asset_id, deluge_sample_stream_set_asset_id, deluge_sample_stream_read_at,
    deluge_sample_stream_identity);

// --- The crates' own declarations of header functions (they cannot see `sys`) ---

abi_pin!(in deluge_storage_resource::manager: deluge_debug_now_frames);
abi_pin!(in deluge_storage_resource::sync: ENTER_CRITICAL_SECTION, EXIT_CRITICAL_SECTION, deluge_in_audio_context);
abi_pin!(in deluge_storage_sample_fill::native: deluge_streaming_resource_manager, deluge_resource_chunk_ident,
    deluge_resource_try_acquire, deluge_resource_release, deluge_resource_mark_ready);
abi_pin!(in deluge_storage_sample_reader::reader: deluge_streaming_resource_manager, deluge_streaming_request_chunk);
abi_pin!(in deluge_storage_sample_reader::reservation: deluge_streaming_resource_manager, deluge_efatfs_read_at,
    deluge_streaming_signal_fill);
abi_pin!(in deluge_storage_sample_source::abi: deluge_streaming_resource_manager, deluge_sample_stream_asset_id);
abi_pin!(in deluge_storage_sample_source::manager_residency: deluge_streaming_signal_fill);
abi_pin!(in deluge_storage_stream: deluge_efatfs_open, deluge_efatfs_open_at, deluge_efatfs_close,
    deluge_efatfs_file_identity,
    deluge_efatfs_read_at, deluge_streaming_resource_manager, deluge_streaming_set_fill_context,
    deluge_resource_release_asset);

// --- The copies of header typedefs ---

abi_layout!(type crate::abi::handle::DelugeHandle => sys DelugeHandle);
abi_layout!(type deluge_storage_sample_fill::DelugeHandle => sys DelugeHandle);
abi_layout!(type deluge_storage_sample_fill::DelugeStatus => sys DelugeStatus);
abi_layout!(type deluge_audio_format::abi::DelugeStatus => sys DelugeStatus);
abi_layout!(type deluge_audio_format::abi::DelugeAudioParseStatus => sys DelugeAudioParseStatus);
abi_layout!(type deluge_audio_format::abi::DelugeWavetableAccept => sys DelugeWavetableAccept);

// --- The crate-defined header types (see `build/crate_types.rs`): every field, every variant ---

#[cfg(feature = "host_app")]
abi_layout!(deluge_events_decode::abi::DelugeEventsSite => DelugeEventsSite { kind, level, arg_count, reserved,
    arg_types, channel, channel_len, format, format_len, file, file_len, line });
#[cfg(feature = "host_app")]
abi_layout!(deluge_events_decode::abi::DelugeEventsValue => DelugeEventsValue { type_code, u, i, f, b, text, text_len });
#[cfg(feature = "host_app")]
abi_layout!(deluge_events::site_record::Header => DelugeEventsDeviceSite { at, kind, level, arg_count,
    channel_len, format_len, flags });

abi_layout!(deluge_events::DelugeStat => DelugeStat { site, level, count, min, max, reserved, sum });
abi_layout!(deluge_audio_format::abi::DelugeOptionalF32 => DelugeOptionalF32 { has, value });
// `midi_note` is itself a crate-defined header type, hence `as`.
abi_layout!(deluge_audio_format::abi::DelugeAudioHeader => DelugeAudioHeader { container, num_channels, byte_depth,
    raw_data_format, sample_rate, audio_data_start_pos_bytes, audio_data_length_bytes, file_loop_start_samples,
    file_loop_end_samples, midi_note as DelugeOptionalF32, wavetable_cycle_size,
    wavetable_explicitly_specifies_self });
abi_layout!(deluge_audio_format::abi::DelugeAudioWindow => DelugeAudioWindow { start, len });
// The header declares only sized, aligned storage for the parser.
abi_layout!(deluge_audio_format::abi::DelugeAudioHeaderParser => DelugeAudioHeaderParser opaque);

abi_layout!(deluge_storage_sample_fill::FillContext => DelugeStreamingFillContext {
    efatfs_handle, audio_data_start_pos_bytes, audio_data_length_bytes, first_cluster_index_with_no_audio_data,
    cluster_size, cluster_size_magnitude, raw_data_format, byte_depth, num_channels });
abi_layout!(deluge_storage_sample_fill::FileLocation => DelugeFileLocation { context, mount_generation, valid });
abi_layout!(deluge_platform_build_identity::DelugeBuildIdentity => DelugeBuildIdentity { commit, dirty });
abi_layout!(deluge_storage_sample_fill::StreamingFillDescriptor => StreamingFillDescriptor {
    dest, num_sectors, ok, handle, byte_offset });

abi_layout!(deluge_storage_sample_peaks::abi::DelugePeak => DelugePeak { min, max });
abi_layout!(deluge_storage_sample_peaks::abi::DelugeMaybePeak => DelugeMaybePeak { has, peak as DelugePeak });
abi_layout!(deluge_storage_sample_peaks::abi::DelugePeaksColumn => DelugePeaksColumn { pending, has_interior,
    interior as DelugePeak,
    read_count, read_lo, read_hi });
abi_layout!(deluge_storage_sample_peaks::abi::DelugePeakKey => DelugePeakKey { first_cluster, file_size, fat_datetime,
    sample_rate, frames, channels, byte_depth, reserved });
abi_layout!(deluge_storage_sample_peaks::abi::DelugeSidecarSection => DelugeSidecarSection { tag, bytes, len });

abi_layout!(deluge_storage_sample_reader::abi::DelugeFrameWindow => DelugeFrameWindow { frames, frame_count });
abi_layout!(enum deluge_storage_sample_reader::reader::ReadHint => DelugeReadHint {
    Cached = DELUGE_READ_CACHED, Scan = DELUGE_READ_SCAN });
abi_layout!(enum deluge_storage_sample_reader::reservation::LoadMode => DelugeLoadMode {
    Enqueue = DELUGE_LOAD_ENQUEUE, Now = DELUGE_LOAD_NOW, NowOrEnqueue = DELUGE_LOAD_NOW_OR_ENQUEUE });
// The reader's own copy, beside the source's below.
abi_layout!(deluge_storage_sample_reader::reader::Geometry => DelugeSampleGeometry { audio_data_start_bytes,
    audio_data_length_bytes, cluster_size_bytes, byte_depth, num_channels, raw_data_format });

abi_layout!(deluge_storage_sample_source::geometry::Geometry => DelugeSampleGeometry { audio_data_start_bytes,
    audio_data_length_bytes, cluster_size_bytes, byte_depth, num_channels, raw_data_format });
abi_layout!(enum deluge_storage_sample_source::abi::DelugeRegionState => DelugeRegionState {
    Ready = DELUGE_REGION_READY, Loading = DELUGE_REGION_LOADING, Unavailable = DELUGE_REGION_UNAVAILABLE });
abi_layout!(deluge_storage_sample_source::abi::DelugeSampleRegion => DelugeSampleRegion { payload_base, region_index,
    resident_bytes, lease });

abi_layout!(deluge_storage_resource::manager::Stats => DelugeResourceStats { acquires, acquire_hits, requests,
    materializes, evictions, alloc_failures, adopts, evictions_by_cost, scan_resident_calls, scan_resident_slots,
    scan_ptr_calls, scan_ptr_slots, scan_free_calls, scan_free_slots, scan_evict_calls, scan_evict_slots,
    loader_depth_polls, loader_depth_total, loader_depth_max, queue_wait_samples, queue_wait_total, queue_wait_max,
    fill_samples, fill_total, fill_max, queue_wait_buckets, fill_buckets });

abi_layout!(deluge_storage_stream::DelugeFileIdentity => DelugeFileIdentity { first_cluster, size, fat_datetime });
abi_layout!(deluge_storage_stream::DelugeSampleStreamGeometry => DelugeSampleStreamGeometry {
    audio_data_start_pos_bytes, audio_data_length_bytes, first_cluster_index_with_no_audio_data, cluster_size,
    cluster_size_magnitude, raw_data_format, byte_depth, num_channels });

// --- Header values copied by hand ---

// The event stream's reserved sites, which the format numbers by hand.
abi_const!(
    deluge_events::site::HEARTBEAT => DELUGE_EVENTS_SITE_HEARTBEAT,
    deluge_events::site::DROP => DELUGE_EVENTS_SITE_DROP,
    deluge_events::site::RUST_LOG => DELUGE_EVENTS_SITE_RUST_LOG,
    deluge_events::site::PANIC => DELUGE_EVENTS_SITE_PANIC,
    deluge_events::site::TEXT => DELUGE_EVENTS_SITE_TEXT,
    deluge_events::site::BACKTRACE => DELUGE_EVENTS_SITE_BACKTRACE,
);

abi_const!(
    deluge_storage_sample_fill::DELUGE_OK => DelugeStatus_DELUGE_OK,
    deluge_storage_sample_fill::DELUGE_ERR_PARAM => DelugeStatus_DELUGE_ERR_PARAM,
    deluge_audio_format::abi::DELUGE_OK => DelugeStatus_DELUGE_OK,
    deluge_audio_format::abi::DELUGE_ERR_PARAM => DelugeStatus_DELUGE_ERR_PARAM,
);

abi_const!(
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_NEED => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_NEED,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_DONE => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_DONE,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_NOT_AUDIO => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_NOT_AUDIO,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_MALFORMED => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_MALFORMED,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_UNSUPPORTED => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_UNSUPPORTED,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_TRUNCATED => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_TRUNCATED,
    deluge_audio_format::abi::DELUGE_AUDIO_PARSE_BAD_CALL => DelugeAudioParseStatus_DELUGE_AUDIO_PARSE_BAD_CALL,
    deluge_audio_format::abi::DELUGE_AUDIO_WALK_WHOLE_HEADER => DelugeAudioWalkGoal_DELUGE_AUDIO_WALK_WHOLE_HEADER,
    deluge_audio_format::abi::DELUGE_AUDIO_WALK_AUDIO_ONLY => DelugeAudioWalkGoal_DELUGE_AUDIO_WALK_AUDIO_ONLY,
    deluge_audio_format::abi::DELUGE_WAVETABLE_ACCEPTED => DelugeWavetableAccept_DELUGE_WAVETABLE_ACCEPTED,
    deluge_audio_format::abi::DELUGE_WAVETABLE_REJECT_STEREO => DelugeWavetableAccept_DELUGE_WAVETABLE_REJECT_STEREO,
    deluge_audio_format::abi::DELUGE_WAVETABLE_REJECT_UNKNOWN_BIT_DEPTH
        => DelugeWavetableAccept_DELUGE_WAVETABLE_REJECT_UNKNOWN_BIT_DEPTH,
    deluge_audio_format::abi::DELUGE_WAVETABLE_REJECT_NOT_A_WAVETABLE
        => DelugeWavetableAccept_DELUGE_WAVETABLE_REJECT_NOT_A_WAVETABLE,
    deluge_audio_format::abi::DELUGE_WAVETABLE_REJECT_AIFF => DelugeWavetableAccept_DELUGE_WAVETABLE_REJECT_AIFF,
    deluge_audio_format::abi::DELUGE_WAVETABLE_BAD_CALL => DelugeWavetableAccept_DELUGE_WAVETABLE_BAD_CALL,
    deluge_audio_format::abi::DELUGE_AUDIO_MAX_WINDOW_BYTES => DELUGE_AUDIO_MAX_WINDOW_BYTES,
    deluge_audio_format::abi::DELUGE_AUDIO_HEADER_PARSER_WORDS => DELUGE_AUDIO_HEADER_PARSER_WORDS,
);

// `LoadResult` embeds this, and `audio_loader.rs` checks `LoadResult`'s own offsets against `sys`
// beside it.
abi_layout!(crate::channel::audio_loader::LoadGeometry => sys DelugeAudioLoadGeometry { sample_rate,
    audio_data_start_pos_bytes, audio_data_length_bytes, file_loop_start_samples, file_loop_end_samples,
    wavetable_cycle_size, midi_note_value, num_channels, byte_depth, raw_data_format, midi_note_present,
    wavetable_explicitly_specifies_self });

abi_const!(
    crate::channel::audio_loader::MAX_PATH_CHARS + 1 => DELUGE_PATH_MAX,
    crate::channel::audio_loader::DELUGE_AUDIO_LOAD_CANDIDATES_TRUNCATED => DELUGE_AUDIO_LOAD_CANDIDATES_TRUNCATED,
);

// The channels' shared vocabulary (`libdeluge/channel.h`), from [`crate::channel`].
abi_layout!(type crate::channel::DelugeChannelStatus => sys DelugeChannelStatus);
abi_const!(
    crate::channel::DELUGE_CHANNEL_PENDING => DELUGE_CHANNEL_PENDING,
    crate::channel::DELUGE_CHANNEL_READY => DELUGE_CHANNEL_READY,
    crate::channel::DELUGE_CHANNEL_UNKNOWN => DELUGE_CHANNEL_UNKNOWN,
    crate::channel::DELUGE_CHANNEL_FAILED => DELUGE_CHANNEL_FAILED,
    crate::channel::DELUGE_PATH_MAX => DELUGE_PATH_MAX,
);

// `DelugeTimestamp` is not crate-defined, so `file_bytes`'s copy is checked against `sys`.
abi_layout!(crate::channel::file_bytes::FileTimestamp => sys DelugeTimestamp {
    year, month, day, hour, minute, second
});

abi_const!(
    crate::channel::file_bytes::MAX_PATH_CHARS + 1 => DELUGE_PATH_MAX,
    crate::channel::file_bytes::MAX_BYTES => DELUGE_FILE_BYTES_MAX_BYTES,
    crate::channel::file_bytes::BLOCK_BYTES => DELUGE_FILE_BYTES_BLOCK,
    crate::channel::file_bytes::PROTECTED_ANSWER_SPAN_MS => DELUGE_FILE_BYTES_PROTECTED_ANSWER_SPAN_MS,
    crate::channel::file_bytes::NO_FILESYSTEM => DelugeStatus_DELUGE_ERR_NO_FILESYSTEM,
    crate::channel::file_bytes::NO_MEMORY => DelugeStatus_DELUGE_ERR_NO_MEMORY,
    crate::channel::file_bytes::ERR_IO => DelugeStatus_DELUGE_ERR_IO,
    crate::channel::file_bytes::NOT_FOUND => DelugeStatus_DELUGE_ERR_NOT_FOUND,
    crate::channel::file_bytes::EXISTS => DelugeStatus_DELUGE_ERR_EXISTS,
    crate::channel::file_bytes::OPEN_READ => DelugeFileOpenMode_DELUGE_FILE_READ,
    crate::channel::file_bytes::OPEN_WRITE_CREATE => DelugeFileOpenMode_DELUGE_FILE_WRITE_CREATE,
    crate::channel::file_bytes::STREAM_READ => DelugeStreamMode_DELUGE_STREAM_READ,
    crate::channel::file_bytes::STREAM_CREATE => DelugeStreamMode_DELUGE_STREAM_WRITE_CREATE,
    crate::channel::file_bytes::STREAM_CREATE_NEW => DelugeStreamMode_DELUGE_STREAM_WRITE_CREATE_NEW,
);

abi_const!(
    crate::channel::file_directory::MAX_PATH_CHARS + 1 => DELUGE_PATH_MAX,
    crate::channel::file_directory::NO_FILESYSTEM => DelugeStatus_DELUGE_ERR_NO_FILESYSTEM,
);

abi_const!(
    crate::channel::file_prefix::PREFIX_CAPACITY => DELUGE_FILE_PREFIX_CAPACITY,
    crate::channel::file_prefix::MAX_PATH_CHARS + 1 => DELUGE_PATH_MAX,
);

abi_const!(
    crate::channel::file_stream_slot::MAX_PATH_CHARS + 1 => DELUGE_PATH_MAX,
);

// The host `sd.rs` spells what the device build takes from `deluge-sdk`.
#[cfg(not(target_os = "none"))]
abi_const!(
    crate::storage::sd::DELUGE_OK => DelugeStatus_DELUGE_OK,
    crate::storage::sd::DELUGE_ERR_IO => DelugeStatus_DELUGE_ERR_IO,
    crate::storage::sd::DELUGE_ERR_NODEV => DelugeStatus_DELUGE_ERR_NODEV,
    crate::storage::sd::DELUGE_ERR_WRITE_PROTECTED => DelugeStatus_DELUGE_ERR_WRITE_PROTECTED,
    crate::storage::sd::CARD_NONE => DelugeCardEvent_DELUGE_CARD_EVENT_NONE,
    crate::storage::sd::CARD_INSERTED => DelugeCardEvent_DELUGE_CARD_EVENT_INSERTED,
    crate::storage::sd::CARD_EJECTED => DelugeCardEvent_DELUGE_CARD_EVENT_EJECTED,
);
