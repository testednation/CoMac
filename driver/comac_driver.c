/*
 * CoMac Ring-0 Windows Kernel Driver (comac.sys)
 * Pure C11 WDM driver supporting both Windows x64 and Windows x86 (32-bit).
 *
 * Security & Lifetime hardening (v0.2.0):
 *   - Admin/SYSTEM-only device ACL via IoCreateDeviceSecure (SDDL_DEVOBJ_SYS_ALL_ADM_ALL)
 *   - Per-FILE_OBJECT VM ownership with automatic IRP_MJ_CLEANUP teardown
 *   - Handles all ABI v0.2 IOCTLs including MAP_PASSAGE and SUBMIT_EVENT
 */

#include <ntddk.h>
#include <wdmsec.h>
#include "comac_monitor.h"

/* {8D6B2A4E-7C91-4E5B-9E20-3F7A1C5D2B11} */
static const GUID GUID_DEVCLASS_COMAC = {
    0x8d6b2a4e, 0x7c91, 0x4e5b, { 0x9e, 0x20, 0x3f, 0x7a, 0x1c, 0x5d, 0x2b, 0x11 }
};

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD     ComacDriverUnload;
_Dispatch_type_(IRP_MJ_CREATE)
_Dispatch_type_(IRP_MJ_CLOSE)
DRIVER_DISPATCH   ComacDispatchCreateClose;
_Dispatch_type_(IRP_MJ_CLEANUP)
DRIVER_DISPATCH   ComacDispatchCleanup;
_Dispatch_type_(IRP_MJ_DEVICE_CONTROL)
DRIVER_DISPATCH   ComacDispatchIoctl;

static NTSTATUS cm_err_to_ntstatus(cm_i32 err) {
    switch (err) {
        case CM_OK:           return STATUS_SUCCESS;
        case CM_ERR_NOMEM:    return STATUS_INSUFFICIENT_RESOURCES;
        case CM_ERR_NOENT:    return STATUS_NOT_FOUND;
        case CM_ERR_BUSY:     return STATUS_DEVICE_BUSY;
        case CM_ERR_PERM:     return STATUS_ACCESS_DENIED;
        case CM_ERR_OVERFLOW: return STATUS_BUFFER_OVERFLOW;
        case CM_ERR_NOSYS:    return STATUS_NOT_IMPLEMENTED;
        default:              return STATUS_INVALID_PARAMETER;
    }
}

NTSTATUS ComacDispatchCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS ComacDispatchCleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    if (stack && stack->FileObject) {
        comac_monitor_cleanup_file(stack->FileObject);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS ComacDispatchIoctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->AssociatedIrp.SystemBuffer;
    PFILE_OBJECT file_obj = stack->FileObject;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info_bytes = 0;

    switch (code) {
        case IOCTL_COMAC_GET_INFO:
            if (out_len < sizeof(comac_driver_info_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                comac_monitor_get_info((comac_driver_info_t *)buf);
                info_bytes = sizeof(comac_driver_info_t);
                status = STATUS_SUCCESS;
            }
            break;

        case IOCTL_COMAC_CREATE_VM:
            if (in_len < sizeof(comac_create_vm_req_t) || out_len < sizeof(comac_create_vm_req_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_create_vm(file_obj, (comac_create_vm_req_t *)buf));
                if (NT_SUCCESS(status)) {
                    info_bytes = sizeof(comac_create_vm_req_t);
                }
            }
            break;

        case IOCTL_COMAC_DESTROY_VM:
            if (in_len < sizeof(cm_u32) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_destroy_vm(file_obj, *(const cm_u32 *)buf));
            }
            break;

        case IOCTL_COMAC_LOAD_KERNEL:
            if (in_len < sizeof(comac_load_kernel_req_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_load_kernel(file_obj, (const comac_load_kernel_req_t *)buf));
            }
            break;

        case IOCTL_COMAC_RUN_SLICE:
            if (in_len < sizeof(comac_run_slice_req_t) || out_len < sizeof(comac_run_slice_req_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_run_slice(file_obj, (comac_run_slice_req_t *)buf));
                if (NT_SUCCESS(status)) {
                    info_bytes = sizeof(comac_run_slice_req_t);
                }
            }
            break;

        case IOCTL_COMAC_MAP_PASSAGE:
            if (in_len < sizeof(comac_map_passage_req_t) || out_len < sizeof(comac_map_passage_req_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_map_passage(file_obj, (comac_map_passage_req_t *)buf));
                if (NT_SUCCESS(status)) {
                    info_bytes = sizeof(comac_map_passage_req_t);
                }
            }
            break;

        case IOCTL_COMAC_SUBMIT_EVENT:
            if (in_len < sizeof(comac_submit_event_req_t) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                status = cm_err_to_ntstatus(comac_monitor_submit_event(file_obj, (const comac_submit_event_req_t *)buf));
            }
            break;

        default:
            status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info_bytes;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

VOID ComacDriverUnload(PDRIVER_OBJECT DriverObject) {
    UNICODE_STRING symlink;
    comac_monitor_shutdown();
    RtlInitUnicodeString(&symlink, COMAC_SYMLINK_NAME_NT);
    IoDeleteSymbolicLink(&symlink);
    if (DriverObject->DeviceObject) {
        IoDeleteDevice(DriverObject->DeviceObject);
    }
    KdPrint(("CoMac: Ring-0 cooperative monitor unloaded.\n"));
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNREFERENCED_PARAMETER(RegistryPath);
    UNICODE_STRING dev_name;
    UNICODE_STRING symlink;
    PDEVICE_OBJECT dev_obj = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&dev_name, COMAC_DEVICE_NAME_NT);
    RtlInitUnicodeString(&symlink, COMAC_SYMLINK_NAME_NT);

    /* Restrict Ring-0 monitor access strictly to SYSTEM and local Administrators */
    status = IoCreateDeviceSecure(DriverObject, 0, &dev_name, FILE_DEVICE_UNKNOWN,
                                  FILE_DEVICE_SECURE_OPEN, FALSE,
                                  &SDDL_DEVOBJ_SYS_ALL_ADM_ALL,
                                  &GUID_DEVCLASS_COMAC, &dev_obj);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = IoCreateSymbolicLink(&symlink, &dev_name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(dev_obj);
        return status;
    }

    comac_monitor_init();

    DriverObject->DriverUnload = ComacDriverUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ComacDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ComacDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = ComacDispatchCleanup;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ComacDispatchIoctl;

    KdPrint(("CoMac: Ring-0 cooperative monitor initialized (ABI 0x%08X).\n", COMAC_ABI_VERSION));
    return STATUS_SUCCESS;
}
