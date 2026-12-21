#ifndef T5C_RUST_RESOURCE_CACHE_H
#define T5C_RUST_RESOURCE_CACHE_H
#include <stddef.h>
#include <stdint.h>

struct T5cCacheStats {
    uint64_t acquisitions, cancellations, releases, publications, evictions, references, resident;
};
static_assert(sizeof(T5cCacheStats) == 56, "cache statistics ABI");

extern "C" {
    void* __cdecl t5c_cache_create(size_t count);
    int __cdecl t5c_cache_acquire(const void* cache, size_t ordinal, void** current);
    int __cdecl t5c_cache_publish(const void* cache, size_t ordinal, void* object);
    void __cdecl t5c_cache_cancel(const void* cache, size_t ordinal);
    int __cdecl t5c_cache_release(const void* cache, size_t ordinal);
    void* __cdecl t5c_cache_take(const void* cache, size_t ordinal, int force);
    int __cdecl t5c_cache_stats(const void* cache, T5cCacheStats* out);
    void __cdecl t5c_cache_free(void* cache);
}

// Before Reset/destruction, the database must drain every foreign object
// using Take(..., true), while no consumers can still access them.
class T5cResourceCache {
    void* handle_;
    T5cResourceCache(const T5cResourceCache&) = delete;
    T5cResourceCache& operator=(const T5cResourceCache&) = delete;
public:
    explicit T5cResourceCache(size_t count = 0) : handle_(count ? t5c_cache_create(count) : NULL) {}
    ~T5cResourceCache() { t5c_cache_free(handle_); }
    bool Valid() const { return handle_ != NULL; }
    void Swap(T5cResourceCache& other) { void* tmp = handle_; handle_ = other.handle_; other.handle_ = tmp; }
    void Reset() { t5c_cache_free(handle_); handle_ = NULL; }
    bool Acquire(size_t ordinal, void*& current) const { return t5c_cache_acquire(handle_, ordinal, &current) != 0; }
    bool Publish(size_t ordinal, void* object) const { return t5c_cache_publish(handle_, ordinal, object) != 0; }
    void Cancel(size_t ordinal) const { t5c_cache_cancel(handle_, ordinal); }
    bool Release(size_t ordinal) const { return t5c_cache_release(handle_, ordinal) != 0; }
    void* Take(size_t ordinal, bool force = false) const { return t5c_cache_take(handle_, ordinal, force ? 1 : 0); }
    bool Stats(T5cCacheStats& out) const { return t5c_cache_stats(handle_, &out) != 0; }
};

#endif
