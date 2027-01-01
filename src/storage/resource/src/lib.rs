//! The Deluge's cached-asset resource manager, behind the C ABI in `deluge_storage_resource.h`.
//!
//! A value-scored, lease-based cache of reconstructable assets on the `deluge_base_alloc` TLSF heap.
//! [`manager`] holds the core and its typed functions, [`abi`] the C ABI over them, [`facade`] a
//! safe Rust interface, [`value`] the eviction policy, and [`sync`] the critical-section helpers
//! every shared access goes through.
//!
//! A `no_std` rlib with no `#[panic_handler]` (the final binary provides it) and no global
//! allocator: all bookkeeping is fixed-capacity, so the heap's reclaim hook can never re-enter the
//! manager through an allocation of its own.

#![cfg_attr(target_os = "none", no_std)]
#![allow(clippy::missing_safety_doc)]

pub mod abi;
pub mod facade;
pub mod manager;
pub mod sync;
pub mod value;

#[cfg(test)]
mod testing;

pub use facade::{Chunk, Resource};
pub use manager::*;
pub use value::{COST_CPU, COST_CPU_PERC, COST_FREE, COST_IO, COST_IO_CONVERTED, COST_OBJECT};

#[cfg(test)]
mod proptests {
    use crate::testing::{Harness, Op};
    use proptest::prelude::*;

    fn any_op() -> impl Strategy<Value = Op> {
        prop_oneof![
            3 => (0u32..6, 0u32..10).prop_map(|(asset, index)| Op::Acquire { asset, index }),
            2 => (0usize..32).prop_map(|which| Op::Release { which }),
            1 => (0usize..32).prop_map(|which| Op::Touch { which }),
            1 => (0u32..6).prop_map(|asset| Op::Reference { asset }),
        ]
    }

