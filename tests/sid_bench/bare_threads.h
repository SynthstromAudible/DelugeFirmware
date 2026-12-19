#pragma once

/// @file
/// @brief For building reSIDfp bare metal (run.sh force-includes this into its sources only). The firmware's toolchain
/// can't start threads, and reSIDfp builds its filter tables on threads and guards a cache with a mutex. run.sh points
/// its threads at bare_thread, which runs its job at once, on construction; std::mutex (which this toolchain leaves
/// out) does nothing, there being only the one thread.

#include <mutex>
#include <utility>

namespace std {
class mutex {
public:
	void lock() {}
	void unlock() {}
	bool try_lock() { return true; }
};
} // namespace std

class bare_thread {
public:
	template <class F, class... Args>
	explicit bare_thread(F&& f, Args&&... args) {
		std::forward<F>(f)(std::forward<Args>(args)...);
	}
	void join() {}
};
