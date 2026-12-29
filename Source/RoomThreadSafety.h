// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Portable Clang Thread Safety Analysis macros and zero-overhead capability
// wrappers around std::mutex.
//
// Why thin wrappers instead of raw std::mutex?
// - libc++ disables std::mutex capability annotations unless
//   -D_LIBCPP_ENABLE_THREAD_SAFETY_ANNOTATIONS is defined.
// - libstdc++ (Linux CI) does not annotate std::mutex at all.
// Wrapping std::mutex in roomts::Mutex / roomts::LockGuard / roomts::UniqueLock
// makes -Wthread-safety and -Wthread-safety-negative genuinely enforce lock
// discipline on both macOS and Linux with zero runtime overhead.

#include <mutex>

#if defined(__clang__) && !defined(SWIG)
#define ROOM_THREAD_ANNOTATION_ATTRIBUTE__(x) __attribute__((x))
#else
#define ROOM_THREAD_ANNOTATION_ATTRIBUTE__(x)
#endif

#define ROOM_CAPABILITY(x) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(capability(x))
#define ROOM_SCOPED_CAPABILITY ROOM_THREAD_ANNOTATION_ATTRIBUTE__(scoped_lockable)
#define ROOM_GUARDED_BY(x) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(guarded_by(x))
#define ROOM_PT_GUARDED_BY(x) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(pt_guarded_by(x))
#define ROOM_REQUIRES(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(requires_capability(__VA_ARGS__))
#define ROOM_REQUIRES_SHARED(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(requires_shared_capability(__VA_ARGS__))
#define ROOM_ACQUIRE(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(acquire_capability(__VA_ARGS__))
#define ROOM_ACQUIRE_SHARED(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(acquire_shared_capability(__VA_ARGS__))
#define ROOM_RELEASE(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(release_capability(__VA_ARGS__))
#define ROOM_RELEASE_SHARED(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(release_shared_capability(__VA_ARGS__))
#define ROOM_TRY_ACQUIRE(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(try_acquire_capability(__VA_ARGS__))
#define ROOM_EXCLUDES(...) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(locks_excluded(__VA_ARGS__))
#define ROOM_ASSERT_CAPABILITY(x) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(assert_capability(x))
#define ROOM_RETURN_CAPABILITY(x) ROOM_THREAD_ANNOTATION_ATTRIBUTE__(lock_returned(x))
#define ROOM_NO_THREAD_SAFETY_ANALYSIS ROOM_THREAD_ANNOTATION_ATTRIBUTE__(no_thread_safety_analysis)

namespace roomts
{

class ROOM_CAPABILITY("mutex") Mutex
{
public:
    Mutex() = default;
    ~Mutex() = default;

    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;
    Mutex(Mutex&&) = delete;
    Mutex& operator=(Mutex&&) = delete;

    void lock() ROOM_ACQUIRE() { mutex_.lock(); }
    bool try_lock() ROOM_TRY_ACQUIRE(true) { return mutex_.try_lock(); }
    void unlock() ROOM_RELEASE() { mutex_.unlock(); }

    // Enables negative capability syntax (!m) for -Wthread-safety-negative.
    const Mutex& operator!() const noexcept { return *this; }

    std::mutex& native() noexcept { return mutex_; }

private:
    std::mutex mutex_;
};

class ROOM_SCOPED_CAPABILITY LockGuard
{
public:
    explicit LockGuard(Mutex& m) ROOM_ACQUIRE(m) : mutex_(m) { mutex_.lock(); }
    ~LockGuard() ROOM_RELEASE() { mutex_.unlock(); }

    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;
    LockGuard(LockGuard&&) = delete;
    LockGuard& operator=(LockGuard&&) = delete;

private:
    Mutex& mutex_;
};

class ROOM_SCOPED_CAPABILITY UniqueLock
{
public:
    explicit UniqueLock(Mutex& m) ROOM_ACQUIRE(m) : mutex_(&m), owns_(true) { mutex_->lock(); }
    UniqueLock(Mutex& m, std::defer_lock_t) noexcept : mutex_(&m), owns_(false) {}
    UniqueLock(Mutex& m, std::try_to_lock_t) ROOM_TRY_ACQUIRE(true, m) : mutex_(&m), owns_(mutex_->try_lock()) {}
    ~UniqueLock() ROOM_RELEASE()
    {
        if (owns_ && mutex_ != nullptr)
            mutex_->unlock();
    }

    UniqueLock(const UniqueLock&) = delete;
    UniqueLock& operator=(const UniqueLock&) = delete;
    UniqueLock(UniqueLock&&) = delete;
    UniqueLock& operator=(UniqueLock&&) = delete;

    void lock() ROOM_ACQUIRE()
    {
        mutex_->lock();
        owns_ = true;
    }

    bool try_lock() ROOM_TRY_ACQUIRE(true)
    {
        owns_ = mutex_->try_lock();
        return owns_;
    }

    void unlock() ROOM_RELEASE()
    {
        owns_ = false;
        mutex_->unlock();
    }

    bool owns_lock() const noexcept { return owns_; }
    explicit operator bool() const noexcept { return owns_; }

private:
    Mutex* mutex_ = nullptr;
    bool owns_ = false;
};

} // namespace roomts
