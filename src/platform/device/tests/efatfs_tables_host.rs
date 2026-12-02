//! The efatfs handle tables' in-place `clear()`, which a card swap's remount empties them with:
//! every slot frees, and a write-back captured before the clear cannot land in the slot a file
//! opened on the new card takes.
//!
//! A freshly built table, which the remount used to assign over each static, restarts the
//! generations at 0, so the new file's slot carried the generation the stale capture held.

use deluge_platform_device::storage::efatfs::portable::{
    DirCursor, DirHandleTable, FileKey, HandleTable, MapHandoff, MapState, TaskFileTable,
};
use embedded_fatfs::{FILE_CONTEXT_BYTES, FileContext};

/// A detached context for a file whose data starts at `first_cluster`, with a directory entry at
/// `first_cluster * 32` that records `size` bytes, so [`FileKey::of`] tells two apart.
fn ctx(first_cluster: u32, size: u32) -> FileContext {
    let mut b = [0u8; FILE_CONTEXT_BYTES];
    b[0] = 1; // the encoding's version
    b[1] = 0b101; // has a first cluster, has an entry
    b[4..8].copy_from_slice(&first_cluster.to_le_bytes());
    b[16..24].copy_from_slice(&(u64::from(first_cluster) * 32).to_le_bytes());
    // The entry's raw 32 bytes start at 24; its file size is their last four.
    b[24 + 28..24 + 32].copy_from_slice(&size.to_le_bytes());
    FileContext::from_bytes(&b).expect("a well-formed encoding")
}

#[test]
fn a_cleared_read_table_frees_every_slot() {
    let mut t = HandleTable::<8>::new();
    let handles: Vec<u32> = (1..=8).map(|c| t.insert(ctx(c, 100)).unwrap()).collect();
    t.clear();
    for h in handles {
        assert!(t.checkout(h).is_none(), "handle {h} survived the clear");
    }
    assert_eq!(
        t.insert(ctx(9, 100)),
        Some(0),
        "the cleared table fills from slot 0"
    );
}

#[test]
fn a_read_write_back_captured_before_the_clear_is_stale() {
    let mut t = HandleTable::<8>::new();
    let old = t.insert(ctx(1, 100)).unwrap();
    let (generation, captured) = t.checkout(old).unwrap();
    t.clear();
    let new = t.insert(ctx(2, 100)).unwrap();
    assert_eq!(
        new, old,
        "the new card's file takes the stale handle's slot"
    );

    t.commit(old, generation, captured);

    let (_, now) = t.checkout(new).unwrap();
    assert_eq!(
        now.first_cluster(),
        Some(2),
        "the old card's context landed in the new slot"
    );
}

#[test]
fn a_cleared_task_file_table_frees_every_slot_and_rejects_a_stale_write_back() {
    let mut t = TaskFileTable::new();
    let old = t.insert(ctx(1, 100)).unwrap();
    assert!(t.seek(old, 40));
    let (generation, captured, _) = t.checkout(old).unwrap();
    t.clear();
    assert!(
        t.checkout(old).is_none(),
        "the task file survived the clear"
    );

    let new = t.insert(ctx(2, 100)).unwrap();
    assert_eq!(new, old);
    t.commit(old, generation, captured, 40);

    let (_, now, position) = t.checkout(new).unwrap();
    assert_eq!(
        now.first_cluster(),
        Some(2),
        "the old card's context landed in the new slot"
    );
    assert_eq!(
        position, 0,
        "the old card's position landed in the new slot"
    );
}

#[test]
fn a_cleared_dir_table_frees_every_slot() {
    let mut t = DirHandleTable::new();
    let handles: Vec<u32> = (0..8)
        .map(|_| t.insert(DirCursor::default()).unwrap())
        .collect();
    t.clear();
    for h in handles {
        assert!(
            t.get_mut(h).is_none(),
            "directory handle {h} survived the clear"
        );
    }
    assert_eq!(t.insert(DirCursor::default()), Some(0));
}

#[test]
fn a_cleared_map_handoff_hands_back_nothing() {
    let file = ctx(1, 100);
    let mut handoff = MapHandoff::<4>::new();
    handoff.put(FileKey::of(&file).unwrap(), MapState::Unmappable);
    handoff.clear();
    assert_eq!(handoff.take(&file), MapState::Unmapped);
}

/// The control for the handoff test above: without the clear, the kept map comes back.
#[test]
fn an_uncleared_map_handoff_hands_back_the_kept_map() {
    let file = ctx(1, 100);
    let mut handoff = MapHandoff::<4>::new();
    handoff.put(FileKey::of(&file).unwrap(), MapState::Unmappable);
    assert_eq!(handoff.take(&file), MapState::Unmappable);
}
