//! Which app slot holds which hosted MIDI device, following the SDK's device events.
//!
//! A device that attaches takes the lowest free slot and a new generation (never 0), so the app sees a device
//! replaced in its slot even when it came back between two looks. A device that leaves frees its slot. When the SDK
//! lost events, [`HostSlots::reconcile`] brings the slots back to the devices attached now.

/// The app's slots: which device each holds, under which generation.
pub(crate) struct HostSlots<Id: Copy + Eq, const N: usize> {
    slots: [Option<(Id, u32)>; N],
    /// The last generation given.
    last: u32,
}

impl<Id: Copy + Eq, const N: usize> HostSlots<Id, N> {
    /// Every slot empty.
    pub(crate) const fn new() -> Self {
        Self {
            slots: [None; N],
            last: 0,
        }
    }

    /// `id` attached: the lowest free slot takes it under a new generation. A device already in a slot keeps it; with
    /// no slot free it is not given one until a [`reconcile`](Self::reconcile) finds it attached and a slot free, so
    /// a caller sizes the slots for every device the host can hold.
    pub(crate) fn on_attached(&mut self, id: Id) {
        if self.slot_of(id).is_some() {
            return;
        }
        if let Some(free) = self.slots.iter().position(Option::is_none) {
            self.last = self.last.wrapping_add(1).max(1);
            self.slots[free] = Some((id, self.last));
        }
    }

    /// `id` left: its slot is free.
    pub(crate) fn on_detached(&mut self, id: Id) {
        if let Some(slot) = self.slot_of(id) {
            self.slots[slot] = None;
        }
    }

    /// Bring the slots to the devices `attached` now: free the slots of devices not among them, then give slots to
    /// those without one, in `attached` order. A device in both keeps its slot and generation.
    pub(crate) fn reconcile(&mut self, attached: &[Id]) {
        for slot in &mut self.slots {
            if slot.is_some_and(|(id, _)| !attached.contains(&id)) {
                *slot = None;
            }
        }
        for &id in attached {
            self.on_attached(id);
        }
    }

    /// `slot`'s device.
    pub(crate) fn id(&self, slot: usize) -> Option<Id> {
        self.slots.get(slot).copied().flatten().map(|(id, _)| id)
    }

    /// `slot`'s generation; 0 for an empty slot or one out of range.
    pub(crate) fn generation(&self, slot: usize) -> u32 {
        self.slots
            .get(slot)
            .copied()
            .flatten()
            .map_or(0, |(_, g)| g)
    }

    /// `slot`'s device, if it is the one given `generation`.
    pub(crate) fn id_of(&self, slot: usize, generation: u32) -> Option<Id> {
        self.slots
            .get(slot)
            .copied()
            .flatten()
            .filter(|&(_, g)| g == generation)
            .map(|(id, _)| id)
    }

    fn slot_of(&self, id: Id) -> Option<usize> {
        self.slots
            .iter()
            .position(|s| s.is_some_and(|(held, _)| held == id))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_attach_takes_the_lowest_free_slot_with_a_new_generation() {
        let mut s = HostSlots::<u8, 6>::new();
        s.on_attached(10);
        s.on_attached(11);
        assert_eq!((s.id(0), s.generation(0)), (Some(10), 1));
        assert_eq!((s.id(1), s.generation(1)), (Some(11), 2));
        assert_eq!((s.id(2), s.generation(2)), (None, 0));
    }

    #[test]
    fn an_attach_for_a_device_already_in_a_slot_keeps_it() {
        let mut s = HostSlots::<u8, 6>::new();
        s.on_attached(10);
        s.on_attached(10);
        assert_eq!((s.id(0), s.generation(0)), (Some(10), 1));
        assert_eq!(s.id(1), None);
    }

    #[test]
    fn a_detach_frees_the_slot() {
        let mut s = HostSlots::<u8, 6>::new();
        s.on_attached(10);
        s.on_detached(10);
        assert_eq!((s.id(0), s.generation(0)), (None, 0));
        s.on_detached(12);
        assert_eq!(
            s.id(0),
            None,
            "a detach for a device in no slot changes nothing"
        );
    }

    #[test]
    fn a_replug_between_polls_gets_a_new_generation() {
        let mut s = HostSlots::<u8, 6>::new();
        s.on_attached(10);
        let g = s.generation(0);
        s.on_detached(10);
        s.on_attached(12);
        assert_eq!(s.id(0), Some(12));
        assert_ne!(s.generation(0), g);
        assert_eq!(s.id_of(0, g), None, "the old generation reaches nothing");
        assert_eq!(s.id_of(0, s.generation(0)), Some(12));
    }

    #[test]
    fn reconcile_matches_the_attached_set_exactly() {
        let mut s = HostSlots::<u8, 6>::new();
        s.on_attached(10);
        s.on_attached(11);
        let kept = s.generation(1);
        s.reconcile(&[11, 13]);
        assert_eq!(
            (s.id(0), s.id(1)),
            (Some(13), Some(11)),
            "10's slot freed and reused, 11 kept"
        );
        assert_eq!(
            s.generation(1),
            kept,
            "a device that stayed keeps its generation"
        );
        assert_eq!(s.id(2), None);
    }

    #[test]
    fn a_full_table_ignores_the_extra_device_until_a_slot_frees() {
        let mut s = HostSlots::<u8, 2>::new();
        s.on_attached(10);
        s.on_attached(11);
        s.on_attached(12);
        assert_eq!((s.id(0), s.id(1)), (Some(10), Some(11)));
        s.on_detached(10);
        s.reconcile(&[11, 12]);
        assert_eq!((s.id(0), s.id(1)), (Some(12), Some(11)));
    }

    #[test]
    fn generations_are_never_zero_and_never_repeat_for_a_live_slot() {
        let mut s = HostSlots::<u8, 2>::new();
        s.last = u32::MAX - 1;
        s.on_attached(10);
        assert_eq!(s.generation(0), u32::MAX);
        s.on_attached(11);
        assert_eq!(s.generation(1), 1, "the wrap skips 0");
        s.on_detached(10);
        s.on_attached(12);
        assert_eq!(s.generation(0), 2);
    }

    #[test]
    fn a_slot_out_of_range_holds_nothing() {
        let s = HostSlots::<u8, 2>::new();
        assert_eq!((s.id(7), s.generation(7), s.id_of(7, 0)), (None, 0, None));
    }
}