    proptest! {
        // Any churn sequence must hold the harness invariants.
        #![proptest_config(ProptestConfig::with_cases(48))]
        #[test]
        fn churn_never_violates_invariants(ops in prop::collection::vec(any_op(), 0..400)) {
            let mut h = Harness::new(256 * 1024, 64);
            for op in ops {
                h.step(op);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::cell::Cell;
    use core::ffi::c_void;

    fn owner(n: usize) -> *mut c_void {
        n as *mut c_void
    }
    // A chunk's contents, derived from (owner, index) so a reload is verifiable.
    fn pattern(owner: *mut c_void, index: u32) -> u8 {
        (owner as usize as u8)
            .wrapping_add(index as u8)
            .wrapping_add(0x5A)
    }

    thread_local! {
        static EVICTS: Cell<usize> = const { Cell::new(0) };
        static EVICTED_INDICES: core::cell::RefCell<Vec<u32>> = const { core::cell::RefCell::new(Vec::new()) };
    }
    fn reset_evicts() {
        EVICTS.with(|c| c.set(0));
        EVICTED_INDICES.with(|c| c.borrow_mut().clear());
    }
    /// The chunk indices `on_evict` was called with since the last reset, in order.
    fn evicted_indices() -> Vec<u32> {
        EVICTED_INDICES.with(|c| c.borrow().clone())
    }
    fn evicts() -> usize {
        EVICTS.with(|c| c.get())
    }

    unsafe extern "C" fn mock_materialize(
        _ctx: *mut c_void,
        owner: *mut c_void,
        index: u32,
        dest: *mut u8,
        len: usize,
    ) -> bool {
        core::ptr::write_bytes(dest, pattern(owner, index), len);
        true
    }
    unsafe extern "C" fn failing_materialize(
        _ctx: *mut c_void,
        _owner: *mut c_void,
        _index: u32,
        _dest: *mut u8,
        _len: usize,
    ) -> bool {
        false // source vanished
    }
    unsafe extern "C" fn mock_on_evict(_ctx: *mut c_void, _owner: *mut c_void, index: u32) {
        EVICTS.with(|c| c.set(c.get() + 1));
        EVICTED_INDICES.with(|c| c.borrow_mut().push(index));
    }

    // A heap over a `Vec<u128>`: miri tracks declared alignment, and a `Vec<u8>` arena would
    // flag the TLSF's 16-aligned headers. The caller keeps the buffer alive (no leak for miri).
    fn arena(bytes: usize) -> (Vec<u128>, *mut deluge_base_alloc::DelugeHeap) {
        let words = bytes.div_ceil(16);
        let mut buf = vec![0u128; words];
        let h = crate::sync::stubs::test_heap(&mut buf);
        (buf, h)
    }

    fn check_pattern(p: *mut u8, owner: *mut c_void, index: u32, len: usize) {
        let want = pattern(owner, index);
        for i in 0..len {
            assert_eq!(
                unsafe { *p.add(i) },
                want,
                "byte {i} of ({owner:p},{index})"
            );
        }
    }

    #[test]
    fn acquire_materializes_and_caches() {
        let (_buf, h) = arena(1 << 20);
        let mgr = unsafe { resource_create(h, 16, 64) };
        assert!(!mgr.is_null());
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 0, 4096) };
        assert!(!p.is_null());
        assert_eq!(p as usize % 16, 0);
        check_pattern(p, owner(1), 0, 4096);
        // Cache hit: same chunk → same pointer, no re-materialize.
        let p2 = unsafe { resource_acquire(mgr, a, 0, 4096) };
        assert_eq!(p, p2, "cache hit should return the resident pointer");
    }

    /// `mock_materialize` in the header's callback type (`void* dest`).
    unsafe extern "C" fn c_materialize(
        ctx: *mut c_void,
        owner: *mut c_void,
        index: u32,
        dest: *mut c_void,
        len: usize,
    ) -> bool {
        mock_materialize(ctx, owner, index, dest.cast(), len)
    }

    thread_local! {
        static C_CONSTRUCTED: Cell<(usize, u32, usize)> = const { Cell::new((0, 0, 0)) };
        static C_ADOPT_EVICTED: Cell<usize> = const { Cell::new(0) };
    }
    // A construct callback typed as the C header declares it: `void* dest`.
    unsafe extern "C" fn c_construct(
        _ctx: *mut c_void,
        owner: *mut c_void,
        index: u32,
        dest: *mut c_void,
    ) {
        C_CONSTRUCTED.with(|c| c.set((owner as usize, index, dest as usize)));
    }
    // An adopt-evict callback typed as the C header declares it: `void* ptr`.
    unsafe extern "C" fn c_adopt_evict(_ctx: *mut c_void, ptr: *mut c_void) {
        C_ADOPT_EVICTED.with(|c| c.set(ptr as usize));
    }

    #[test]
    fn the_c_shims_resolve_and_forward() {
        use crate::abi::*;
        let (_buf, h) = arena(1 << 20);
        let mgr = unsafe { deluge_resource_create(h, 16, 64) };
        assert!(!mgr.is_null());
        let a = unsafe {
            deluge_resource_define_asset(
                mgr,
                owner(7),
                Some(c_materialize),
                None,
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        assert_ne!(a, u32::MAX, "define_asset failed");
        assert!(
            unsafe { deluge_resource_try_acquire(mgr, a, 0) }.is_null(),
            "not resident yet"
        );
        let p = unsafe { deluge_resource_acquire(mgr, a, 0, 4096) };
        assert!(!p.is_null());
        check_pattern(p.cast(), owner(7), 0, 4096);
        unsafe { deluge_resource_release(mgr, p) };
        let q = unsafe { deluge_resource_try_acquire(mgr, a, 0) };
        assert_eq!(q, p, "resident and ready: the same chunk");
        let (mut asset, mut index) = (u32::MAX, u32::MAX);
        assert!(unsafe { deluge_resource_chunk_ident(mgr, q, &mut asset, &mut index) });
        assert_eq!((asset, index), (a, 0));
        assert_eq!(unsafe { deluge_resource_slot_of(mgr, q) }, unsafe {
            resource_slot_of(mgr.cast(), q.cast())
        });
        unsafe { deluge_resource_release(mgr, q) };
        assert_eq!(
            unsafe { deluge_resource_lease_count_by_slot(mgr, deluge_resource_slot_of(mgr, q)) },
            0
        );

        // The construct callback, transmuted from the C-typed `void* dest`.
        let b = unsafe {
            deluge_resource_define_asset(
                mgr,
                owner(9),
                Some(c_materialize),
                None,
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { deluge_resource_set_construct(mgr, b, Some(c_construct)) };
        let r = unsafe { deluge_resource_request(mgr, b, 3, 4096) };
        assert!(!r.is_null());
        assert_eq!(
            C_CONSTRUCTED.with(Cell::get),
            (9, 3, r as usize),
            "construct ran with the owner, index and the chunk's backing"
        );
        unsafe { deluge_resource_release(mgr, r) };
    }

    #[test]
    fn the_c_adopt_shim_forwards_its_evict_callback() {
        use crate::abi::*;
        let (_buf, h) = arena(1 << 20);
        let mgr = unsafe { deluge_resource_create(h, 16, 64) };
        let block = unsafe { deluge_base_alloc::deluge_alloc(h, 32 * 1024, 16) };
        assert!(!block.is_null());
        let adopted = unsafe {
            deluge_resource_adopt(
                mgr,
                block.cast(),
                32 * 1024,
                COST_CPU,
                core::ptr::null_mut(),
                Some(c_adopt_evict),
            )
        };
        assert_eq!(adopted, block.cast());
        assert!(unsafe { resource_try_evict(mgr.cast()) });
        assert_eq!(
            C_ADOPT_EVICTED.with(Cell::get),
            block as usize,
            "the evict callback ran with the adopted pointer"
        );
    }

    #[test]
    fn cache_hit_same_asset_index_still_leases() {
        // The identity re-validation must not reject a genuine cache hit.
        let (_buf, h) = arena(1 << 20);
        let mgr = unsafe { resource_create(h, 16, 64) };
        assert!(!mgr.is_null());
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p1 = unsafe { resource_acquire(mgr, a, 0, 4096) };
        assert!(!p1.is_null());
        let p2 = unsafe { resource_acquire(mgr, a, 0, 4096) };
        assert!(!p2.is_null());
        assert_eq!(
            p1, p2,
            "same (asset,index) must hit the same resident chunk"
        );

        let mut s = Stats::default();
        unsafe { resource_stats(mgr, &mut s) };
        assert!(
            s.acquire_hits >= 1,
            "the second acquire must have been recorded as a cache hit"
        );
    }

    #[test]
    fn leased_chunk_is_never_evicted() {
        // Small heap, 64 KB chunks: hold one leased, then hammer acquisitions that
        // force reclaim — the leased chunk must survive and keep its bytes.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(7),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let pinned = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) }; // lease held (not released)
        assert!(!pinned.is_null());
        for n in 1..20u32 {
            let p = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !p.is_null() {
                unsafe { resource_release(mgr, p) }; // make it evictable
            }
        }
        check_pattern(pinned, owner(7), 0, 64 * 1024); // intact despite the churn
    }

    #[test]
    fn eviction_reloads_correct_bytes() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(3),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Acquire+release chunk 0, then evict it by pressure, then re-acquire: the
        // manager must re-materialize the correct bytes.
        let p0 = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        unsafe { resource_release(mgr, p0) };
        reset_evicts();
        for n in 1..20u32 {
            let p = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !p.is_null() {
                unsafe { resource_release(mgr, p) };
            }
        }
        assert!(evicts() >= 1, "pressure should have evicted something");
        let again = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        assert!(!again.is_null());
        check_pattern(again, owner(3), 0, 64 * 1024);
    }

    #[test]
    fn dirty_chunk_is_never_evicted() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(9),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let d = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        unsafe { resource_mark_dirty(mgr, d, true) };
        unsafe { resource_release(mgr, d) }; // unleased, but dirty
        for n in 1..20u32 {
            let p = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !p.is_null() {
                unsafe { resource_release(mgr, p) };
            }
        }
        // Still resident (dirty pin): re-acquiring chunk 0 returns the same pointer.
        let d2 = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        assert_eq!(d, d2, "dirty chunk must not have been evicted/reloaded");
    }

    #[test]
    fn soft_reference_raises_priority() {
        // Two assets; the referenced one's chunk must outlast the unreferenced one's
        // under eviction pressure.
        let (_buf, h) = arena(192 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let cold = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let warm = unsafe {
            resource_define_asset(
                mgr,
                owner(2),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_reference(mgr, warm) }; // project cares about `warm`
        let pc = unsafe { resource_acquire(mgr, cold, 0, 64 * 1024) };
        unsafe { resource_release(mgr, pc) };
        let pw = unsafe { resource_acquire(mgr, warm, 0, 64 * 1024) };
        unsafe { resource_release(mgr, pw) };
        // A third acquire forces one eviction — it must take the unreferenced `cold`.
        let p3 = unsafe { resource_acquire(mgr, cold, 1, 64 * 1024) };
        assert!(!p3.is_null());
        // `warm`'s chunk is still resident (same pointer on re-acquire); `cold`'s
        // original chunk 0 was the eviction victim (re-acquire makes a fresh one).
        let pw2 = unsafe { resource_acquire(mgr, warm, 0, 64 * 1024) };
        assert_eq!(pw, pw2, "referenced asset's chunk should survive");
    }

    #[test]
    fn all_leased_means_graceful_oom() {
        let (_buf, h) = arena(192 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(5),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let mut held = 0;
        // Hold leases until the heap can't fit another (nothing evictable).
        for n in 0..100u32 {
            let p = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if p.is_null() {
                break;
            }
            held += 1; // leave it leased
        }
        assert!(held >= 1, "should fit at least one");
        // Everything leased ⇒ the next acquire fails cleanly (no crash, no eviction).
        reset_evicts();
        let p = unsafe { resource_acquire(mgr, a, 999, 64 * 1024) };
        assert!(p.is_null(), "must not evict leased chunks");
        assert_eq!(evicts(), 0);
    }

    #[test]
    fn fuzz_replay_smoke() {
        // The fuzz entry point on deterministic bytes.
        let mut x = 0x1234_5678u32;
        let mut bytes = std::vec![0u8; 6000];
        for b in bytes.iter_mut() {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            *b = x as u8;
        }
        crate::testing::run_bytes(&bytes);
    }

    #[test]
    fn slab_backed_asset_acquires_evicts_reloads() {
        // BACKING_SLAB chunks come from an unmanaged slab; the manager drives their eviction.
        let (_buf, h) = arena(256 * 1024);
        let slot = 16 * 1024;
        let slab = unsafe { deluge_base_alloc::slab::deluge_slab_create_unmanaged(h, slot, 64) };
        assert!(!slab.is_null());
        let mgr = unsafe { resource_create(h, 16, 64) };
        unsafe { resource_set_slab(mgr, slab) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(4),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_SLAB,
            )
        };
        let p0 = unsafe { resource_acquire(mgr, a, 0, slot) };
        assert!(!p0.is_null());
        assert_eq!(p0 as usize % 16, 0);
        check_pattern(p0, owner(4), 0, slot);
        unsafe { resource_release(mgr, p0) };
        reset_evicts();
        for n in 1..40u32 {
            let p = unsafe { resource_acquire(mgr, a, n, slot) };
            if !p.is_null() {
                unsafe { resource_release(mgr, p) };
            }
        }
        assert!(
            evicts() >= 1,
            "slab-backed pressure should evict (via the manager hook)"
        );
        let again = unsafe { resource_acquire(mgr, a, 0, slot) };
        assert!(!again.is_null());
        check_pattern(again, owner(4), 0, slot);
    }

    #[test]
    fn reconstruction_failure_returns_null() {
        let (_buf, h) = arena(1 << 20);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(failing_materialize),
                None,
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 0, 4096) };
        assert!(p.is_null(), "failed materialize must roll back to null");
        // And the slot was reclaimed — a working asset can still acquire afterwards.
        let b = unsafe {
            resource_define_asset(
                mgr,
                owner(2),
                Some(mock_materialize),
                None,
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let q = unsafe { resource_acquire(mgr, b, 0, 4096) };
        assert!(!q.is_null());
    }

    thread_local! {
        static CONSTRUCTS: Cell<usize> = const { Cell::new(0) };
    }
    // Stamps 0xC0, so a test can tell "constructed, not loaded" from a materialize.
    unsafe extern "C" fn mock_construct(
        _ctx: *mut c_void,
        _owner: *mut c_void,
        _index: u32,
        dest: *mut u8,
    ) {
        CONSTRUCTS.with(|c| c.set(c.get() + 1));
        *dest = 0xC0; // just touch it; the "load" happens separately
    }

    #[test]
    fn request_constructs_without_loading_then_leases() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(8),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Not requestable until a construct callback is attached.
        assert!(unsafe { resource_request(mgr, a, 0, 64 * 1024) }.is_null());
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        CONSTRUCTS.with(|c| c.set(0));
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        assert!(!p.is_null());
        assert_eq!(CONSTRUCTS.with(|c| c.get()), 1, "construct ran once");
        assert_eq!(unsafe { *p }, 0xC0, "constructed, not materialized");
        // A second request is a cache hit: leases again, no re-construct.
        let p2 = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        assert_eq!(p, p2);
        assert_eq!(
            CONSTRUCTS.with(|c| c.get()),
            1,
            "cache hit must not re-construct"
        );
        // Held by two leases now; release both → evictable.
        unsafe { resource_release(mgr, p) };
        unsafe { resource_release(mgr, p) };
        reset_evicts();
        for n in 1..20u32 {
            let q = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !q.is_null() {
                unsafe { resource_release(mgr, q) };
            }
        }
        assert!(evicts() >= 1, "released constructed chunk is evictable");
    }

    #[test]
    fn try_acquire_gates_on_ready() {
        // A request()ed chunk is not ready, so try_acquire misses until mark_ready.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(9),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };

        // request → Loading: try_acquire must refuse it.
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        assert!(!p.is_null());
        assert!(
            unsafe { resource_try_acquire(mgr, a, 0) }.is_null(),
            "try_acquire must not hand out a Loading (not-ready) chunk"
        );

        // mark_ready → now try_acquire returns the same backing and takes a lease.
        unsafe { resource_mark_ready(mgr, p) };
        let q = unsafe { resource_try_acquire(mgr, a, 0) };
        assert_eq!(q, p, "ready chunk is returned by try_acquire");

        // try_acquire on a never-requested index is a plain miss (no alloc/materialize).
        assert!(
            unsafe { resource_try_acquire(mgr, a, 5) }.is_null(),
            "try_acquire never materializes"
        );

        // It leased twice (request + try_acquire); release both → evictable.
        unsafe { resource_release(mgr, p) };
        unsafe { resource_release(mgr, p) };
        reset_evicts();
        for n in 1..20u32 {
            let r = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !r.is_null() {
                unsafe { resource_release(mgr, r) };
            }
        }
        assert!(
            evicts() >= 1,
            "released chunk is evictable after try_acquire leases drop"
        );
    }

    #[test]
    fn acquire_is_ready_immediately() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(10),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        assert!(!p.is_null());
        let q = unsafe { resource_try_acquire(mgr, a, 0) };
        assert_eq!(q, p, "acquire()'d chunk is ready for try_acquire");
    }

    #[test]
    fn slot_handle_round_trips_and_tracks_leases() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(11),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) };
        assert!(!p.is_null());
        let slot = unsafe { resource_slot_of(mgr, p) };
        assert_ne!(slot, u32::MAX, "resident ptr → a real slot");
        assert_eq!(unsafe { resource_lease_count_by_slot(mgr, slot) }, 1);

        unsafe { resource_add_lease(mgr, p) };
        assert_eq!(
            unsafe { resource_lease_count_by_slot(mgr, slot) },
            2,
            "by-slot tracks add_lease"
        );
        unsafe { resource_release(mgr, p) };
        unsafe { resource_release(mgr, p) };
        assert_eq!(
            unsafe { resource_lease_count_by_slot(mgr, slot) },
            0,
            "unleased but still resident → 0"
        );

        // Edge cases: bogus ptr → NO_SLOT; out-of-range / NO_SLOT slot → 0 leases.
        assert_eq!(
            unsafe { resource_slot_of(mgr, 0xdead_beef as *mut u8) },
            u32::MAX
        );
        assert_eq!(unsafe { resource_lease_count_by_slot(mgr, 9999) }, 0);
        assert_eq!(unsafe { resource_lease_count_by_slot(mgr, u32::MAX) }, 0);
    }

