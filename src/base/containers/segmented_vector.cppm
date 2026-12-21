/// @file
/// @brief A growable vector whose elements never move: references taken before a grow stay valid after it.

export module deluge.base.containers.segmented_vector;
import std;

namespace deluge::base::containers {

/// @brief A segment size the index arithmetic can shift and mask by.
template <std::size_t N>
concept segment_size = std::has_single_bit(N);

} // namespace deluge::base::containers

export namespace deluge::base::containers {

/// @brief A sequence of @p T in fixed segments of @p SegmentSize elements: growing adds segments and never moves an
///        element. For state one thread grows while another holds references into it — the sample recorder's buffer
///        table (`SampleRecorder::bufferTable_`; docs/dev/known-concurrency-bugs.md, B2).
///
/// @par Contract
/// - **Elements never move.** A reference from `operator[]` stays valid until its element is removed.
/// - **One structural writer.** One thread calls `resize` and `reserve`; readers may hold references across a grow.
///   A shrink destroys the removed tail, which no reader may be using.
/// - **Growth beside readers needs `reserve`.** The segment index reallocates when it grows unless reserved: reserve
///   the final size from one thread before growing concurrently with readers.
///
/// @tparam Alloc The allocator template for segments and the index. `std::allocator` keeps the container free of the
///         device heaps; firmware passes its own (`deluge::memory::fast_allocator`) to choose the heap.
template <typename T, std::size_t SegmentSize = 256, template <typename> class Alloc = std::allocator>
requires std::default_initializable<T> && std::is_nothrow_destructible_v<T> && segment_size<SegmentSize>
class SegmentedVector {
	struct Segment {
		// User-provided, so value-initialisation leaves the storage uninitialised: resize creates each element.
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,modernize-use-equals-default): see above.
		constexpr Segment() noexcept {}
		alignas(T) std::array<std::byte, sizeof(T) * SegmentSize> storage;
	};

	using SegmentTraits = std::allocator_traits<Alloc<Segment>>;
	static constexpr std::size_t kMask = SegmentSize - 1;
	static constexpr int kShift = std::countr_zero(SegmentSize);

	/// @brief Frees a segment: owned by a unique_ptr until it joins the index, so a failed join frees it.
	struct SegmentDeleter {
		constexpr void operator()(Segment* segment) const noexcept {
			Alloc<Segment> alloc;
			SegmentTraits::destroy(alloc, segment);
			SegmentTraits::deallocate(alloc, segment, 1);
		}
	};
	using OwnedSegment = std::unique_ptr<Segment, SegmentDeleter>;

public:
	constexpr SegmentedVector() = default;
	SegmentedVector(const SegmentedVector&) = delete;
	SegmentedVector& operator=(const SegmentedVector&) = delete;

	constexpr SegmentedVector(SegmentedVector&& other) noexcept
	    : segments_{std::move(other.segments_)}, size_{std::exchange(other.size_, 0)} {}

	constexpr SegmentedVector& operator=(SegmentedVector&& other) noexcept {
		if (this != &other) {
			clear();
			segments_ = std::move(other.segments_);
			size_ = std::exchange(other.size_, 0);
		}
		return *this;
	}

	constexpr ~SegmentedVector() { clear(); }

	/// @return How many elements are live.
	[[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }

	/// @return Whether none is.
	[[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }

	/// @param i Below `size()`.
	/// @return Element @p i, which stays where it is however the container grows.
	[[nodiscard]] constexpr T& operator[](std::size_t i) { return *element(i); }

	/// @copydoc operator[](std::size_t)
	[[nodiscard]] constexpr const T& operator[](std::size_t i) const { return *element(i); }

	/// @brief Grow by default-constructing at the end, or shrink by destroying the last elements, to exactly @p n.
	/// @throws What the allocator or @p T's constructor throws; the elements already made stay, and nothing leaks.
	constexpr void resize(std::size_t n) {
		while (size_ > n) {
			pop_back();
		}
		while (size_ < n) {
			if ((size_ >> kShift) < segments_.size()) {
				construct_back();
				continue;
			}
			// A new segment stays owned here until its first element lives: a throw from either step frees it.
			OwnedSegment segment = allocate_segment();
			segments_.push_back(segment.get());
			try {
				construct_back();
			} catch (...) {
				segments_.pop_back();
				throw;
			}
			(void)segment.release();
		}
	}

	/// @brief Size the segment index for @p n elements, so growing to @p n never reallocates it. Allocates no
	///        segment and constructs nothing.
	constexpr void reserve(std::size_t n) { segments_.reserve((n + kMask) >> kShift); }

private:
	[[nodiscard]] static constexpr OwnedSegment allocate_segment() {
		Alloc<Segment> alloc;
		Segment* raw = SegmentTraits::allocate(alloc, 1);
		// construct begins the Segment's lifetime, which an allocator other than ::operator new does not do.
		SegmentTraits::construct(alloc, raw);
		return OwnedSegment{raw};
	}

	/// @return Slot @p i's storage, whether or not an element lives there.
	[[nodiscard]] constexpr std::byte* slot(std::size_t i) const {
		return segments_[i >> kShift]->storage.data() + ((i & kMask) * sizeof(T));
	}

	/// @brief Construct an element at the end, in a segment the index already holds.
	constexpr void construct_back() {
		// No element lives here yet: construct through the raw address, not a laundered one.
		std::construct_at(reinterpret_cast<T*>(slot(size_)));
		++size_;
	}

	/// @return The live element in slot @p i.
	[[nodiscard]] constexpr T* element(std::size_t i) const { return std::launder(reinterpret_cast<T*>(slot(i))); }

	constexpr void pop_back() noexcept {
		--size_;
		std::destroy_at(element(size_));
		if ((size_ & kMask) == 0) {
			SegmentDeleter{}(segments_.back());
			segments_.pop_back();
		}
	}

	constexpr void clear() noexcept {
		while (size_ > 0) {
			pop_back();
		}
		segments_.clear();
	}

	std::vector<Segment*, Alloc<Segment*>> segments_{};
	std::size_t size_ = 0;
};

} // namespace deluge::base::containers
