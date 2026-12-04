#include <stdint.h>

#if !defined(__x86_64__)
#error "ntoskrnl round-one executive bridge is x86-64 only"
#endif

#define NT_MS_ABI __attribute__((ms_abi))
#define STATUS_NOT_SUPPORTED ((int32_t)0xC00000BBu)

extern int32_t NT_MS_ABI DriverEntry(void *driver_object, void *registry_path);

/* The vendored executive imports these kernel services from ntoskrnl.sys.
 * This OS has no NT I/O manager, so bind them to explicit fail-closed stubs
 * instead of leaving COFF import-table references unresolved or pretending
 * the services exist. DriverEntry consequently cannot create a fake device. */
static int32_t NT_MS_ABI
ntoskrnl_round1_io_create_device(void *driver_object, uint32_t extension_size,
                                 void *device_name, uint32_t device_type,
                                 uint32_t characteristics, uint8_t exclusive,
                                 void **device_object_out) {
    (void)driver_object;
    (void)extension_size;
    (void)device_name;
    (void)device_type;
    (void)characteristics;
    (void)exclusive;
    if (device_object_out) *device_object_out = 0;
    return STATUS_NOT_SUPPORTED;
}

static void NT_MS_ABI
ntoskrnl_round1_io_complete_request(void *irp, uint8_t priority_boost) {
    (void)irp;
    (void)priority_boost;
    /* Completing a foreign IRP without the NT I/O manager is unsafe. */
    __asm__ volatile("ud2");
}

typedef int32_t (NT_MS_ABI *ntoskrnl_io_create_device_import_t)(
    void *, uint32_t, void *, uint32_t, uint32_t, uint8_t, void **);
typedef void (NT_MS_ABI *ntoskrnl_io_complete_request_import_t)(void *, uint8_t);

ntoskrnl_io_create_device_import_t __imp_IoCreateDevice =
    ntoskrnl_round1_io_create_device;
ntoskrnl_io_complete_request_import_t __imp_IofCompleteRequest =
    ntoskrnl_round1_io_complete_request;

int ntoskrnl_round1_selftest(void) {
    /* DriverEntry's final I/O-manager probe writes MajorFunction entries. Keep
     * the foreign-layout object private to this one bounded startup test. */
    _Alignas(16) uint64_t driver_object[512] = {0};
    return DriverEntry(driver_object, 0);
}
