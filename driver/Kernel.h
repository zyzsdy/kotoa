// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <ntddk.h>
#include <portcls.h>
#include "Channel.h"

inline void* __cdecl operator new(size_t, void* ptr) noexcept {
    return ptr;
}
inline void __cdecl operator delete(void*, void*) noexcept {}

namespace kotoa::wdk {
constexpr ULONG tag = 'atoK';
constexpr unsigned count = transport::ports * 2;
struct Endpoint {
    KSPIN_LOCK guard;
    transport::Channel channel;
    volatile LONG inUse;
};
extern Endpoint endpoints[count];

struct Lock {
    KSPIN_LOCK* spin;
    KIRQL previous;
    explicit Lock(KSPIN_LOCK& value) : spin(&value) { KeAcquireSpinLock(spin, &previous); }
    ~Lock() { KeReleaseSpinLock(spin, previous); }
    Lock(const Lock&) = delete;
};

inline bool equal(REFGUID a, REFGUID b) {
    return RtlCompareMemory(&a, &b, sizeof(GUID)) == sizeof(GUID);
}
template <class T, class... Args> T* allocate(Args... args) {
    auto* storage = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(T), tag);
    if (!storage) return nullptr;
    return new (storage) T(args...);
}
template <class T> void destroy(T* object) {
    object->~T();
    ExFreePoolWithTag(object, tag);
}
bool accepts(PKSDATAFORMAT data);
NTSTATUS openStream(unsigned index, PMINIPORTWAVERTSTREAM* result, PPORTWAVERTSTREAM port,
                    PDEVICE_OBJECT device);
NTSTATUS registerPair(PDEVICE_OBJECT device, PIRP irp, PRESOURCELIST resources, unsigned index);
} // namespace kotoa::wdk
