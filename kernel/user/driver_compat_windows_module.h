#ifndef OS_USER_DRIVER_COMPAT_WINDOWS_MODULE_H
#define OS_USER_DRIVER_COMPAT_WINDOWS_MODULE_H

#include <stdint.h>

#include "driver_compat_windows_pe.h"
#include "driver_compat_windows_shims.h"
#include "driver_compat_code_cache.h"

typedef enum {
    DRIVER_COMPAT_WINDOWS_MODULE_EMPTY = 0,
    DRIVER_COMPAT_WINDOWS_MODULE_LOADED,
    DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE,
    DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_ADD_DEVICE_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_START_DEVICE_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_REMOVE_DEVICE_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_TIMER_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_CONTROL_RUNNING,
    DRIVER_COMPAT_WINDOWS_MODULE_STOPPED,
    DRIVER_COMPAT_WINDOWS_MODULE_FAILED,
    DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING,
} driver_compat_windows_module_state_t;

typedef enum {
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR = -1,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED = 0,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_ACTIVE = 1,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED = 2,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED = 3,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE = 4,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_ADD_DEVICE_COMPLETE = 5,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_START_DEVICE_COMPLETE = 6,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_REMOVE_DEVICE_COMPLETE = 7,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_FIND_ADAPTER_COMPLETE = 8,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INITIALIZE_COMPLETE = 9,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INTERRUPT_COMPLETE = 10,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_START_IO_COMPLETE = 11,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_DPC_COMPLETE = 12,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_PASSIVE_INITIALIZE_COMPLETE = 13,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_TIMER_COMPLETE = 14,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_CONTROL_COMPLETE = 15,
    DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE = 16,
} driver_compat_windows_module_step_result_t;

typedef struct {
    uint32_t struct_size;
    uint32_t major_function;
    int32_t dispatch_status;
    int32_t io_status;
    uint64_t information;
    uint64_t system_buffer;
} driver_compat_windows_request_result_t;

#define DRIVER_COMPAT_WINDOWS_MODULE_INIT {0}

/* One serialized compatibility guest and its immutable ABI profile. The
 * backing instance and its caller-owned storage must remain alive until the
 * module is stopped, destroyed, or explicitly aborted. */
typedef struct {
    driver_compat_windows_shim_binding_t binding;
    driver_compat_x64_instance_t *instance;
    driver_compat_windows_entry_context_t entry_context;
    driver_compat_windows_driver_entry_result_t entry_result;
    driver_compat_windows_io_context_t io_context;
    uint32_t entry_rva;
    uint32_t state;
    int32_t entry_status;
    int32_t dispatch_status;
    int32_t add_device_status;
    int32_t start_device_status;
    int32_t remove_device_status;
    uint32_t dispatch_result_ready;
    uint32_t add_device_result_ready;
    uint32_t start_device_result_ready;
    uint32_t remove_device_result_ready;
    uint32_t storport_find_adapter_status;
    uint32_t storport_find_adapter_result_ready;
    uint64_t storport_find_adapter_again_address;
    /* Validated HwMSInterruptRoutine from the returned configuration. */
    uint64_t storport_message_interrupt;
    uint32_t storport_initialize_status;
    uint32_t storport_initialize_result_ready;
    uint32_t storport_initialize_irql;
    uint32_t storport_passive_initialize_status;
    uint32_t storport_passive_initialize_result_ready;
    uint32_t storport_timer_index;
    uint32_t storport_interrupt_status;
    uint32_t storport_interrupt_result_ready;
    uint32_t storport_interrupt_irql;
    uint32_t storport_control_status;
    uint32_t storport_control_result_ready;
    uint32_t storport_filter_active;
    uint32_t storport_start_io_status;
    uint32_t storport_start_io_result_ready;
    uint32_t storport_start_io_irql;
    /* Per-SRB callback trace; UINT32_MAX means the callback was not run. */
    uint32_t storport_build_io_return;
    uint32_t storport_hw_start_io_return;
    uint32_t storport_hw_start_io_invoked;
    uint8_t windows_se_exports_installed;
    __attribute__((aligned(8))) uint8_t
        windows_se_exports_data[DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE];
} driver_compat_windows_module_t;

/* module and instance must use their *_INIT macros. Load one AMD64 Native PE
 * image into a private DBT guest; imports use the built-in profile allowlist. */
int driver_compat_windows_module_load(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size);