    #[test]
    fn chunk_ident_c_abi_reports_asset_and_index_and_false_on_a_miss() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(13),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 3, 64 * 1024) };
        assert!(!p.is_null());

        let (mut out_asset, mut out_index) = (u32::MAX, u32::MAX);
        let hit = unsafe { resource_chunk_ident(mgr, p, &mut out_asset, &mut out_index) };
        assert!(hit);
        assert_eq!(out_asset, a);
        assert_eq!(out_index, 3);

        // A pointer the manager never handed out reports false, leaving the out-params untouched.
        let (mut miss_asset, mut miss_index) = (0xAAAA_AAAAu32, 0xBBBB_BBBBu32);
        let miss = unsafe {
            resource_chunk_ident(
                mgr,
                0xdead_beef as *mut u8,
                &mut miss_asset,
                &mut miss_index,
            )
        };
        assert!(!miss);
        assert_eq!(miss_asset, 0xAAAA_AAAA, "out-param untouched on a miss");
        assert_eq!(miss_index, 0xBBBB_BBBB, "out-param untouched on a miss");

        // A null handle also reports false rather than dereferencing anything.
        assert!(!unsafe {
            resource_chunk_ident(core::ptr::null_mut(), p, &mut out_asset, &mut out_index)
        });
    }

    #[test]
    fn loader_queue_orders_by_priority_skips_unleased_and_de_queues() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(12),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let acq = |i: u32| unsafe { resource_request(mgr, a, i, 64 * 1024) };
        let (p0, p1, p2) = (acq(0), acq(1), acq(2));
        let slot = |p| unsafe { resource_slot_of(mgr, p) };
        let (s0, s1, s2) = (slot(p0), slot(p1), slot(p2));

        // Enqueue at priorities 30/10/20 → loader_next pops lowest-first: p1, p2, p0, then null.
        unsafe { resource_loader_enqueue(mgr, s0, 30) };
        unsafe { resource_loader_enqueue(mgr, s1, 10) };
        unsafe { resource_loader_enqueue(mgr, s2, 20) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p1);
        assert_eq!(unsafe { resource_loader_next(mgr) }, p2);
        assert_eq!(unsafe { resource_loader_next(mgr) }, p0);
        assert!(
            unsafe { resource_loader_next(mgr) }.is_null(),
            "queue drained"
        );
        // The drain finishes each popped chunk, releasing the lease the pop took.
        for s in [s0, s1, s2] {
            assert!(unsafe { resource_loader_release_owned(mgr, s) });
        }

        // remove de-queues.
        unsafe { resource_loader_enqueue(mgr, s0, 5) };
        unsafe { resource_loader_remove(mgr, s0) };
        assert!(
            unsafe { resource_loader_next(mgr) }.is_null(),
            "removed entry not returned"
        );

        // An unleased queued chunk is skipped and left resident for normal eviction.
        unsafe { resource_release(mgr, p1) }; // s1 now unleased (was leased once by acq)
        unsafe { resource_loader_enqueue(mgr, s1, 1) };
        assert!(
            unsafe { resource_loader_next(mgr) }.is_null(),
            "unleased queued chunk skipped"
        );

        // has_lowest: only true for a queued+leased chunk at u32::MAX.
        unsafe { resource_loader_enqueue(mgr, s2, u32::MAX) };
        assert!(unsafe { resource_loader_has_lowest(mgr) });
        unsafe { resource_loader_remove(mgr, s2) };
        assert!(!unsafe { resource_loader_has_lowest(mgr) });
    }

    /// The queue's scans visit only queued slots, through a bitset a scan clears lazily: a slot
    /// de-queued and then queued again must be found again, as must one evicted and reused.
    #[test]
    fn a_slot_queued_again_after_its_stale_bit_is_cleared_is_found() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(15),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let p0 = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        let s0 = unsafe { resource_slot_of(mgr, p0) };

        unsafe { resource_loader_enqueue(mgr, s0, 3) };
        unsafe { resource_loader_remove(mgr, s0) };
        // This scan finds the bit stale and clears it.
        assert!(!unsafe { resource_loader_has_any(mgr) });
        unsafe { resource_loader_enqueue(mgr, s0, 3) };
        assert!(unsafe { resource_loader_has_any(mgr) });
        assert_eq!(unsafe { resource_loader_next(mgr) }, p0);
        assert!(unsafe { resource_loader_next(mgr) }.is_null());

        // A slot in the last bitset word, past the first 32, is found too.
        let ps: Vec<_> = (1..40)
            .map(|i| unsafe { resource_request(mgr, a, i, 1024) })
            .collect();
        let last = *ps.last().unwrap();
        let s_last = unsafe { resource_slot_of(mgr, last) };
        assert!(
            s_last >= 32,
            "the test needs a slot in the second word, got {s_last}"
        );
        unsafe { resource_loader_enqueue(mgr, s_last, 1) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, last);
    }

    /// Every queue wait and fill the stats count, from either enqueue, also lands in exactly one
    /// histogram bucket.
    #[test]
    fn latency_histograms_count_every_sample() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(14),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        for i in 0..3 {
            let p = unsafe { resource_request(mgr, a, i, 4096) };
            assert!(!p.is_null());
            let slot = unsafe { resource_slot_of(mgr, p) };
            // The fill task's own requests come in through the owned enqueue; it is timed too.
            if i == 2 {
                unsafe { resource_loader_enqueue_owned(mgr, slot, 0) };
            } else {
                unsafe { resource_loader_enqueue(mgr, slot, 0) };
            }
            assert_eq!(unsafe { resource_loader_next(mgr) }, p);
            unsafe { resource_mark_ready(mgr, p) };
            if i == 2 {
                unsafe { resource_loader_release_owned(mgr, slot) };
            }
        }
        let mut s = Stats::default();
        unsafe { resource_stats(mgr, &mut s) };
        assert_eq!(s.queue_wait_samples, 3);
        assert_eq!(s.fill_samples, 3);
        let sum = |b: &[u32]| b.iter().map(|&n| u64::from(n)).sum::<u64>();
        assert_eq!(sum(&s.queue_wait_buckets), s.queue_wait_samples);
        assert_eq!(sum(&s.fill_buckets), s.fill_samples);
    }

    /// A re-enqueue of a still-queued chunk only ever makes it more urgent: a less urgent
    /// requester (a lowest-priority reservation re-requesting a chunk a voice is waiting on) must
    /// not push it to the back of the queue. Once popped, an enqueue starts afresh, so a failed
    /// read can still be requeued at the lowest priority.
    #[test]
    fn loader_re_enqueue_only_raises_priority_while_queued() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(13),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let acq = |i: u32| unsafe { resource_request(mgr, a, i, 64 * 1024) };
        let (p0, p1, p2) = (acq(0), acq(1), acq(2));
        let slot = |p| unsafe { resource_slot_of(mgr, p) };
        let (s0, s1, s2) = (slot(p0), slot(p1), slot(p2));

        // Plain protocol: s0 is wanted urgently, then re-requested at the lowest priority.
        unsafe { resource_loader_enqueue(mgr, s0, 10) };
        unsafe { resource_loader_enqueue(mgr, s1, 20) };
        unsafe { resource_loader_enqueue(mgr, s0, u32::MAX) };
        assert!(
            !unsafe { resource_loader_has_lowest(mgr) },
            "a less urgent re-enqueue keeps the queued priority"
        );
        // A more urgent re-enqueue still raises it.
        unsafe { resource_loader_enqueue(mgr, s1, 5) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p1);
        assert_eq!(unsafe { resource_loader_next(mgr) }, p0);

        // Popped, it takes no enqueue: its fill is in flight.
        unsafe { resource_loader_enqueue(mgr, s0, u32::MAX) };
        assert!(
            !unsafe { resource_loader_has_lowest(mgr) },
            "an enqueue of a chunk in flight is refused"
        );
        // The drain's failed-read requeue sets the priority afresh.
        unsafe { resource_loader_requeue_owned(mgr, s0, u32::MAX) };
        assert!(unsafe { resource_loader_has_lowest(mgr) });
        unsafe { resource_loader_remove(mgr, s0) };

        // The owned protocol follows the same rule.
        unsafe { resource_loader_enqueue_owned(mgr, s2, 10) };
        unsafe { resource_loader_enqueue_owned(mgr, s2, u32::MAX) };
        assert!(!unsafe { resource_loader_has_lowest(mgr) });
        assert_eq!(unsafe { resource_loader_next(mgr) }, p2);
        unsafe { resource_loader_release_owned(mgr, s2) };
    }

    /// The drain reads into a popped chunk across an await, and the requester may drop its lease
    /// meanwhile (a voice ends, a cursor seeks). `loader_next` therefore takes the queue's own lease
    /// as it pops a plain entry, so the chunk stays unevictable until `loader_release_owned`.
    #[test]
    fn loader_next_holds_a_plain_entry_until_release_owned() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(14),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        let external = |s| unsafe { resource_external_lease_count_by_slot(mgr, s) };
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        let s = unsafe { resource_slot_of(mgr, p) };

        unsafe { resource_loader_enqueue(mgr, s, 0) };
        assert_eq!(
            leases(s),
            1,
            "a waiting plain entry is held by its requester alone"
        );
        assert_eq!(unsafe { resource_loader_next(mgr) }, p);
        assert_eq!(leases(s), 2, "the pop takes the queue's lease");
        assert_eq!(external(s), 1, "which the external count excludes");

        // The requester walks away while the read is in flight: the chunk is still leased, so
        // memory pressure cannot evict it and hand its backing to another chunk.
        unsafe { resource_release(mgr, p) };
        assert_eq!(
            leases(s),
            1,
            "the queue's lease holds the chunk for the read"
        );
        assert_eq!(external(s), 0);
        assert!(
            !unsafe { resource_try_evict(mgr) },
            "nothing is evictable mid-read"
        );

        // The drain's terminal path releases it, once.
        assert!(unsafe { resource_loader_release_owned(mgr, s) });
        assert_eq!(leases(s), 0);
        assert!(
            !unsafe { resource_loader_release_owned(mgr, s) },
            "the release is idempotent"
        );
    }

    /// Releasing an asset while the loader reads into one of its chunks (a sample deleted mid-read)
    /// keeps that chunk's backing until the read is over: the read would otherwise write into
    /// memory handed to another chunk or back to the heap. The orphan resolves to no asset, so the
    /// fill publishes nothing, and `loader_release_owned` frees it.
    #[test]
    fn release_asset_keeps_a_chunk_being_read_until_release_owned() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let define = |n| unsafe {
            resource_define_asset(
                mgr,
                owner(n),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let a = define(16);
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        let s = unsafe { resource_slot_of(mgr, p) };
        unsafe { resource_loader_enqueue(mgr, s, 0) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p);
        unsafe { resource_release(mgr, p) };

        reset_evicts();
        unsafe { resource_release_asset(mgr, a) };
        assert_eq!(evicts(), 1, "the owner still hears its chunk go");
        assert_eq!(
            unsafe { resource_lease_count_by_slot(mgr, s) },
            1,
            "the queue's lease holds the orphan for the read"
        );
        let (mut asset, mut index) = (0u32, 0u32);
        assert!(unsafe { resource_chunk_ident(mgr, p, &mut asset, &mut index) });
        assert_eq!(
            asset,
            u32::MAX,
            "the orphan is no asset's: the fill resolves nothing"
        );
        assert!(
            !unsafe { resource_try_evict(mgr) },
            "an orphan is never evicted"
        );

        // The read lands: the backing is still the orphan's, not another chunk's.
        unsafe { core::ptr::write_bytes(p, 0xA5, 64 * 1024) };
        let b = define(17);
        let q = unsafe { resource_acquire(mgr, b, 0, 64 * 1024) };
        assert!(!q.is_null());
        assert_ne!(q, p, "the orphan's backing is not handed out mid-read");
        check_pattern(q, owner(17), 0, 64 * 1024);

        assert!(unsafe { resource_loader_release_owned(mgr, s) });
        assert_eq!(
            unsafe { resource_slot_of(mgr, p) },
            u32::MAX,
            "the read over, the orphan is freed"
        );
        assert!(
            !unsafe { resource_loader_release_owned(mgr, s) },
            "and released once"
        );
        unsafe { resource_release(mgr, q) };
    }

    /// An orphaned slab chunk goes back to the slab, not the heap: with every slab slot then
    /// leased, the slab still has room for all of them.
    #[test]
    fn an_orphaned_slab_chunk_returns_to_the_slab() {
        let (_buf, h) = arena(256 * 1024);
        let slot = 16 * 1024;
        let count = 4u32;
        let slab = unsafe {
            deluge_base_alloc::slab::deluge_slab_create_unmanaged(h, slot, count as usize)
        };
        assert!(!slab.is_null());
        let mgr = unsafe { resource_create(h, 16, 64) };
        unsafe { resource_set_slab(mgr, slab) };
        let define = |n| unsafe {
            resource_define_asset(
                mgr,
                owner(n),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_SLAB,
            )
        };
        let a = define(18);
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let p = unsafe { resource_request(mgr, a, 0, slot) };
        let s = unsafe { resource_slot_of(mgr, p) };
        unsafe { resource_loader_enqueue(mgr, s, 0) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p);
        unsafe { resource_release(mgr, p) };
        unsafe { resource_release_asset(mgr, a) };
        assert!(unsafe { resource_loader_release_owned(mgr, s) });

        let b = define(19);
        let held: Vec<_> = (0..count)
            .map(|n| unsafe { resource_acquire(mgr, b, n, slot) })
            .collect();
        assert!(
            held.iter().all(|q| !q.is_null()),
            "every slab slot is free again"
        );
        for q in held {
            unsafe { resource_release(mgr, q) };
        }
    }

    /// Removing a chunk the drain has already popped (the reader's invalidate walk) leaves the
    /// queue's lease in place: the read may still be in flight, and only the drain's
    /// `loader_release_owned` ends it.
    #[test]
    fn loader_remove_keeps_the_lease_of_a_popped_chunk() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(15),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        let s = unsafe { resource_slot_of(mgr, p) };

        unsafe { resource_loader_enqueue(mgr, s, 0) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p);
        unsafe { resource_release(mgr, p) };
        unsafe { resource_loader_remove(mgr, s) };
        assert_eq!(leases(s), 1, "the read in flight still holds the chunk");
        assert!(
            !unsafe { resource_try_evict(mgr) },
            "nothing is evictable mid-read"
        );

        assert!(unsafe { resource_loader_release_owned(mgr, s) });
        assert_eq!(leases(s), 0);
    }

    /// `loader_next` serves only leased chunks, so a plain entry whose enqueuer drops its lease is
    /// never loaded; `loader_enqueue_owned` gives the queue its own lease. Also covers the release
    /// discipline that keeps a queue lease from pinning the chunk forever.
    #[test]
    fn loader_enqueue_owned_survives_the_requester_dropping_its_lease() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(13),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Requested, not acquired: the loader serves only chunks still waiting for their fill.
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let acq = |i: u32| unsafe { resource_request(mgr, a, i, 64 * 1024) };
        let slot = |p| unsafe { resource_slot_of(mgr, p) };
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        let external = |s| unsafe { resource_external_lease_count_by_slot(mgr, s) };
        let (p0, p1) = (acq(0), acq(1));
        let (s0, s1) = (slot(p0), slot(p1));

        // Plain protocol: the enqueuer drops its lease and the entry is skipped.
        unsafe { resource_loader_enqueue(mgr, s0, 0) };
        unsafe { resource_release(mgr, p0) };
        assert!(
            unsafe { resource_loader_next(mgr) }.is_null(),
            "plain enqueue: dropping the requester's lease discards the queue entry"
        );

        // The owned protocol: same sequence, but the queue holds a lease of its own.
        unsafe { resource_loader_enqueue_owned(mgr, s1, 0) };
        assert_eq!(leases(s1), 2, "the requester's lease plus the queue's own");
        assert_eq!(external(s1), 1, "external count excludes the queue's own");
        unsafe { resource_release(mgr, p1) }; // the requester walks away
        assert_eq!(external(s1), 0, "nobody outside the queue wants it now");
        assert_eq!(
            unsafe { resource_loader_next(mgr) },
            p1,
            "the owned entry survives the requester dropping its lease"
        );

        // The drain's terminal path releases it: nothing is left pinning the chunk.
        assert!(
            unsafe { resource_loader_release_owned(mgr, s1) },
            "reports that there was a queue lease to release"
        );
        assert_eq!(
            leases(s1),
            0,
            "no lease left behind — the chunk is evictable"
        );
        assert!(
            !unsafe { resource_loader_release_owned(mgr, s1) },
            "idempotent: a second release is a no-op, not an underflow"
        );

        // Idempotent in the lease: a re-enqueue updates the priority without taking a second one.
        unsafe { resource_loader_enqueue_owned(mgr, s1, 5) };
        unsafe { resource_loader_enqueue_owned(mgr, s1, 1) };
        assert_eq!(leases(s1), 1, "one queue lease however many enqueues");

        // Erasing an entry drops its queue lease too, or `loader_remove` would pin the chunk.
        unsafe { resource_loader_remove(mgr, s1) };
        assert_eq!(leases(s1), 0, "remove released the queue's lease");
        assert!(unsafe { resource_loader_next(mgr) }.is_null());

        // A chunk enqueued under the plain protocol has no queue lease to release.
        let p2 = acq(2);
        let s2 = slot(p2);
        unsafe { resource_loader_enqueue(mgr, s2, 0) };
        assert!(
            !unsafe { resource_loader_release_owned(mgr, s2) },
            "plain-protocol chunk: nothing for the queue to release"
        );
        assert_eq!(leases(s2), 1, "and its requester's own lease is untouched");
    }

    /// A requestable asset and one chunk of it, requested (constructed, not yet filled) and queued
    /// under the queue's own lease, as `deluge_streaming_request_chunk` queues a reader's miss.
    fn queued_request(n: usize) -> (Vec<u128>, *mut DelugeResource, u32, *mut u8, u32) {
        let (buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(n),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        let p = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        assert!(!p.is_null());
        let s = unsafe { resource_slot_of(mgr, p) };
        unsafe { resource_loader_enqueue_owned(mgr, s, 0) };
        (buf, mgr, a, p, s)
    }

    /// A reader that misses a chunk whose fill is in flight requests it again, and the fill then
    /// completes while readers read it. The chunk must not be filled a second time: that read would
    /// write the card's bytes over a chunk readers are reading.
    #[test]
    fn loader_next_never_serves_a_chunk_whose_fill_completed() {
        let (_buf, mgr, _a, p, s) = queued_request(14);
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p, "the fill pops it");
        unsafe { resource_loader_enqueue_owned(mgr, s, 0) }; // a reader's miss, mid-fill
        assert_eq!(
            leases(s),
            2,
            "the requester's and the fill's: the re-request took none"
        );
        unsafe { resource_mark_ready(mgr, p) };
        assert!(
            unsafe { resource_loader_release_owned(mgr, s) },
            "the fill ends"
        );
        assert!(
            unsafe { resource_loader_next(mgr) }.is_null(),
            "a filled chunk is not filled again"
        );
        assert_eq!(leases(s), 1, "only the requester's lease is left");

        // Ready, it takes no enqueue and no queue lease.
        unsafe { resource_loader_enqueue_owned(mgr, s, 0) };
        assert_eq!(leases(s), 1, "no queue lease for a ready chunk");
        assert!(!unsafe { resource_loader_has_any(mgr) });
    }

    /// A chunk that becomes ready while it waits (a reservation fills it synchronously) is dropped
    /// from the queue with the queue's lease, not served.
    #[test]
    fn a_chunk_filled_while_it_waits_is_dropped_with_its_queue_lease() {
        let (_buf, mgr, _a, p, s) = queued_request(19);
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        assert_eq!(leases(s), 2, "the requester's lease plus the queue's own");
        unsafe { resource_mark_ready(mgr, p) };
        assert!(
            !unsafe { resource_loader_has_any(mgr) },
            "a ready entry is no work"
        );
        assert!(unsafe { resource_loader_next(mgr) }.is_null());
        assert_eq!(leases(s), 1, "the queue's lease went with its entry");
        assert!(
            !unsafe { resource_loader_release_owned(mgr, s) },
            "no queue lease is left to strand"
        );
    }

    /// A reader's re-request of a chunk in flight leaves the fill's state alone: releasing the asset
    /// still orphans the chunk, whose backing stays until the fill lets go, and removing the entry
    /// still leaves the fill its lease.
    #[test]
    fn a_re_request_mid_fill_keeps_the_chunk_for_the_read() {
        let (_buf, mgr, a, p, s) = queued_request(20);
        let leases = |s| unsafe { resource_lease_count_by_slot(mgr, s) };
        assert_eq!(unsafe { resource_loader_next(mgr) }, p, "the fill pops it");
        unsafe { resource_loader_enqueue_owned(mgr, s, 0) };
        unsafe { resource_loader_enqueue(mgr, s, 0) };
        unsafe { resource_loader_remove(mgr, s) }; // an invalidate walk
        assert_eq!(leases(s), 2, "the fill keeps its lease");
        unsafe { resource_release_asset(mgr, a) };
        assert_eq!(
            unsafe { resource_slot_of(mgr, p) },
            s,
            "orphaned, not freed, while the read is in flight"
        );
        unsafe { resource_release(mgr, p) }; // the requester's late release
        assert_eq!(leases(s), 1, "a late release leaves the fill its lease");
        assert!(
            unsafe { resource_loader_release_owned(mgr, s) },
            "the fill ends"
        );
        assert_eq!(
            unsafe { resource_slot_of(mgr, p) },
            NO_SLOT,
            "the orphan goes once the fill lets go"
        );
    }

    /// The same sequence across two threads, the fill task's and a reader's, ordered only by
    /// relaxed flags so ThreadSanitizer sees no ordering the manager does not itself provide. A
    /// second fill of the ready chunk is a write racing the reader's read: TSan reports it, and
    /// the pop's result shows it either way.
    #[test]
    fn a_reader_of_a_filled_chunk_never_races_a_second_fill() {
        use core::sync::atomic::{AtomicU32, Ordering::Relaxed};
        use std::sync::Arc;

        struct Shared {
            mgr: *mut DelugeResource,
            p: *mut u8,
            slot: u32,
            step: AtomicU32,
        }
        // SAFETY: the manager serializes itself; the payload is what the test is about.
        unsafe impl Send for Shared {}
        unsafe impl Sync for Shared {}
        // Bounded, so a panic on either side fails the test rather than hanging it.
        fn wait(step: &AtomicU32, at: u32) {
            let deadline = std::time::Instant::now() + std::time::Duration::from_secs(10);
            while step.load(Relaxed) != at {
                assert!(
                    std::time::Instant::now() < deadline,
                    "the other thread never reached step {at}"
                );
                std::thread::yield_now();
            }
        }

        let (_buf, mgr, a, p, slot) = queued_request(15);
        let sh = Arc::new(Shared {
            mgr,
            p,
            slot,
            step: AtomicU32::new(0),
        });
        let fill = {
            let sh = Arc::clone(&sh);
            std::thread::spawn(move || {
                let mgr = sh.mgr;
                assert_eq!(
                    unsafe { resource_loader_next(mgr) },
                    sh.p,
                    "the fill pops it"
                );
                sh.step.store(1, Relaxed);
                wait(&sh.step, 2); // the reader has queued it again
                unsafe { core::ptr::write_bytes(sh.p, 0xA5, 64) }; // the card read
                unsafe { resource_mark_ready(mgr, sh.p) };
                unsafe { resource_loader_release_owned(mgr, sh.slot) };
                sh.step.store(3, Relaxed);
                wait(&sh.step, 4); // the reader has read it
                let again = unsafe { resource_loader_next(mgr) };
                if !again.is_null() {
                    unsafe { core::ptr::write_bytes(again, 0x5A, 64) }; // the second card read
                    unsafe { resource_loader_release_owned(mgr, sh.slot) };
                }
                !again.is_null()
            })
        };
        wait(&sh.step, 1);
        // The reader misses the chunk mid-fill, requests it (a hit, leased) and queues it, as
        // the sample reader's `acquire_and_fill` does.
        assert!(
            unsafe { resource_try_acquire(mgr, a, 0) }.is_null(),
            "not ready mid-fill"
        );
        let requested = unsafe { resource_request(mgr, a, 0, 64 * 1024) };
        assert_eq!(requested, p, "the request hits the chunk being filled");
        unsafe { resource_loader_enqueue_owned(mgr, slot, 0) };
        sh.step.store(2, Relaxed);
        wait(&sh.step, 3);
        // Its next tick finds the chunk ready, leases it and reads it: the peak scan's read.
        let held = unsafe { resource_try_acquire(mgr, a, 0) };
        assert_eq!(held, p, "ready once the fill ends");
        let read = unsafe { core::ptr::read(held.add(5)) };
        sh.step.store(4, Relaxed);
        let filled_again = fill.join().unwrap();
        unsafe { resource_release(mgr, held) };
        unsafe { resource_release(mgr, requested) };
        assert_eq!(read, 0xA5, "the reader saw the first fill");
        assert!(!filled_again, "the filled chunk was not filled again");
    }

    #[test]
    fn stats_track_acquires_hits_materializes_evictions() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 8) }; // small table forces eviction
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(13),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let stats = || {
            let mut s = Stats::default();
            unsafe { resource_stats(mgr, &mut s) };
            s
        };

        // Miss → one acquire + one materialize; release so it's evictable.
        unsafe { resource_release(mgr, resource_acquire(mgr, a, 0, 16 * 1024)) };
        let s = stats();
        assert_eq!((s.acquires, s.acquire_hits, s.materializes), (1, 0, 1));

        // Hit on the resident chunk → acquire_hit, no new materialize.
        unsafe { resource_release(mgr, resource_acquire(mgr, a, 0, 16 * 1024)) };
        let s = stats();
        assert_eq!((s.acquires, s.acquire_hits, s.materializes), (2, 1, 1));

        // Churn distinct indices through the small table → evictions.
        for i in 1..30u32 {
            let q = unsafe { resource_acquire(mgr, a, i, 16 * 1024) };
            if !q.is_null() {
                unsafe { resource_release(mgr, q) };
            }
        }
        let s = stats();
        assert!(s.evictions >= 1, "small table forced evictions");
        assert_eq!(
            s.evictions,
            s.evictions_by_cost.iter().sum::<u64>(),
            "by-cost buckets sum to the total"
        );
        assert!(
            s.evictions_by_cost[COST_IO as usize] >= 1,
            "IO-cost chunks were evicted"
        );

        // reset zeroes everything.
        unsafe { resource_stats_reset(mgr) };
        let s = stats();
        assert_eq!((s.acquires, s.evictions), (0, 0));
    }

    thread_local! {
        static ADOPT_EVICTED: Cell<*mut u8> = const { Cell::new(core::ptr::null_mut()) };
    }
    unsafe extern "C" fn mock_adopt_evict(_ctx: *mut c_void, ptr: *mut u8) {
        ADOPT_EVICTED.with(|c| c.set(ptr));
    }

    #[test]
    fn adopt_object_is_value_evicted_and_leases_pin() {
        // Adopted blocks are evicted by rank alongside asset chunks, and a lease pins them.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        // A Source asset to coexist with the adopted blocks.
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Adopt a pinned (leased) block + an unpinned one (both heap blocks we "own").
        let pinned = unsafe { deluge_base_alloc::deluge_alloc(h, 32 * 1024, 16) };
        let cold = unsafe { deluge_base_alloc::deluge_alloc(h, 32 * 1024, 16) };
        assert!(!pinned.is_null() && !cold.is_null());
        assert_eq!(
            unsafe {
                resource_adopt(
                    mgr,
                    pinned,
                    32 * 1024,
                    COST_CPU,
                    core::ptr::null_mut(),
                    Some(mock_adopt_evict),
                )
            },
            pinned
        );
        unsafe { resource_add_lease(mgr, pinned) }; // pin it
        assert_eq!(
            unsafe {
                resource_adopt(
                    mgr,
                    cold,
                    32 * 1024,
                    COST_FREE,
                    core::ptr::null_mut(),
                    Some(mock_adopt_evict),
                )
            },
            cold
        );
        // Pressure: acquire+release Source chunks until eviction fires. The cold adopted block
        // (COST_FREE = cheapest to lose) should be the victim; the leased one must survive.
        ADOPT_EVICTED.with(|c| c.set(core::ptr::null_mut()));
        for n in 0..20u32 {
            let p = unsafe { resource_acquire(mgr, a, n, 32 * 1024) };
            if !p.is_null() {
                unsafe { resource_release(mgr, p) };
            }
        }
        assert_eq!(
            ADOPT_EVICTED.with(|c| c.get()),
            cold,
            "the cold adopted block must be the evicted one"
        );
        // The manager freed `cold`; `pinned` is still adopted, so free it here.
        unsafe { resource_release(mgr, pinned) };
        unsafe { deluge_base_alloc::deluge_free(h, pinned) };
    }

    #[test]
    fn evict_chunk_drops_one_without_on_evict() {
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(4),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p0 = unsafe { resource_acquire(mgr, a, 0, 32 * 1024) };
        let p1 = unsafe { resource_acquire(mgr, a, 1, 32 * 1024) };
        unsafe { resource_release(mgr, p0) };
        unsafe { resource_release(mgr, p1) };
        reset_evicts();
        unsafe { resource_evict_chunk(mgr, p1) }; // drop chunk 1 explicitly
        assert_eq!(evicts(), 0, "evict_chunk must NOT call on_evict");
        // Chunk 0 still resident (re-acquire = same ptr); chunk 1 gone (re-acquire
        // re-materializes).
        let p0b = unsafe { resource_acquire(mgr, a, 0, 32 * 1024) };
        assert_eq!(p0, p0b, "evict_chunk must only drop the named chunk");
        // evict_chunk on a stale/non-resident ptr is a harmless no-op.
        unsafe { resource_evict_chunk(mgr, p1) };
        unsafe { resource_evict_chunk(mgr, 0xdead_beef as *mut u8) };
    }

    #[test]
    fn add_lease_pins_a_held_chunk() {
        // acquire + add_lease holds two leases, so it takes two releases to become evictable.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(2),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let p = unsafe { resource_acquire(mgr, a, 0, 64 * 1024) }; // leases = 1
        assert!(!p.is_null());
        unsafe { resource_add_lease(mgr, p) }; // leases = 2
        unsafe { resource_release(mgr, p) }; // leases = 1: still pinned through churn
        for n in 1..20u32 {
            let q = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !q.is_null() {
                unsafe { resource_release(mgr, q) };
            }
        }
        check_pattern(p, owner(2), 0, 64 * 1024); // survived
        unsafe { resource_release(mgr, p) }; // leases = 0: now evictable
        reset_evicts();
        for n in 20..60u32 {
            let q = unsafe { resource_acquire(mgr, a, n, 64 * 1024) };
            if !q.is_null() {
                unsafe { resource_release(mgr, q) };
            }
        }
        assert!(evicts() >= 1, "unleased chunk should now be evictable");
        // add_lease on a non-resident pointer is a harmless no-op.
        unsafe { resource_add_lease(mgr, 0xdead_beef as *mut u8) };
    }

    #[test]
    fn request_self_protects_siblings_during_alloc() {
        // While a self-protecting asset allocates under pressure, eviction must take another
        // asset's chunk, never one of its own.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let victim = unsafe {
            resource_define_asset(
                mgr,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let cache = unsafe {
            resource_define_asset(
                mgr,
                owner(2),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(mgr, cache, Some(mock_construct)) };
        unsafe { resource_set_self_protect(mgr, cache, true) };
        // One evictable victim-asset chunk (older), then several cache chunks (newer, so by
        // recency they'd be the eviction pick if not for self-protect).
        let v = unsafe { resource_acquire(mgr, victim, 0, 48 * 1024) };
        unsafe { resource_release(mgr, v) };
        let mut cache_ptrs = std::vec![];
        for n in 0..3u32 {
            let p = unsafe { resource_request(mgr, cache, n, 48 * 1024) };
            if p.is_null() {
                break;
            }
            unsafe { resource_release(mgr, p) }; // unleased, like a real cache cluster
            cache_ptrs.push(p);
        }
        // Under pressure, this must evict the victim asset's chunk, not a cache chunk.
        reset_evicts();
        let p = unsafe { resource_request(mgr, cache, 99, 48 * 1024) };
        assert!(!p.is_null());
        // Every prior cache chunk is still resident (a re-request is a cache hit → same ptr).
        for (n, &cp) in cache_ptrs.iter().enumerate() {
            let again = unsafe { resource_request(mgr, cache, n as u32, 48 * 1024) };
            assert_eq!(again, cp, "cache chunk {n} must not have been self-evicted");
            unsafe { resource_release(mgr, again) };
        }
    }

    #[test]
    fn evict_tail_first_takes_highest_index() {
        // A prefix-dependent asset: only its highest-index resident chunk may be evicted.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 16, 64) };
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(5),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_CPU,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(mgr, a, Some(mock_construct)) };
        unsafe { resource_set_evict_tail_first(mgr, a, true) };
        // Chunks 0..=3, unleased, with 3 touched most recently: tail-first must override recency.
        let mut ps = std::vec![];
        for n in 0..4u32 {
            let p = unsafe { resource_request(mgr, a, n, 32 * 1024) };
            assert!(!p.is_null());
            unsafe { resource_release(mgr, p) };
            ps.push(p);
        }
        unsafe { resource_touch(mgr, ps[3]) }; // make 3 most-recently-used
        unsafe { resource_touch(mgr, ps[2]) };
        // Another asset forces an eviction, which must take chunk 3 rather than the LRU chunk.
        let other = unsafe {
            resource_define_asset(
                mgr,
                owner(6),
                Some(mock_materialize),
                None,
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // Fill until an eviction happens.
        for n in 0..20u32 {
            let q = unsafe { resource_acquire(mgr, other, n, 32 * 1024) };
            if q.is_null() {
                break;
            }
            unsafe { resource_release(mgr, q) };
        }
        let h3 = unsafe { resource_request(mgr, a, 3, 32 * 1024) };
        unsafe { resource_release(mgr, h3) };
        // Chunks 0..3 must keep their original backings: a non-highest chunk was never evicted.
        for n in 0..3u32 {
            let again = unsafe { resource_request(mgr, a, n, 32 * 1024) };
            assert_eq!(
                again, ps[n as usize],
                "tail-first must not evict non-highest chunk {n}"
            );
            unsafe { resource_release(mgr, again) };
        }
    }

    /// Releasing an asset frees every resident chunk of it, highest index first, including across
    /// gaps in its indices, and leaves other assets' chunks alone; its slot then starts afresh.
    #[test]
    fn release_asset_frees_every_chunk_highest_first_and_only_its_own() {
        let (_buf, h) = arena(512 * 1024);
        let mgr = unsafe { resource_create(h, 4, 64) };
        let define = |n: usize| unsafe {
            resource_define_asset(
                mgr,
                owner(n),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        let (a, b) = (define(30), define(31));
        unsafe { resource_set_evict_tail_first(mgr, a, true) };
        for index in [0u32, 2, 3, 7] {
            let p = unsafe { resource_acquire(mgr, a, index, 4096) };
            assert!(!p.is_null());
        }
        let kept = unsafe { resource_acquire(mgr, b, 2, 4096) };
        assert!(!kept.is_null());

        reset_evicts();
        unsafe { resource_release_asset(mgr, a) };
        assert_eq!(evicted_indices(), vec![7, 3, 2, 0]);
        for index in [0u32, 2, 3, 7] {
            // SAFETY: `mgr` is live.
            let (indexed, linear) =
                unsafe { crate::manager::debug_find_resident_both(mgr, a, index) };
            assert_eq!(
                (indexed, linear),
                (None, None),
                "chunk {index} of the released asset"
            );
        }
        // SAFETY: as above.
        let (indexed, _) = unsafe { crate::manager::debug_find_resident_both(mgr, b, 2) };
        assert!(indexed.is_some(), "the other asset's chunk stays");

        // A new asset in the released slot counts its chunks from nothing.
        let c = define(32);
        let p = unsafe { resource_acquire(mgr, c, 1, 4096) };
        assert!(!p.is_null());
        reset_evicts();
        unsafe { resource_release_asset(mgr, c) };
        assert_eq!(evicted_indices(), vec![1]);
    }

    #[test]
    fn release_asset_evicts_chunks_and_frees_slot() {
        // Retiring an asset frees its chunks (calling on_evict for each) and its slot.
        let (_buf, h) = arena(256 * 1024);
        let mgr = unsafe { resource_create(h, 2, 64) }; // only 2 asset slots
        let a = unsafe {
            resource_define_asset(
                mgr,
                owner(11),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        // One leased and one unleased chunk; both are freed.
        let p0 = unsafe { resource_acquire(mgr, a, 0, 32 * 1024) };
        let p1 = unsafe { resource_acquire(mgr, a, 1, 32 * 1024) };
        assert!(!p0.is_null() && !p1.is_null());
        unsafe { resource_release(mgr, p1) };
        reset_evicts();
        unsafe { resource_release_asset(mgr, a) };
        assert_eq!(evicts(), 2, "on_evict fires for every resident chunk");
        // The slot is reusable: fill both slots, proving `a` was actually freed.
        for n in 0..2u32 {
            let id = unsafe {
                resource_define_asset(
                    mgr,
                    owner(20 + n as usize),
                    Some(mock_materialize),
                    None,
                    core::ptr::null_mut(),
                    COST_IO,
                    BACKING_HEAP,
                )
            };
            assert_ne!(
                id, 0xFFFF_FFFF,
                "asset slot {n} should be free after release"
            );
        }
        // `a`'s id may now belong to a new asset; only check the manager still works.
        let again = unsafe { resource_acquire(mgr, a, 0, 32 * 1024) };
        let _ = again;
    }

    #[test]
    fn eviction_revalidate_never_frees_leased() {
        reset_evicts();
        let mut buf = std::vec![0u128; (256 * 1024usize).div_ceil(16)];
        let heap = crate::sync::stubs::test_heap(&mut buf);
        let m = unsafe { resource_create(heap, 2, 2) }; // 2 chunk slots
        let asset = unsafe {
            resource_define_asset(
                m,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                crate::COST_IO,
                BACKING_HEAP,
            )
        };
        // Fill both slots; keep a hard lease on the first.
        let p0 = unsafe { resource_acquire(m, asset, 0, 4096) };
        let p1 = unsafe { resource_acquire(m, asset, 1, 4096) };
        assert!(!p0.is_null() && !p1.is_null());
        unsafe { resource_release(m, p1) }; // slot 1 now evictable, slot 0 leased
        let p2 = unsafe { resource_acquire(m, asset, 2, 4096) };
        assert!(
            !p2.is_null(),
            "should have evicted the unleased slot and succeeded"
        );
        // The leased chunk (index 0) must still be resident + un-corrupted.
        assert_eq!(
            unsafe { *p0 },
            pattern(owner(1), 0),
            "leased chunk was wrongly evicted"
        );
        assert_eq!(evicts(), 1, "exactly the one unleased chunk was evicted");
        let _ = buf;
    }

    #[test]
    fn concurrent_lease_churn_holds_invariants() {
        use core::sync::atomic::{AtomicBool, Ordering};
        use std::sync::Arc;

        // The handle is shared across contexts, as on device; the arena outlives both threads.
        #[derive(Clone, Copy)]
        struct H(*mut crate::DelugeResource);
        // SAFETY: every shared access goes through the masked helpers under test.
        unsafe impl Send for H {}

        let mut buf = std::vec![0u128; (512 * 1024usize).div_ceil(16)];
        let heap = crate::sync::stubs::test_heap(&mut buf);
        let m = unsafe { resource_create(heap, 2, 16) };
        let asset = unsafe {
            resource_define_asset(
                m,
                owner(1),
                Some(mock_materialize),
                None,
                core::ptr::null_mut(),
                crate::COST_IO,
                BACKING_HEAP,
            )
        };
        let handle = H(m);
        let stop = Arc::new(AtomicBool::new(false));

        let stop_a = Arc::clone(&stop);
        let a = std::thread::spawn(move || {
            // Force whole-struct capture: disjoint capture would take just the raw-pointer field,
            // bypassing `H`'s Send.
            let handle = handle;
            let H(m) = handle;
            for _ in 0..20_000 {
                let p = unsafe { resource_acquire(m, asset, 0, 4096) };
                if !p.is_null() {
                    unsafe { resource_add_lease(m, p) };
                    unsafe { resource_touch(m, p) };
                    unsafe { resource_release(m, p) };
                    unsafe { resource_release(m, p) };
                }
                if stop_a.load(Ordering::Relaxed) {
                    break;
                }
            }
        });
        let b = std::thread::spawn(move || {
            let handle = handle; // whole-struct capture, as above
            let H(m) = handle;
            for i in 0..20_000u32 {
                let p = unsafe { resource_acquire(m, asset, i % 4, 4096) };
                if !p.is_null() {
                    unsafe { resource_mark_dirty(m, p, true) };
                    unsafe { resource_mark_dirty(m, p, false) };
                    unsafe { resource_release(m, p) };
                }
            }
        });
        a.join().unwrap();
        stop.store(true, Ordering::Relaxed);
        b.join().unwrap();
        // No panic or deadlock, and the cache is intact afterwards.
        let p = unsafe { resource_acquire(m, asset, 0, 4096) };
        assert!(!p.is_null(), "acquire after churn must succeed");
        check_pattern(p, owner(1), 0, 4096);
        unsafe { resource_release(m, p) };
        let _ = buf; // keep the arena alive to here
    }

    #[test]
    fn concurrent_enqueue_drain_holds_invariants() {
        // Enqueue from one thread races the drain (`loader_next` then `mark_ready`, as the
        // streaming fill task does) on another. Priorities vary independently of the index, so a
        // still-queued slot is re-enqueued with a different priority while it may be mid-pop.
        use core::sync::atomic::{AtomicBool, Ordering};
        use std::sync::Arc;
        use std::time::{Duration, Instant};

        // Genuine cross-thread contention on the masked helpers.
        #[derive(Clone, Copy)]
        struct H(*mut crate::DelugeResource);
        // SAFETY: every shared access goes through the masked helpers.
        unsafe impl Send for H {}

        const CHUNK_CAP: usize = 16;
        const NUM_INDICES: u32 = 4; // < CHUNK_CAP: leaves headroom, no eviction pressure
        const ITERS: u32 = 20_000;
        const DEADLINE: Duration = Duration::from_secs(30);

        let mut buf = std::vec![0u128; (512 * 1024usize).div_ceil(16)];
        let heap = crate::sync::stubs::test_heap(&mut buf);
        let m = unsafe { resource_create(heap, 2, CHUNK_CAP) };
        let asset = unsafe {
            resource_define_asset(
                m,
                owner(1),
                Some(mock_materialize),
                None,
                core::ptr::null_mut(),
                crate::COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(m, asset, Some(mock_construct)) };
        let handle = H(m);
        let stop = Arc::new(AtomicBool::new(false));
        // Set by the producer's first enqueue: the consumer waits for it, so a producer the scheduler starts late
        // still races the drain instead of finding it already finished.
        let enqueued = Arc::new(AtomicBool::new(false));

        // Producer: request (leased, constructed) then enqueue. `priority` cycles on a slower
        // period than `index`, so re-enqueues change the priority.
        let stop_p = Arc::clone(&stop);
        let enqueued_p = Arc::clone(&enqueued);
        let producer = std::thread::spawn(move || {
            // Force whole-struct capture (see concurrent_lease_churn_holds_invariants).
            let handle = handle;
            let H(m) = handle;
            for i in 0..ITERS {
                let index = i % NUM_INDICES;
                let priority = (i / NUM_INDICES) % 4;
                let p = unsafe { resource_request(m, asset, index, 4096) };
                if !p.is_null() {
                    let slot = unsafe { resource_slot_of(m, p) };
                    unsafe { resource_loader_enqueue(m, slot, priority) };
                    enqueued_p.store(true, Ordering::Release);
                }
                if stop_p.load(Ordering::Relaxed) {
                    break;
                }
            }
        });

        // Consumer: pop, mark ready, then drop the requester's lease. It starts polling once the producer has
        // enqueued, and polls until it has drained some work as well as for ITERS polls; the deadline turns a
        // producer that never enqueues into a failure with a message.
        let enqueued_c = Arc::clone(&enqueued);
        let consumer = std::thread::spawn(move || {
            let handle = handle; // whole-struct capture, as above
            let H(m) = handle;
            let deadline = Instant::now() + DEADLINE;
            let mut drained = 0u32;
            let mut polls = 0u32;
            while polls < ITERS || drained == 0 {
                if Instant::now() >= deadline {
                    return Err((enqueued_c.load(Ordering::Acquire), polls, drained));
                }
                if !enqueued_c.load(Ordering::Acquire) {
                    std::thread::yield_now();
                    continue;
                }
                polls += 1;
                let p = unsafe { resource_loader_next(m) };
                if !p.is_null() {
                    unsafe { resource_mark_ready(m, p) };
                    unsafe { resource_release(m, p) };
                    drained += 1;
                }
            }
            Ok(drained)
        });

        producer.join().unwrap();
        stop.store(true, Ordering::Relaxed);
        let drained = match consumer.join().unwrap() {
            Ok(drained) => drained,
            Err((started, polls, drained)) => panic!(
                "the consumer drained nothing within {DEADLINE:?} (producer enqueued: {started}, polls: {polls}, \
                 drained: {drained})"
            ),
        };

        // Drain what the producer left queued.
        loop {
            let p = unsafe { resource_loader_next(m) };
            if p.is_null() {
                break;
            }
            unsafe { resource_mark_ready(m, p) };
            unsafe { resource_release(m, p) };
        }

        assert!(
            drained > 0,
            "the consumer should have drained at least one enqueued chunk"
        );

        // The manager is still coherent afterwards.
        let p = unsafe { resource_request(m, asset, 0, 4096) };
        assert!(!p.is_null(), "request after churn must succeed");
        unsafe { resource_release(m, p) };
        let _ = buf; // keep the arena alive to here
    }

    /// A manager with `chunk_cap` slots and one requestable asset, for the index tests.
    fn indexed_mgr(
        chunk_cap: usize,
        arena_bytes: usize,
    ) -> (
        Vec<u128>,
        *mut DelugeResource,
        u32,
        *mut deluge_base_alloc::DelugeHeap,
    ) {
        let (buf, h) = arena(arena_bytes);
        let m = unsafe { resource_create(h, 16, chunk_cap) };
        let a = unsafe {
            resource_define_asset(
                m,
                owner(1),
                Some(mock_materialize),
                Some(mock_on_evict),
                core::ptr::null_mut(),
                COST_IO,
                BACKING_HEAP,
            )
        };
        unsafe { resource_set_construct(m, a, Some(mock_construct)) };
        (buf, m, a, h)
    }

    fn stats_of(m: *mut DelugeResource) -> Stats {
        let mut s = Stats::default();
        unsafe { resource_stats(m, &mut s) };
        s
    }

    /// A lookup miss must not walk the whole chunk table. Asserted on slots visited, which is
    /// exact, rather than time, which would be flaky.
    #[test]
    fn a_missing_key_does_not_scan_the_chunk_table() {
        let chunk_cap = 512;
        let (buf, m, a, _h) = indexed_mgr(chunk_cap, 4 * 1024 * 1024);
        // One resident chunk, so the table is non-trivially populated.
        let p = unsafe { resource_request(m, a, 0, 4096) };
        assert!(!p.is_null());

        unsafe { resource_stats_reset(m) };
        // A non-resident index: the miss path.
        assert!(unsafe { resource_peek(m, a, 999) }.is_null());
        let s = stats_of(m);

        assert!(s.scan_resident_calls >= 1, "the lookup should have run");
        assert!(
            s.scan_resident_slots < chunk_cap as u64 / 8,
            "a miss visited {} slots of {chunk_cap} — it is still scanning the table",
            s.scan_resident_slots
        );
        unsafe { resource_release(m, p) };
        let _ = buf;
    }

    /// A pointer lookup, which backs every pointer-keyed entry point, must not walk the table.
    #[test]
    fn a_pointer_lookup_does_not_scan_the_chunk_table() {
        let chunk_cap = 512;
        let (buf, m, a, _h) = indexed_mgr(chunk_cap, 8 * 1024 * 1024);
        // Populate enough slots that a linear scan would be obvious in the counter.
        let ptrs: Vec<*mut u8> = (0..64)
            .map(|i| {
                let p = unsafe { resource_request(m, a, i, 4096) };
                assert!(!p.is_null());
                p
            })
            .collect();

        unsafe { resource_stats_reset(m) };
        // The last one: the worst case for a linear scan.
        let last = *ptrs.last().unwrap();
        unsafe { resource_add_lease(m, last) };
        unsafe { resource_release(m, last) };
        let s = stats_of(m);

        assert!(s.scan_ptr_calls >= 1, "the lookup should have run");
        assert!(
            s.scan_ptr_slots < 16 * s.scan_ptr_calls,
            "a pointer lookup visited {} slots over {} calls — it is still scanning",
            s.scan_ptr_slots,
            s.scan_ptr_calls
        );
        unsafe { debug_assert_index_consistent(m) };
        for p in ptrs {
            unsafe { resource_release(m, p) };
        }
        let _ = buf;
    }

    /// The index agrees with a brute-force scan for every probed key across churn.
    ///
    /// A false positive is caught by re-validation, but a false negative is silent: the caller
    /// would allocate a second chunk for a resident key.
    #[test]
    fn indexed_lookup_agrees_with_a_brute_force_scan_across_churn() {
        // A small arena, so eviction runs and the churn exercises index removal too.
        let (buf, m, a, _h) = indexed_mgr(256, 512 * 1024);
        let mut leased: Vec<(u32, *mut u8)> = Vec::new();

        // Deterministic pseudo-random churn (xorshift): request some indices, release others.
        let mut x: u32 = 0x1234_5678;
        let next = |x: &mut u32| {
            *x ^= *x << 13;
            *x ^= *x >> 17;
            *x ^= *x << 5;
            *x
        };
        for _ in 0..300 {
            let idx = next(&mut x) % 40;
            if next(&mut x) % 3 == 0 {
                if let Some(pos) = leased.iter().position(|&(i, _)| i == idx) {
                    let (_, p) = leased.remove(pos);
                    unsafe { resource_release(m, p) }; // now evictable
                }
            } else if !leased.iter().any(|&(i, _)| i == idx) {
                let p = unsafe { resource_request(m, a, idx, 4096) };
                if !p.is_null() {
                    leased.push((idx, p));
                }
            }

            // Compare with the manager's own brute-force scan; eviction can drop any unleased
            // chunk, so the test cannot model residency itself.
            for probe in 0..48u32 {
                let (indexed, linear) = unsafe { debug_find_resident_both(m, a, probe) };
                assert_eq!(
                    indexed, linear,
                    "index disagrees with the linear scan for cluster {probe}"
                );
            }
        }
        unsafe { debug_assert_index_consistent(m) };
        for (_, p) in leased {
            unsafe { resource_release(m, p) };
        }
        let _ = buf;
    }

    /// `evict_chunk` and `release_asset` clear slots outside `evict_slot`; each must unlink them
    /// from the index, or a dangling link points into a recycled slot.
    #[test]
    fn teardown_paths_keep_the_index_consistent() {
        let (buf, m, a, _h) = indexed_mgr(128, 2 * 1024 * 1024);
        let ptrs: Vec<*mut u8> = (0..12)
            .map(|i| {
                let p = unsafe { resource_request(m, a, i, 4096) };
                assert!(!p.is_null());
                p
            })
            .collect();
        unsafe { debug_assert_index_consistent(m) };

        // evict_chunk: the owner discards two chunks outright.
        for p in ptrs.iter().take(2) {
            unsafe { resource_release(m, *p) };
            unsafe { resource_evict_chunk(m, *p) };
        }
        unsafe { debug_assert_index_consistent(m) };
        for probe in 0..12u32 {
            let (indexed, linear) = unsafe { debug_find_resident_both(m, a, probe) };
            assert_eq!(indexed, linear, "after evict_chunk, cluster {probe}");
        }

        // release_asset: full owner teardown drops every remaining chunk.
        for p in ptrs.iter().skip(2) {
            unsafe { resource_release(m, *p) };
        }
        unsafe { resource_release_asset(m, a) };
        unsafe { debug_assert_index_consistent(m) };
        for probe in 0..12u32 {
            let (indexed, linear) = unsafe { debug_find_resident_both(m, a, probe) };
            assert_eq!(indexed, linear, "after release_asset, cluster {probe}");
            assert!(indexed.is_none(), "cluster {probe} should be gone");
        }
        let _ = buf;
    }

    /// Adopted chunks, which are not in the key index, coexist with indexed lookups.
    #[test]
    fn adopted_chunks_stay_out_of_the_index_without_breaking_lookups() {
        let (buf, m, a, h) = indexed_mgr(64, 2 * 1024 * 1024);
        let p = unsafe { resource_request(m, a, 7, 4096) };
        assert!(!p.is_null());

        let blocks: Vec<*mut u8> = (0..8)
            .map(|_| {
                let raw = unsafe { deluge_base_alloc::deluge_alloc(h, 1024, 16) };
                assert!(!raw.is_null());
                unsafe { resource_adopt(m, raw, 1024, COST_IO, core::ptr::null_mut(), None) }
            })
            .collect();
        for b in &blocks {
            assert!(!b.is_null(), "adopt should succeed");
        }

        // The indexed lookup is unaffected by the adopted chunks sharing a key.
        assert!(!unsafe { resource_peek(m, a, 7) }.is_null());
        assert!(unsafe { resource_peek(m, a, 8) }.is_null());

        unsafe { resource_release(m, p) };
        let _ = buf;
    }
}
