// SPDX-License-Identifier: AGPL-3.0-only
#define PUT_GUIDS_HERE
#include "Kernel.h"
#include <wdmsec.h>

void __cdecl operator delete(void* ptr, size_t) noexcept {
    if (ptr) ExFreePoolWithTag(ptr, kotoa::wdk::tag);
}

namespace kotoa::wdk {
Endpoint endpoints[count]{};
namespace {
constexpr ULONG bridgeType = 0x8230;
const GUID bridgeClass = {0x848f55ab, 0x70c3, 0x4af8, {0xb2, 0x93, 0x4d, 0x47, 0x92, 0x8d, 0xba, 0x3c}};
UNICODE_STRING link = RTL_CONSTANT_STRING(L"\\DosDevices\\Global\\KotoaAudioBridge");
PDEVICE_OBJECT bridge = nullptr;
PDRIVER_DISPATCH original[IRP_MJ_MAXIMUM_FUNCTION + 1]{};
PDRIVER_UNLOAD portUnload = nullptr;
volatile LONG present = 0;
struct Extension {
    EX_RUNDOWN_REF outstanding;
};

void disconnectAll() {
    for (auto& ep : endpoints) {
        Lock lock(ep.guard);
        ep.channel.disconnect();
    }
}
void removeBridge() {
    auto* device = bridge;
    if (!device) return;
    bridge = nullptr;
    IoDeleteSymbolicLink(&link);
    ExWaitForRundownProtectionRelease(&static_cast<Extension*>(device->DeviceExtension)->outstanding);
    disconnectAll();
    IoDeleteDevice(device);
}
NTSTATUS createBridge(PDRIVER_OBJECT driver) {
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\KotoaAudioBridge");
    UNICODE_STRING acl = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)");
    PDEVICE_OBJECT control = nullptr;
    NTSTATUS status = IoCreateDeviceSecure(driver, sizeof(Extension), &name, bridgeType,
                                           FILE_DEVICE_SECURE_OPEN, TRUE, &acl, &bridgeClass, &control);
    if (!NT_SUCCESS(status)) return status;
    ExInitializeRundownProtection(&static_cast<Extension*>(control->DeviceExtension)->outstanding);
    status = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(control);
        return status;
    }
    bridge = control;
    control->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
NTSTATUS exchange(PIRP irp, PIO_STACK_LOCATION stack) {
    const auto& ctl = stack->Parameters.DeviceIoControl;
    if (ctl.IoControlCode != transport::exchange) return STATUS_INVALID_DEVICE_REQUEST;
    if (ctl.InputBufferLength != sizeof(transport::Packet) ||
        ctl.OutputBufferLength != sizeof(transport::Packet) || !irp->AssociatedIrp.SystemBuffer)
        return STATUS_INFO_LENGTH_MISMATCH;
    auto& packet = *static_cast<transport::Packet*>(irp->AssociatedIrp.SystemBuffer);
    if (packet.protocol != transport::version || (packet.enabled & ~255u)) return STATUS_INVALID_PARAMETER;
    packet.running = packet.drops = 0;
    const auto now = KeQueryInterruptTime();
    for (unsigned i = 0; i < count; ++i) {
        Lock lock(endpoints[i].guard);
        endpoints[i].channel.transfer(packet, i, now);
    }
    irp->IoStatus.Information = sizeof(packet);
    return STATUS_SUCCESS;
}

NTSTATUS dispatch(PDEVICE_OBJECT device, PIRP irp) {
    auto* stack = IoGetCurrentIrpStackLocation(irp);
    const auto major = stack->MajorFunction;
    if (device->DeviceType != bridgeType) {
        if (major == IRP_MJ_PNP) {
            const auto action = stack->MinorFunction;
            if (action == IRP_MN_STOP_DEVICE || action == IRP_MN_SURPRISE_REMOVAL ||
                action == IRP_MN_REMOVE_DEVICE)
                removeBridge();
            if (action == IRP_MN_REMOVE_DEVICE) InterlockedExchange(&present, 0);
        }
        return original[major](device, irp);
    }
    irp->IoStatus.Information = 0;
    auto& guard = static_cast<Extension*>(device->DeviceExtension)->outstanding;
    NTSTATUS status = STATUS_DEVICE_REMOVED;
    if (major == IRP_MJ_CLOSE)
        status = STATUS_SUCCESS;
    else if (ExAcquireRundownProtection(&guard)) {
        switch (major) {
        case IRP_MJ_CREATE:
            status = stack->FileObject->FileName.Length ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
            if (NT_SUCCESS(status)) disconnectAll();
            break;
        case IRP_MJ_CLEANUP:
            disconnectAll();
            status = STATUS_SUCCESS;
            break;
        case IRP_MJ_DEVICE_CONTROL:
            status = exchange(irp, stack);
            break;
        default:
            status = STATUS_INVALID_DEVICE_REQUEST;
            break;
        }
        ExReleaseRundownProtection(&guard);
    }
    irp->IoStatus.Status = status;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

NTSTATUS start(PDEVICE_OBJECT device, PIRP irp, PRESOURCELIST resources) {
    for (unsigned i = 0; i < count; ++i) {
        const auto status = registerPair(device, irp, resources, i);
        if (!NT_SUCCESS(status)) return status;
    }
    return createBridge(device->DriverObject);
}
NTSTATUS addDevice(PDRIVER_OBJECT driver, PDEVICE_OBJECT physical) {
    if (InterlockedCompareExchange(&present, 1, 0)) return STATUS_DEVICE_BUSY;
    const auto status = PcAddAdapterDevice(driver, physical, start, count * 2, 0);
    if (!NT_SUCCESS(status)) InterlockedExchange(&present, 0);
    return status;
}
void unload(PDRIVER_OBJECT driver) {
    removeBridge();
    if (portUnload) portUnload(driver);
}
} // namespace
} // namespace kotoa::wdk

extern "C" DRIVER_INITIALIZE DriverEntry;
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry) {
    using namespace kotoa::wdk;
    for (auto& ep : endpoints) KeInitializeSpinLock(&ep.guard);
    const auto status = PcInitializeAdapterDriver(driver, registry, addDevice);
    if (!NT_SUCCESS(status)) return status;
    portUnload = driver->DriverUnload;
    driver->DriverUnload = unload;
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        original[i] = driver->MajorFunction[i];
        driver->MajorFunction[i] = dispatch;
    }
    return STATUS_SUCCESS;
}