/* Start DriverEntry with guest-owned DRIVER_OBJECT and registry path data. */
int driver_compat_windows_module_start(
    driver_compat_windows_module_t *module,
    const uint16_t *service_name, uint32_t service_name_chars,
    uint64_t fuel);

/* Execute at most one guest DBT block or one allowlisted hostcall. */
driver_compat_windows_module_step_result_t
driver_compat_windows_module_step(driver_compat_windows_module_t *module);

/* Opt-in x86-64-host native block path. Unsupported blocks use the checked
 * interpreter; broker and mapping addresses are owned by the runner. */
driver_compat_windows_module_step_result_t
driver_compat_windows_module_step_native(
    driver_compat_windows_module_t *module,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address);

/* Run the verified DriverExtension.AddDevice callback for one synthetic PDO. */
int driver_compat_windows_module_add_device(
    driver_compat_windows_module_t *module,
    uint64_t physical_device_object, uint64_t fuel);

/* Consume the AddDevice NTSTATUS after STEP_ADD_DEVICE_COMPLETE. */
int driver_compat_windows_module_take_add_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out);

/* Run one synchronous IRP_MN_START_DEVICE dispatch on the attached FDO. */
int driver_compat_windows_module_start_device(
    driver_compat_windows_module_t *module, uint64_t irp_address,
    uint64_t fuel);

/* Consume the PnP start NTSTATUS after STEP_START_DEVICE_COMPLETE. */
int driver_compat_windows_module_take_start_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out);

/* Run one synchronous IRP_MN_REMOVE_DEVICE dispatch on the attached FDO. */
int driver_compat_windows_module_remove_device(
    driver_compat_windows_module_t *module, uint64_t irp_address,
    uint64_t fuel);

/* Consume the PnP remove NTSTATUS after STEP_REMOVE_DEVICE_COMPLETE. */
int driver_compat_windows_module_take_remove_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out);

/* Start the registered six-argument Storport HwFindAdapter callback. The
 * caller prepares the guest DeviceExtension, PORT_CONFIGURATION_INFORMATION,
 * and writable Again byte; BusInformation is required to be NULL. */
int driver_compat_windows_module_storport_find_adapter(
    driver_compat_windows_module_t *module, uint64_t device_extension,
    uint64_t argument_string, uint64_t configuration_information,
    uint64_t again, uint64_t fuel);

/* Consume SP_RETURN_* after STEP_STORPORT_FIND_ADAPTER_COMPLETE. */
int driver_compat_windows_module_take_storport_find_adapter_result(
    driver_compat_windows_module_t *module, uint32_t *status_out);

/* Start HwInitialize at a synthetic device DIRQL. The caller must install and
 * service the adapter's IRQ route before using this entry point. */
int driver_compat_windows_module_storport_initialize(
    driver_compat_windows_module_t *module, uint8_t device_irql,
    uint64_t fuel);

/* Consume the BOOLEAN result after STEP_STORPORT_INITIALIZE_COMPLETE. */
int driver_compat_windows_module_take_storport_initialize_result(
    driver_compat_windows_module_t *module, uint8_t *initialized_out);

/* Run Storport's registered HwPassiveInitialize callback at PASSIVE_LEVEL. */
int driver_compat_windows_module_storport_passive_initialize(
    driver_compat_windows_module_t *module, uint64_t fuel);
int driver_compat_windows_module_take_storport_passive_initialize_result(
    driver_compat_windows_module_t *module, uint8_t *initialized_out);
int driver_compat_windows_module_storport_timer(
    driver_compat_windows_module_t *module, uint32_t timer_index,
    uint64_t fuel);

/* Start the registered interrupt callback for a bound message ID. */
int driver_compat_windows_module_storport_interrupt(
    driver_compat_windows_module_t *module, uint32_t message_id, uint8_t device_irql,
    uint64_t fuel);
/* Interrupt a passive initialization callback at a DBT block boundary. The
 * caller resumes the saved CPU frame after consuming the ISR result. */
int driver_compat_windows_module_storport_interrupt_passive(
    driver_compat_windows_module_t *module, uint32_t message_id, uint8_t device_irql,
    uint64_t fuel, driver_compat_x64_interrupt_frame_t *frame);

/* Consume BOOLEAN HwInterrupt result after STEP_STORPORT_INTERRUPT_COMPLETE. */
int driver_compat_windows_module_take_storport_interrupt_result(
    driver_compat_windows_module_t *module, uint8_t *handled_out);

/* Run the registered Storport HwUnitControl callback at PASSIVE_LEVEL with a
 * caller-owned, range-checked guest parameter buffer. */
