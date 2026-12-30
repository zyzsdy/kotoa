// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Include in exactly one translation unit per test executable.
#include <algorithm>
#include <cstdlib>
#include <new>
#if defined(_MSC_VER)
#include <malloc.h>
#endif

// These counters are linked only into this test. They cover C++ heap traffic
// in the Kotoa render path. Third-party plug-ins require separate profiling.
namespace {
thread_local bool inside = false;
thread_local int allocs = 0, frees = 0;
} // namespace
void* operator new(std::size_t size) {
    if (inside) ++allocs;
    if (auto* p = std::malloc(std::max<std::size_t>(size, 1))) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    if (inside && p) ++frees;
    std::free(p);
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void* p) noexcept {
    ::operator delete(p);
}
void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    ::operator delete(p);
}
void* operator new(std::size_t size, std::align_val_t alignment) {
    if (inside) ++allocs;
    auto align = static_cast<std::size_t>(alignment);
#if defined(_MSC_VER)
    void* p = _aligned_malloc(std::max<std::size_t>(size, 1), align);
#else
    void* p = std::aligned_alloc(align, ((std::max<std::size_t>(size, 1) + align - 1) / align) * align);
#endif
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p, std::align_val_t) noexcept {
    if (inside && p) ++frees;
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}
void operator delete[](void* p, std::align_val_t alignment) noexcept {
    ::operator delete(p, alignment);
}
void operator delete(void* p, std::size_t, std::align_val_t alignment) noexcept {
    ::operator delete(p, alignment);
}
void operator delete[](void* p, std::size_t, std::align_val_t alignment) noexcept {
    ::operator delete(p, alignment);
}
