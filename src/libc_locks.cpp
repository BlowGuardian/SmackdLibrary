// src/libc_locks.cpp
// C++17 / Allocator and stdio thread-safety wrappers / OpenOrbis musl / PS4 target
#ifdef __ORBIS__

#include <atomic>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace {
class RecursiveLock {
public:
    void lock() {
        const uintptr_t self = reinterpret_cast<uintptr_t>(pthread_self());
        if (owner_.load(std::memory_order_acquire) == self) {
            ++depth_;
            return;
        }
        pthread_mutex_lock(&mutex_);
        owner_.store(self, std::memory_order_release);
        depth_ = 1;
    }

    void unlock() {
        if (--depth_ > 0) {
            return;
        }
        owner_.store(0, std::memory_order_release);
        pthread_mutex_unlock(&mutex_);
    }

private:
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;
    std::atomic<uintptr_t> owner_{0};
    int depth_ = 0;
};

struct LockGuard {
    explicit LockGuard(RecursiveLock& l) : lock(l) { lock.lock(); }
    ~LockGuard() { lock.unlock(); }
    RecursiveLock& lock;
};

RecursiveLock g_heapLock;
RecursiveLock g_fileLock;
RecursiveLock g_atexitLock;
} // namespace

extern "C" {
void* __real_malloc(size_t);
void __real_free(void*);
void* __real_calloc(size_t, size_t);
void* __real_realloc(void*, size_t);
int __real_posix_memalign(void**, size_t, size_t);
void* __real_memalign(size_t, size_t);
FILE* __real_fopen(const char*, const char*);
FILE* __real_fdopen(int, const char*);
int __real_fclose(FILE*);
int __real_fflush(FILE*);
int __real___cxa_atexit(void (*)(void*), void*, void*);

void* __wrap_malloc(size_t sz) {
    LockGuard g(g_heapLock);
    return __real_malloc(sz);
}

void __wrap_free(void* p) {
    LockGuard g(g_heapLock);
    __real_free(p);
}

void* __wrap_calloc(size_t n, size_t sz) {
    LockGuard g(g_heapLock);
    return __real_calloc(n, sz);
}

void* __wrap_realloc(void* p, size_t sz) {
    LockGuard g(g_heapLock);
    return __real_realloc(p, sz);
}

int __wrap_posix_memalign(void** out, size_t align, size_t sz) {
    LockGuard g(g_heapLock);
    return __real_posix_memalign(out, align, sz);
}

void* __wrap_memalign(size_t align, size_t sz) {
    LockGuard g(g_heapLock);
    return __real_memalign(align, sz);
}

FILE* __wrap_fopen(const char* path, const char* mode) {
    LockGuard g(g_fileLock);
    return __real_fopen(path, mode);
}

FILE* __wrap_fdopen(int fd, const char* mode) {
    LockGuard g(g_fileLock);
    return __real_fdopen(fd, mode);
}

int __wrap_fclose(FILE* f) {
    LockGuard g(g_fileLock);
    return __real_fclose(f);
}

int __wrap_fflush(FILE* f) {
    LockGuard g(g_fileLock);
    return __real_fflush(f);
}

int __wrap___cxa_atexit(void (*fn)(void*), void* arg, void* dso) {
    LockGuard g(g_atexitLock);
    return __real___cxa_atexit(fn, arg, dso);
}
} // extern "C"

#endif // __ORBIS__
