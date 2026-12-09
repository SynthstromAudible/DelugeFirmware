//! A fixed-capacity vector, for a codec's bounded output without allocation.

/// Up to `N` values, held inline.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct FixedVec<T: Copy + Default, const N: usize> {
    items: [T; N],
    len: usize,
}

impl<T: Copy + Default, const N: usize> FixedVec<T, N> {
    /// An empty vector.
    #[must_use]
    pub fn new() -> Self {
        Self {
            items: [T::default(); N],
            len: 0,
        }
    }

    /// Appends `value`. A codec sizes `N` for its worst case, so a full vector is a bug: it panics in a debug build
    /// and drops the value in a release one.
    pub fn push(&mut self, value: T) {
        debug_assert!(self.len < N, "FixedVec of {N} is full");
        if let Some(slot) = self.items.get_mut(self.len) {
            *slot = value;
            self.len += 1;
        }
    }

    /// The values pushed, in order.
    #[must_use]
    pub fn as_slice(&self) -> &[T] {
        &self.items[..self.len]
    }

    /// How many values it holds.
    #[must_use]
    pub const fn len(&self) -> usize {
        self.len
    }

    /// Whether it holds none.
    #[must_use]
    pub const fn is_empty(&self) -> bool {
        self.len == 0
    }
}

impl<T: Copy + Default, const N: usize> Default for FixedVec<T, N> {
    fn default() -> Self {
        Self::new()
    }
}

impl<T: Copy + Default, const N: usize> IntoIterator for FixedVec<T, N> {
    type Item = T;
    type IntoIter = core::iter::Take<core::array::IntoIter<T, N>>;

    fn into_iter(self) -> Self::IntoIter {
        self.items.into_iter().take(self.len)
    }
}

impl<'a, T: Copy + Default, const N: usize> IntoIterator for &'a FixedVec<T, N> {
    type Item = &'a T;
    type IntoIter = core::slice::Iter<'a, T>;

    fn into_iter(self) -> Self::IntoIter {
        self.as_slice().iter()
    }
}

#[cfg(test)]
mod tests {
    use super::FixedVec;

    #[test]
    fn holds_what_was_pushed_in_order() {
        let mut v = FixedVec::<u8, 3>::new();
        assert!(v.is_empty());
        v.push(7);
        v.push(9);
        assert_eq!(v.as_slice(), &[7, 9]);
        assert_eq!(v.len(), 2);
        assert_eq!(v.into_iter().collect::<std::vec::Vec<_>>(), std::vec![7, 9]);
    }
}