int driver_compat_windows_module_storport_control(
    driver_compat_windows_module_t *module, uint8_t unit_control,
    uint32_t control_type, uint64_t parameters,
    uint32_t parameters_size, uint64_t fuel);
/* Invoke the opted-in pre-discovery resource filter with its persistent
 * device extension. The extension is unbound again when the callback ends. */
int driver_compat_windows_module_storport_filter_resources(
    driver_compat_windows_module_t *module, uint64_t device_extension,
    uint64_t parameters, uint32_t parameters_size, uint64_t fuel);
int driver_compat_windows_module_take_storport_control_result(
    driver_compat_windows_module_t *module, uint32_t *status_out);

/* Run one initialized CustomDpc callback at serialized DISPATCH_LEVEL. */
int driver_compat_windows_module_invoke_dpc(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_dpc_entry_t *dpc, uint64_t fuel);
/* Interrupt a quiescent passive initialization at a DBT boundary for one DPC. */
int driver_compat_windows_module_invoke_dpc_passive(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_dpc_entry_t *dpc, uint64_t fuel,
    driver_compat_x64_interrupt_frame_t *frame);
/* Run one queued work item callback at serialized PASSIVE_LEVEL from a
 * quiescent halted guest with RCX=arg1, RDX=arg2, R8=arg3 (arg flavor chosen
 * by runner per entry kind). */
int driver_compat_windows_module_invoke_work_item(
    driver_compat_windows_module_t *module, uint64_t routine,
    uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t fuel);

/* Start one serialized HwStartIo callback for a runner-owned x64
 * SCSI_REQUEST_BLOCK (Length 0x58, SRB_FUNCTION_EXECUTE_SCSI). A data request
 * supplies its guest DMA address, IOVA and transfer length; pass all zeros
 * for commands without a data buffer. */
int driver_compat_windows_module_storport_start_io(
    driver_compat_windows_module_t *module, uint64_t srb_address,
    uint64_t data_guest_address, uint64_t data_iova,
    uint32_t data_length, uint64_t fuel);

/* Consume the BOOLEAN callback result; TRUE leaves the SRB active until the
 * miniport reports RequestComplete. */
int driver_compat_windows_module_take_storport_start_io_result(
    driver_compat_windows_module_t *module, uint8_t *started_out);

/* Return 1 while the active SRB is pending; consume the exact pointer and
 * release the single-request slot when RequestComplete has been reported. */
int driver_compat_windows_module_take_storport_request_completion(
    driver_compat_windows_module_t *module, uint64_t *srb_address_out);

/* Permit DriverUnload only after the trusted runner masked/unbound the IRQ
 * and disabled PCI bus mastering for this initialized adapter. */
int driver_compat_windows_module_storport_mark_quiesced(
    driver_compat_windows_module_t *module);

/* Start one synchronous, single-stack create/cleanup/close, system-buffer
 * READ/WRITE, QUERY_INFORMATION, or buffered device-control dispatch. The
 * trusted I/O manager prepares the guest IRP and FILE_OBJECT; READ supplies an
 * output buffer and WRITE supplies an input buffer, both via
 * Irp->AssociatedIrp.SystemBuffer at offset zero. QUERY_INFORMATION accepts a
 * FileInformationClass and an output SystemBuffer. MDL/direct and
 * UserBuffer-only semantics, asynchronous completion, and non-buffered IOCTL
 * methods are rejected. */
int driver_compat_windows_module_dispatch(
    driver_compat_windows_module_t *module, uint32_t major_function,
    uint64_t device_object, uint64_t irp_address, uint64_t fuel);

/* Consume the result after STEP_REQUEST_COMPLETE. For buffered device
 * control, system_buffer remains guest-owned until the caller copies it out. */
int driver_compat_windows_module_take_request_result(
    driver_compat_windows_module_t *module,
    driver_compat_windows_request_result_t *result_out);

/* Run the verified DriverUnload callback, or stop immediately when absent. */
int driver_compat_windows_module_stop(
    driver_compat_windows_module_t *module, uint64_t fuel);

/* Destroy only a quiescent module. Active/running instances cannot be freed. */
int driver_compat_windows_module_destroy(
    driver_compat_windows_module_t *module);

/* Forcefully erase a module after the caller has descheduled it and serialized
 * against every in-flight guest step and hostcall. */
int driver_compat_windows_module_abort(
    driver_compat_windows_module_t *module);

#endif
