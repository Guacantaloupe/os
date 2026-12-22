/* Isolated native CherryUSB EHCI host service. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../include/abi/syscall.h"
#include "../include/abi/linux_display.h"
#include "../include/abi/usb_printer.h"
#include "../include/abi/usb_host.h"
#include "cherryusb_ehci_dma.h"
#include "cherryusb_ring3_osal.h"
#include "cherryusb_printer_class.h"
#include "driver_mmio.h"
#include "driver_pci.h"
#include "../../third_party/cherryusb/core/usbh_core.h"
#include "../../third_party/cherryusb/class/hid/usbh_hid.h"
#include "../../third_party/cherryusb/port/ehci/usb_hc_ehci.h"
#include "../../third_party/cherryusb/common/usb_osal.h"

#define USB_DEVICE_CAP 0U
#if defined(__aarch64__)
/* AArch64 manifest resources are Device, IRQ, BAR, broker, private endpoint. */
#define USB_IRQ_CAP_SLOT 1U
#define USB_MMIO_CAP 2U
#define USB_MEMORY_BROKER_CAP 3U
#define USB_IRQ_ENDPOINT_CAP 4U
#define USB_PRINTER_SERVICE_ENDPOINT_CAP 5U
#else
#define USB_MMIO_CAP 1U
#define USB_MEMORY_BROKER_CAP 2U
#define USB_IRQ_ENDPOINT_CAP 3U
#define USB_PRINTER_SERVICE_ENDPOINT_CAP 4U
#endif
#define USB_MMIO_BASE 0x60000000ULL
#define USB_BUS_ID 0U
#define USB_HID_REPORT_MAX 64U
#define USB_HID_DESCRIPTOR_MAX 2048U
#define USB_HID_LAYOUT_MAX 96U
#define USB_HID_USAGE_MAX 32U
#define USB_HID_GLOBAL_STACK_MAX 8U
#define USB_HID_COLLECTION_STACK_MAX 16U
#define USB_HOST_SESSION_MAX 64U
#define USB_HOST_TRANSFER_BUFFER_MAX OS_USB_HOST_MAX_TRANSFER_BYTES
#define USB_HOST_MEMOBJ_MAP_BASE 0x00004F0000000000ULL
#define USB_PRINTER_RECEIVED_CAP_RIGHTS \
    (CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT)

enum {
    USB_HID_MODE_BOOT_KEYBOARD = 1,
    USB_HID_MODE_BOOT_MOUSE = 2,
    USB_HID_MODE_REPORT = 3,
};

typedef struct {
    uint16_t usage_page;
    int32_t logical_min;
    uint32_t logical_max;
    uint32_t report_size;
    uint32_t report_count;
    uint8_t report_id;
} usb_hid_global_t;

typedef struct {
    uint16_t usage_page;
    uint16_t usage_count;
    uint16_t report_count;
    uint16_t bit_offset;
    uint16_t report_flags;
    uint16_t report_size;
    uint8_t report_id;
    uint8_t has_usage_range;
    uint8_t touch_slot;
    uint8_t is_consumer_control;
    int32_t logical_min;
    uint32_t logical_max;
    uint32_t usage_min;
    uint32_t usage_max;
    uint32_t usages[USB_HID_USAGE_MAX];
} usb_hid_report_field_t;

static driver_mmio_mapping_t usb_mmio = DRIVER_MMIO_MAPPING_INITIALIZER;
static cherryusb_ehci_dma_provider_t usb_dma_provider;
static struct usbh_hc_driver usb_hc_driver;
static uint64_t usb_irq_cap = UINT64_MAX;
static uint32_t usb_device_cap_valid;
static volatile int32_t usb_hcd_init_status = INT32_MIN;

typedef struct {
    struct usbh_hid *hid;
    uint8_t active;
    uint8_t mode;
    uint8_t uses_report_ids;
    uint8_t has_keyboard;
    uint8_t has_consumer;
    uint8_t has_mouse;
    uint8_t has_touch;
    uint8_t keyboard_event_logged;
    uint8_t mouse_event_logged;
    uint8_t held_keys[32];
    uint8_t keys_by_report_id[256][32];
    uint8_t buttons;
    uint8_t buttons_by_report_id[256];
    uint8_t touch_active[OS_LINUX_TOUCH_MAX_CONTACTS];
    int32_t touch_x[OS_LINUX_TOUCH_MAX_CONTACTS];
    int32_t touch_y[OS_LINUX_TOUCH_MAX_CONTACTS];
    uint8_t report_field_count;
    usb_hid_report_field_t report_fields[USB_HID_LAYOUT_MAX];
    _Alignas(64) uint8_t report[USB_HID_REPORT_MAX];
} usb_hid_input_state_t;

static usb_hid_input_state_t usb_hid_input_states[
    CONFIG_USBHOST_MAX_HID_CLASS];
static uint8_t usb_hid_descriptor[USB_HID_DESCRIPTOR_MAX];

#define USB_PRINTER_MEMOBJ_MAP_BASE 0x0000500000000000ULL
typedef struct {
    struct usbh_printer *printer;
    uint64_t printer_id;
    uint64_t transferred;
    int32_t result;
    volatile uint32_t active;
    volatile uint32_t done;
    uint32_t length;
} usb_printer_job_t;

typedef struct {
    uint64_t session_id;
    uint8_t hub_index;
    uint8_t hub_port;
    uint8_t device_address;
    uint8_t active;
    uint16_t config_length;
} usb_host_session_t;

typedef struct {
    uint64_t session_id;
    uint64_t owner_group_id;
    uint8_t interface_number;
    uint8_t active;
} usb_host_claim_t;

typedef struct {
    volatile uint32_t active;
    volatile uint32_t done;
    uint32_t operation;
    uint32_t buffer_length;
    uint32_t timeout_ms;
    uint32_t transferred;
    uint32_t interface_number;
    uint32_t endpoint_address;
    uint64_t session_id;
    uint64_t owner_group_id;
    int32_t memobj_handle;
    int32_t result;
    struct usb_setup_packet setup;
} usb_host_job_t;

static usb_printer_job_t usb_printer_job;
_Alignas(64) static uint8_t usb_printer_job_buffer[
    OS_PRINTER_MAX_JOB_BYTES];
static usb_host_session_t usb_host_sessions[USB_HOST_SESSION_MAX];
static usb_host_claim_t usb_host_claims[OS_USB_HOST_MAX_CLAIMS];
static uint64_t usb_host_next_session_id = 1U;
static uint8_t usb_host_config_cache[USB_HOST_SESSION_MAX]
                                    [OS_USB_HOST_MAX_CONFIG_DESCRIPTOR];
static usb_host_job_t usb_host_job;
_Alignas(64) static uint8_t usb_host_transfer_buffer[
    USB_HOST_TRANSFER_BUFFER_MAX + sizeof(struct usb_setup_packet)];

extern void usbh_ehci_irq_handler(uint8_t busid);
extern struct usbh_hc_driver ehci_hc_driver;

static int usb_hcd_init(struct usbh_bus *bus) {
    int status = ehci_hc_driver.init(bus);
    __atomic_store_n(&usb_hcd_init_status, status, __ATOMIC_RELEASE);
    return status;
}

static void usb_log(const char *message) {
    (void)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)message);
}

static void usb_log_value(const char *message, uint64_t value) {
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)(uintptr_t)message, value);
}

static int usb_hid_emit(const os_linux_input_event_t *events, uint32_t count) {
    if (!events || !count || count > 32U) return -1;
    uint64_t device_cap = cherryusb_ring3_osal_cap_for_current_thread(
        USB_DEVICE_CAP);
    if (device_cap == UINT64_MAX || device_cap >= CAP_HANDLE_LIMIT)
        return -1;
    uint64_t result = syscall3(SYS_INPUT_INJECT, device_cap,
                               (uint64_t)(uintptr_t)events, count);
    return result == count ? 0 : -1;
}

static uint32_t usb_hid_usage_to_scan(uint8_t usage) {
    static const uint8_t letter_scans[26] = {
        0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17,
        0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,
        0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,
    };
    static const uint8_t digit_scans[10] = {
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    };
    if (usage >= 0x04U && usage <= 0x1DU)
        return letter_scans[usage - 0x04U];
    if (usage >= 0x1EU && usage <= 0x27U)
        return digit_scans[usage - 0x1EU];
    switch (usage) {
    case 0x28: return 0x1C; /* Enter */
    case 0x29: return 0x01; /* Escape */
    case 0x2A: return 0x0E; /* Backspace */
    case 0x2B: return 0x0F; /* Tab */
    case 0x2C: return 0x39; /* Space */
    case 0x2D: return 0x0C; /* - / _ */
    case 0x2E: return 0x0D; /* = / + */
    case 0x2F: return 0x1A; /* [ / { */
    case 0x30: return 0x1B; /* ] / } */
    case 0x31: return 0x2B; /* backslash */
    case 0x33: return 0x27; /* ; / : */
    case 0x34: return 0x28; /* ' / \" */
    case 0x35: return 0x29; /* ` / ~ */
    case 0x36: return 0x33; /* , / < */
    case 0x37: return 0x34; /* . / > */
    case 0x38: return 0x35; /* / / ? */
    case 0x39: return 0x3A; /* Caps Lock */
    case 0x3A: return 0x3B;
    case 0x3B: return 0x3C;
    case 0x3C: return 0x3D;
    case 0x3D: return 0x3E;
    case 0x3E: return 0x3F;
    case 0x3F: return 0x40;
    case 0x40: return 0x41;
    case 0x41: return 0x42;
    case 0x42: return 0x43;
    case 0x43: return 0x44;
    case 0x44: return 0x57;
    case 0x45: return 0x58;
    case 0x46: return 0xB7; /* Print Screen */
    case 0x47: return 0x46; /* Scroll Lock */
    case 0x48: return 0xC5; /* Pause */
    case 0x49: return 0xD2; /* Insert */
    case 0x53: return 0x45; /* Num Lock */
    case 0x54: return 0xB5; /* Keypad / */
    case 0x55: return 0x37; /* Keypad * */
    case 0x56: return 0x4A; /* Keypad - */
    case 0x57: return 0x4E; /* Keypad + */
    case 0x4A: return 0xC7; /* Home */
    case 0x4B: return 0xC9; /* Page Up */
    case 0x4C: return 0xD3; /* Delete */
    case 0x4D: return 0xCF; /* End */
    case 0x4E: return 0xD1; /* Page Down */
    case 0x4F: return 0xCD; /* Right */
    case 0x50: return 0xCB; /* Left */
    case 0x51: return 0xD0; /* Down */
    case 0x52: return 0xC8; /* Up */
    case 0x58: return 0x9C; /* Keypad Enter */
    case 0x59: return 0x4F; /* Keypad 1 */
    case 0x5A: return 0x50; /* Keypad 2 */
    case 0x5B: return 0x51; /* Keypad 3 */
    case 0x5C: return 0x4B; /* Keypad 4 */
    case 0x5D: return 0x4C; /* Keypad 5 */
    case 0x5E: return 0x4D; /* Keypad 6 */
    case 0x5F: return 0x47; /* Keypad 7 */
    case 0x60: return 0x48; /* Keypad 8 */
    case 0x61: return 0x49; /* Keypad 9 */
    case 0x62: return 0x52; /* Keypad 0 */
    case 0x63: return 0x53; /* Keypad . */
    case 0x64: return 0x56; /* Non-US backslash */
    case 0x65: return 0xDD; /* Application */
    case 0x66: return 0xDE; /* Power */
    case 0x67: return 0xD9; /* Keypad = */
    case 0x7F: return 0xA0; /* Mute (E0 20) */
    case 0x80: return 0xB0; /* Volume up (E0 30) */
    case 0x81: return 0xAE; /* Volume down (E0 2E) */
    case 0xE8: return 0xA0; /* Consumer Mute (E0 20) */
    case 0xE9: return 0xAE; /* Consumer Volume down (E0 2E) */
    case 0xEA: return 0xB0; /* Consumer Volume up (E0 30) */
    case 0xEB: return 0x99; /* Consumer Next track (E0 19) */
    case 0xEC: return 0x90; /* Consumer Previous track (E0 10) */
    case 0xED: return 0xA4; /* Consumer Stop (E0 24) */
    case 0xEE: return 0xA2; /* Consumer Play/pause (E0 22) */
    case 0xE0: return 0x1D; /* Left Control */
    case 0xE1: return 0x2A; /* Left Shift */
    case 0xE2: return 0x38; /* Left Alt */
    case 0xE3: return 0xDB; /* Left Meta */
    case 0xE4: return 0x9D; /* Right Control */
    case 0xE5: return 0x36; /* Right Shift */
    case 0xE6: return 0xB8; /* Right Alt */
    case 0xE7: return 0xDC; /* Right Meta */
    default: return 0;
    }
}

/* Consumer Control usages occupy a different HID page from keyboard usages.
 * Keep them in reserved internal key slots so report IDs can share the same
 * held-key/release tracking without conflating equal numeric usages. */
static uint8_t usb_hid_consumer_usage_to_key(uint32_t usage) {
    switch (usage) {
    case 0x00E2U: return 0xE8U; /* Mute */
    case 0x00EAU: return 0xE9U; /* Volume decrement */
    case 0x00E9U: return 0xEAU; /* Volume increment */
    case 0x00B5U: return 0xEBU; /* Scan next track */
    case 0x00B6U: return 0xECU; /* Scan previous track */
    case 0x00B7U: return 0xEDU; /* Stop */
    case 0x00CDU: return 0xEEU; /* Play/pause */
    default: return 0;
    }
}

static uint8_t usb_hid_page_usage_to_key(uint16_t page, uint32_t usage) {
    if (page == 0x07U)
        return usage && usage <= 0xE7U ? (uint8_t)usage : 0;
    if (page == 0x0CU)
        return usb_hid_consumer_usage_to_key(usage);
    return 0;
}

static int usb_hid_key_present(const uint8_t bitmap[32], uint8_t usage) {
    return (bitmap[usage >> 3] & (uint8_t)(1U << (usage & 7U))) != 0;
}

static void usb_hid_key_set(uint8_t bitmap[32], uint8_t usage) {
    bitmap[usage >> 3] |= (uint8_t)(1U << (usage & 7U));
}

static int32_t usb_hid_sign_extend(uint32_t value, uint32_t size) {
    if (!size || size >= 32U) return (int32_t)value;
    uint32_t sign = 1U << (size - 1U);
    return (int32_t)((value ^ sign) - sign);
}

static uint32_t usb_hid_item_value(const uint8_t *bytes, uint32_t size) {
    uint32_t value = 0;
    for (uint32_t i = 0; i < size; ++i)
        value |= (uint32_t)bytes[i] << (i * 8U);
    return value;
}

static uint32_t usb_hid_local_usage(uint32_t value, uint32_t size,
                                   uint16_t page) {
    if (size == 4U && (value >> 16)) return value;
    return ((uint32_t)page << 16) | (value & 0xFFFFU);
}

static void usb_hid_local_reset(uint32_t usages[USB_HID_USAGE_MAX],
                                uint16_t *usage_count,
                                uint32_t *usage_min, uint32_t *usage_max,
                                uint8_t *has_usage_range) {
    *usage_count = 0;
    *usage_min = 0;
    *usage_max = 0;
    *has_usage_range = 0;
    for (uint32_t i = 0; i < USB_HID_USAGE_MAX; ++i) usages[i] = 0;
}

/* Parse a bounded HID subset used by keyboards, mice, and digitizers.
 * Unsupported or oversized layouts are ignored; report bytes never become
 * input events unless a recognized Application collection owns the field. */
static int usb_hid_parse_report_layout(usb_hid_input_state_t *state,
                                      const uint8_t *descriptor,
                                      uint32_t descriptor_length,
                                      uint32_t packet_size) {
    usb_hid_global_t global = {0};
    usb_hid_global_t global_stack[USB_HID_GLOBAL_STACK_MAX];
    uint32_t usages[USB_HID_USAGE_MAX] = {0};
    uint16_t usage_count = 0;
    uint32_t usage_min = 0, usage_max = 0;
    uint8_t has_usage_range = 0;
    uint16_t report_offsets[256] = {0};
    uint8_t collection_mouse[USB_HID_COLLECTION_STACK_MAX] = {0};
    uint8_t collection_keyboard[USB_HID_COLLECTION_STACK_MAX] = {0};
    uint8_t collection_consumer[USB_HID_COLLECTION_STACK_MAX] = {0};
    uint8_t collection_touch[USB_HID_COLLECTION_STACK_MAX] = {0};
    uint8_t collection_touch_slot[USB_HID_COLLECTION_STACK_MAX] = {0};
    uint8_t in_mouse = 0, in_keyboard = 0, in_consumer = 0, in_touch = 0;
    uint8_t touch_slot = UINT8_MAX;
    uint32_t next_touch_slot = 0;
    uint32_t global_depth = 0, collection_depth = 0;
    uint32_t offset = 0;

    if (!state || !descriptor || !descriptor_length ||
        descriptor_length > USB_HID_DESCRIPTOR_MAX || !packet_size ||
        packet_size > USB_HID_REPORT_MAX) return -1;
    state->report_field_count = 0;
    state->uses_report_ids = 0;
    state->has_keyboard = 0;
    state->has_consumer = 0;
    state->has_mouse = 0;
    state->has_touch = 0;

    while (offset < descriptor_length) {
        uint8_t prefix = descriptor[offset++];
        uint32_t item_size, item_type, item_tag, value;
        if (prefix == 0xFEU) {
            if (descriptor_length - offset < 2U) return -1;
            uint32_t long_size = descriptor[offset];
            offset += 2U; /* length and long-item tag */
            if (long_size > descriptor_length - offset) return -1;
            offset += long_size;
            continue;
        }
        item_size = prefix & 0x03U;
        if (item_size == 3U) item_size = 4U;
        if (item_size > descriptor_length - offset) return -1;
        value = usb_hid_item_value(&descriptor[offset], item_size);
        offset += item_size;
        item_type = (prefix >> 2) & 0x03U;
        item_tag = prefix >> 4;

        if (item_type == 1U) { /* Global item */
            switch (item_tag) {
            case 0: /* Usage Page */
                global.usage_page = (uint16_t)value;
                break;
            case 1: /* Logical Minimum */
                global.logical_min = usb_hid_sign_extend(value,
                                                         item_size * 8U);
                break;
            case 2: /* Logical Maximum */
                global.logical_max = global.logical_min < 0
                    ? (uint32_t)usb_hid_sign_extend(value, item_size * 8U)
                    : value;
                break;
            case 7: /* Report Size */
                if (!value || value > 32U) return -1;
                global.report_size = value;
                break;
            case 8: /* Report ID */
                if (!value || value > 255U) return -1;
                global.report_id = (uint8_t)value;
                state->uses_report_ids = 1;
                break;
            case 9: /* Report Count */
                if (!value || value > USB_HID_REPORT_MAX * 8U)
                    return -1;
                global.report_count = value;
                break;
            case 10: /* Push */
                if (global_depth >= USB_HID_GLOBAL_STACK_MAX) return -1;
                global_stack[global_depth++] = global;
                break;
            case 11: /* Pop */
                if (!global_depth) return -1;
                global = global_stack[--global_depth];
                break;
            default:
                break;
            }
            continue;
        }

        if (item_type == 2U) { /* Local item */
            uint32_t usage = usb_hid_local_usage(value, item_size,
                                                 global.usage_page);
            switch (item_tag) {
            case 0: /* Usage */
                if (usage_count >= USB_HID_USAGE_MAX) return -1;
                usages[usage_count++] = usage;
                break;
            case 1: /* Usage Minimum */
                usage_min = usage;
                has_usage_range |= 1U;
                break;
            case 2: /* Usage Maximum */
                usage_max = usage;
                has_usage_range |= 2U;
                break;
            default:
                return -1; /* Reject delimiters and unsupported local state. */
            }
            continue;
        }

        if (item_type != 0U) continue; /* Reserved item type */
        switch (item_tag) {
        case 8: { /* Input */
            uint32_t bits;
            uint8_t report_id = global.report_id;
            if (value & ~0x1FFU) return -1;
            if (!global.report_size || !global.report_count ||
                global.report_count >
                    (UINT32_MAX - report_offsets[report_id]) /
                        global.report_size)
                return -1;
            bits = global.report_size * global.report_count;
            if ((uint32_t)report_offsets[report_id] + bits >
                USB_HID_REPORT_MAX * 8U)
                return -1;
            if (!(value & 1U)) { /* Data, not Constant */
                uint16_t field_page = global.usage_page;
                int supported_keyboard = in_keyboard && field_page == 0x07U;
                int supported_consumer = in_consumer &&
                    field_page == 0x0CU;
                int supported_mouse = in_mouse &&
                    (field_page == 0x01U || field_page == 0x09U ||
                     field_page == 0x0CU);
                int supported_touch = in_touch &&
                    (touch_slot < OS_LINUX_TOUCH_MAX_CONTACTS ||
                     touch_slot == OS_LINUX_TOUCH_MAX_CONTACTS) &&
                    (field_page == 0x01U || field_page == 0x0DU);
                if (supported_keyboard || supported_consumer ||
                    supported_mouse ||
                    supported_touch) {
                    if ((value & 0x100U) ||
                        ((supported_keyboard || supported_consumer ||
                          supported_mouse) &&
                         global.report_size > 16U) ||
                        state->report_field_count >= USB_HID_LAYOUT_MAX ||
                        (supported_touch &&
                         global.report_count > USB_HID_USAGE_MAX))
                        return -1;
                    usb_hid_report_field_t *field =
                        &state->report_fields[state->report_field_count++];
                    *field = (usb_hid_report_field_t){
                        .usage_page = field_page,
                        .usage_count = usage_count,
                        .report_count = (uint16_t)global.report_count,
                        .bit_offset = report_offsets[report_id],
                        .report_flags = (uint16_t)value,
                        .report_size = (uint16_t)global.report_size,
                        .report_id = report_id,
                        .has_usage_range = has_usage_range == 3U,
                        .touch_slot = supported_touch
                            ? touch_slot : UINT8_MAX,
                        .is_consumer_control = supported_consumer,
                        .logical_min = global.logical_min,
                        .logical_max = global.logical_max,
                        .usage_min = usage_min,
                        .usage_max = usage_max,
                    };
                    for (uint32_t i = 0; i < usage_count; ++i)
                        field->usages[i] = usages[i];
                    if (supported_keyboard) state->has_keyboard = 1;
                    if (supported_consumer) state->has_consumer = 1;
                    if (supported_mouse) state->has_mouse = 1;
                    if (supported_touch) state->has_touch = 1;
                }
            }
            report_offsets[report_id] =
                (uint16_t)(report_offsets[report_id] + bits);
            usb_hid_local_reset(usages, &usage_count, &usage_min,
                                &usage_max, &has_usage_range);
            break;
        }
        case 10: { /* Collection */
            uint32_t application_usage = usage_count ? usages[0] :
                ((has_usage_range & 1U) ? usage_min : 0U);
            if (collection_depth >= USB_HID_COLLECTION_STACK_MAX)
                return -1;
            collection_mouse[collection_depth] = in_mouse;
            collection_keyboard[collection_depth] = in_keyboard;
            collection_consumer[collection_depth] = in_consumer;
            collection_touch[collection_depth] = in_touch;
            collection_touch_slot[collection_depth] = touch_slot;
            if ((value & 0xFFU) == 1U) { /* Application collection */
                in_mouse = ((application_usage >> 16) == 0x01U &&
                            ((application_usage & 0xFFFFU) == 0x01U ||
                             (application_usage & 0xFFFFU) == 0x02U));
                in_keyboard = ((application_usage >> 16) == 0x07U &&
                               (application_usage & 0xFFFFU) == 0x06U);
                in_consumer = ((application_usage >> 16) == 0x0CU &&
                               (application_usage & 0xFFFFU) == 0x01U);
                in_touch = ((application_usage >> 16) == 0x0DU &&
                            ((application_usage & 0xFFFFU) == 0x04U ||
                             (application_usage & 0xFFFFU) == 0x05U));
                touch_slot = in_touch
                    ? (uint8_t)OS_LINUX_TOUCH_MAX_CONTACTS : UINT8_MAX;
            } else if (in_touch &&
                       ((value & 0xFFU) == 0U ||
                        (value & 0xFFU) == 2U) &&
                       (application_usage >> 16) == 0x0DU &&
                       (application_usage & 0xFFFFU) == 0x22U) {
                if (next_touch_slot >= OS_LINUX_TOUCH_MAX_CONTACTS)
                    return -1;
                touch_slot = (uint8_t)next_touch_slot++;
            }
            ++collection_depth;
            usb_hid_local_reset(usages, &usage_count, &usage_min,
                                &usage_max, &has_usage_range);
            break;
        }
        case 12: /* End Collection */
            if (!collection_depth) return -1;
            --collection_depth;
            in_mouse = collection_mouse[collection_depth];
            in_keyboard = collection_keyboard[collection_depth];
            in_consumer = collection_consumer[collection_depth];
            in_touch = collection_touch[collection_depth];
            touch_slot = collection_touch_slot[collection_depth];
            usb_hid_local_reset(usages, &usage_count, &usage_min,
                                &usage_max, &has_usage_range);
            break;
        case 9: /* Output */
        case 11: /* Feature */
            usb_hid_local_reset(usages, &usage_count, &usage_min,
                                &usage_max, &has_usage_range);
            break;
        default:
            return -1;
        }
    }
    for (uint32_t i = 0; i < state->report_field_count; ++i) {
        usb_hid_report_field_t *field = &state->report_fields[i];
        if (field->touch_slot != OS_LINUX_TOUCH_MAX_CONTACTS) continue;
        field->touch_slot = next_touch_slot
            ? UINT8_MAX : 0U; /* Use app-level fields only for single touch. */
    }
    if (global_depth || collection_depth || !state->report_field_count ||
        (state->uses_report_ids && report_offsets[0] != 0))
        return -1;
    uint32_t id_overhead = state->uses_report_ids ? 1U : 0U;
    if (packet_size <= id_overhead) return -1;
    for (uint32_t id = 0; id < 256U; ++id) {
        if (report_offsets[id] > (packet_size - id_overhead) * 8U)
            return -1;
    }
    return 0;
}

static int usb_hid_field_usage(const usb_hid_report_field_t *field,
                               uint32_t index, uint16_t *page,
                               uint16_t *usage) {
    uint32_t combined;
    if (!field || !page || !usage) return -1;
    if (index < field->usage_count) {
        combined = field->usages[index];
    } else if (field->has_usage_range &&
               (field->usage_min >> 16) == field->usage_page &&
               (field->usage_max >> 16) == field->usage_page &&
               (field->usage_max & 0xFFFFU) >=
                   (field->usage_min & 0xFFFFU)) {
        uint32_t first = field->usage_min & 0xFFFFU;
        uint32_t last = field->usage_max & 0xFFFFU;
        uint32_t id = first + index;
        if (id > last) id = last;
        combined = ((uint32_t)field->usage_page << 16) | id;
    } else if (field->usage_count) {
        combined = field->usages[field->usage_count - 1U];
    } else {
        return -1;
    }
    *page = (uint16_t)(combined >> 16);
    *usage = (uint16_t)combined;
    return 0;
}

static int usb_hid_read_field(const usb_hid_input_state_t *state,
                              const usb_hid_report_field_t *field,
                              const uint8_t *report, uint32_t length,
                              uint32_t index, uint32_t *value) {
    const uint8_t *payload = report;
    uint32_t payload_length = length;
    uint32_t bit_offset;
    if (!state || !field || !report || !value ||
        index >= field->report_count) return -1;
    if (state->uses_report_ids) {
        if (!length || report[0] != field->report_id) return -1;
        payload = report + 1;
        payload_length--;
    }
    bit_offset = (uint32_t)field->bit_offset + index * field->report_size;
    if (bit_offset > payload_length * 8U ||
        field->report_size > payload_length * 8U - bit_offset)
        return -1;
    *value = 0;
    for (uint32_t bit = 0; bit < field->report_size; ++bit)
        *value |= (uint32_t)((payload[(bit_offset + bit) >> 3] >>
                              ((bit_offset + bit) & 7U)) & 1U) << bit;
    return 0;
}

static int usb_hid_touch_layout_valid(
    const usb_hid_input_state_t *state) {
    uint8_t have_tip[OS_LINUX_TOUCH_MAX_CONTACTS] = {0};
    uint8_t have_x[OS_LINUX_TOUCH_MAX_CONTACTS] = {0};
    uint8_t have_y[OS_LINUX_TOUCH_MAX_CONTACTS] = {0};
    uint8_t have_report_id[OS_LINUX_TOUCH_MAX_CONTACTS] = {0};
    uint8_t report_ids[OS_LINUX_TOUCH_MAX_CONTACTS] = {0};
    int found = 0;
    if (!state || !state->has_touch) return 0;
    for (uint32_t f = 0; f < state->report_field_count; ++f) {
        const usb_hid_report_field_t *field = &state->report_fields[f];
        if (field->touch_slot >= OS_LINUX_TOUCH_MAX_CONTACTS ||
            (field->report_flags & 1U) || !(field->report_flags & 2U))
            continue;
        for (uint32_t i = 0; i < field->report_count; ++i) {
            uint16_t page, usage;
            if (usb_hid_field_usage(field, i, &page, &usage) != 0)
                return 0;
            uint8_t *present = NULL;
            if (page == 0x0DU && usage == 0x42U) {
                present = &have_tip[field->touch_slot];
                if (field->logical_min > 0 || field->logical_max < 1U)
                    return 0;
            } else if (page == 0x01U && usage == 0x30U) {
                present = &have_x[field->touch_slot];
            } else if (page == 0x01U && usage == 0x31U) {
                present = &have_y[field->touch_slot];
            } else {
                continue;
            }
            if (*present) return 0;
            if ((page == 0x01U && (usage == 0x30U || usage == 0x31U)) &&
                (field->logical_min < 0 ||
                 field->logical_max <= (uint32_t)field->logical_min))
                return 0;
            uint8_t slot = field->touch_slot;
            if (have_report_id[slot] &&
                report_ids[slot] != field->report_id)
                return 0;
            have_report_id[slot] = 1;
            report_ids[slot] = field->report_id;
            *present = 1;
            found = 1;
        }
    }
    if (!found) return 0;
    for (uint32_t slot = 0; slot < OS_LINUX_TOUCH_MAX_CONTACTS; ++slot)
        if ((have_tip[slot] || have_x[slot] || have_y[slot]) &&
            (!have_tip[slot] || !have_x[slot] || !have_y[slot]))
            return 0;
    return 1;
}

typedef struct {
    int32_t x;
    int32_t y;
    uint8_t has_tip;
    uint8_t has_x;
    uint8_t has_y;
    uint8_t tip;
} usb_hid_touch_sample_t;

static int usb_hid_emit_sequence(const os_linux_input_event_t *events,
                                 uint32_t count);

static int usb_hid_touch_axis_normalize(
    const usb_hid_report_field_t *field, uint32_t raw, int32_t *normalized) {
    if (!field || !normalized || field->logical_min < 0 ||
        field->logical_max <= (uint32_t)field->logical_min)
        return -1;
    if (raw < (uint32_t)field->logical_min || raw > field->logical_max)
        return -1;
    uint64_t range = field->logical_max -
                     (uint32_t)field->logical_min;
    uint64_t value = raw - (uint32_t)field->logical_min;
    *normalized = (int32_t)((value * OS_LINUX_TOUCH_COORD_MAX +
                             range / 2U) / range);
    return 0;
}

static int usb_hid_touch_report_protocol(
    usb_hid_input_state_t *state, const uint8_t *report, uint32_t length) {
    usb_hid_touch_sample_t samples[OS_LINUX_TOUCH_MAX_CONTACTS] = {{0}};
    os_linux_input_event_t events[OS_LINUX_TOUCH_MAX_CONTACTS];
    uint32_t count = 0;
    uint32_t matched = 0;
    if (!state || !report || !state->has_touch) return 0;
    for (uint32_t f = 0; f < state->report_field_count; ++f) {
        const usb_hid_report_field_t *field = &state->report_fields[f];
        if (field->touch_slot >= OS_LINUX_TOUCH_MAX_CONTACTS ||
            (field->report_flags & 1U) || !(field->report_flags & 2U) ||
            (state->uses_report_ids && (!length ||
             report[0] != field->report_id)))
            continue;
        for (uint32_t i = 0; i < field->report_count; ++i) {
            uint16_t page, usage;
            uint32_t raw;
            if (usb_hid_field_usage(field, i, &page, &usage) != 0)
                return -1;
            if (!((page == 0x0DU && usage == 0x42U) ||
                  (page == 0x01U &&
                   (usage == 0x30U || usage == 0x31U))))
                continue;
            if (usb_hid_read_field(state, field, report, length, i,
                                   &raw) != 0)
                return -1;
            usb_hid_touch_sample_t *sample =
                &samples[field->touch_slot];
            if (page == 0x0DU) {
                if (sample->has_tip || raw > 1U) return -1;
                sample->has_tip = 1;
                sample->tip = (uint8_t)raw;
            } else if (usage == 0x30U) {
                if (sample->has_x ||
                    usb_hid_touch_axis_normalize(field, raw,
                                                 &sample->x) != 0)
                    return -1;
                sample->has_x = 1;
            } else {
                if (sample->has_y ||
                    usb_hid_touch_axis_normalize(field, raw,
                                                 &sample->y) != 0)
                    return -1;
                sample->has_y = 1;
            }
            ++matched;
        }
    }
    if (!matched) return 0;

    for (uint32_t slot = 0; slot < OS_LINUX_TOUCH_MAX_CONTACTS; ++slot) {
        usb_hid_touch_sample_t *sample = &samples[slot];
        if (!sample->has_tip && !sample->has_x && !sample->has_y)
            continue;
        if (!sample->has_tip || !sample->has_x || !sample->has_y)
            return -1;
        if (sample->tip) {
            uint32_t phase = state->touch_active[slot]
                ? OS_LINUX_TOUCH_PHASE_MOTION
                : OS_LINUX_TOUCH_PHASE_DOWN;
            if (phase == OS_LINUX_TOUCH_PHASE_DOWN ||
                sample->x != state->touch_x[slot] ||
                sample->y != state->touch_y[slot])
                events[count++] = (os_linux_input_event_t){
                    .type = OS_LINUX_INPUT_EVENT_TOUCH,
                    .code = slot,
                    .value = (int32_t)phase,
                    .x = sample->x,
                    .y = sample->y,
                };
        } else if (state->touch_active[slot]) {
            events[count++] = (os_linux_input_event_t){
                .type = OS_LINUX_INPUT_EVENT_TOUCH,
                .code = slot,
                .value = (int32_t)OS_LINUX_TOUCH_PHASE_UP,
                .x = state->touch_x[slot],
                .y = state->touch_y[slot],
            };
        }
    }
    if (count && usb_hid_emit_sequence(events, count) != 0) {
        memset(state->touch_active, 0, sizeof(state->touch_active));
        memset(state->touch_x, 0, sizeof(state->touch_x));
        memset(state->touch_y, 0, sizeof(state->touch_y));
        return -1;
    }
    for (uint32_t slot = 0; slot < OS_LINUX_TOUCH_MAX_CONTACTS; ++slot) {
        usb_hid_touch_sample_t *sample = &samples[slot];
        if (!sample->has_tip || !sample->has_x || !sample->has_y)
            continue;
        state->touch_active[slot] = sample->tip;
        if (sample->tip) {
            state->touch_x[slot] = sample->x;
            state->touch_y[slot] = sample->y;
        }
    }
    return 0;
}

static int usb_hid_emit_sequence(const os_linux_input_event_t *events,
                                 uint32_t count) {
    uint32_t offset = 0;
    while (offset < count) {
        uint32_t batch = count - offset;
        if (batch > 32U) batch = 32U;
        if (usb_hid_emit(&events[offset], batch) != 0) {
            const os_linux_input_event_t reset = {
                .type = OS_LINUX_INPUT_EVENT_STATE_RESET,
            };
            (void)usb_hid_emit(&reset, 1U);
            return -1;
        }
        offset += batch;
    }
    return 0;
}

static int usb_hid_keyboard_report_protocol(
    usb_hid_input_state_t *state, const uint8_t *report, uint32_t length) {
    uint8_t next_keys[32] = {0};
    uint8_t aggregate_keys[32] = {0};
    os_linux_input_event_t events[256];
    uint32_t count = 0;
    uint32_t matched_fields = 0;
    uint8_t report_id = state->uses_report_ids ? report[0] : 0;
    for (uint32_t f = 0; f < state->report_field_count; ++f) {
        const usb_hid_report_field_t *field = &state->report_fields[f];
        if ((field->usage_page != 0x07U &&
             !(field->is_consumer_control &&
               field->usage_page == 0x0CU)) ||
            (field->report_flags & 1U) ||
            (state->uses_report_ids && (!length ||
             report[0] != field->report_id))) continue;
        matched_fields++;
        for (uint32_t i = 0; i < field->report_count; ++i) {
            uint32_t raw;
            uint16_t page, usage;
            if (usb_hid_read_field(state, field, report, length, i,
                                   &raw) != 0) return -1;
            if (field->report_flags & 2U) {
                if (!raw && usb_hid_field_usage(field, i, &page,
                                                &usage) == 0 &&
                    usb_hid_page_usage_to_key(page, usage)) continue;
                if (usb_hid_field_usage(field, i, &page, &usage) != 0)
                    continue;
                uint8_t key = usb_hid_page_usage_to_key(page, usage);
                if (raw && key) usb_hid_key_set(next_keys, key);
            } else {
                /* HID ErrorRollOver / POSTFail means the new state is
                 * unknown; leave the previously delivered keys unchanged. */
                if (field->usage_page == 0x07U &&
                    raw >= 1U && raw <= 3U) return 0;
                uint8_t key = usb_hid_page_usage_to_key(
                    field->usage_page, raw);
                if (key) usb_hid_key_set(next_keys, key);
            }
        }
    }
    if (!matched_fields) return 0;
    if (state->uses_report_ids) {
        for (uint32_t i = 0; i < 32U; ++i)
            state->keys_by_report_id[report_id][i] = next_keys[i];
        for (uint32_t id = 0; id < 256U; ++id)
            for (uint32_t i = 0; i < 32U; ++i)
                aggregate_keys[i] |= state->keys_by_report_id[id][i];
    } else {
        for (uint32_t i = 0; i < 32U; ++i)
            aggregate_keys[i] = next_keys[i];
    }
    for (uint32_t usage = 1; usage <= 0xEEU; ++usage) {
        int was_down = usb_hid_key_present(state->held_keys,
                                           (uint8_t)usage);
        int is_down = usb_hid_key_present(aggregate_keys,
                                          (uint8_t)usage);
        uint32_t scan;
        if (was_down == is_down ||
            !(scan = usb_hid_usage_to_scan((uint8_t)usage))) continue;
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_KEY,
            .code = scan,
            .value = is_down,
        };
    }
    if (count && usb_hid_emit_sequence(events, count) != 0) {
        for (uint32_t i = 0; i < 32U; ++i) state->held_keys[i] = 0;
        for (uint32_t id = 0; id < 256U; ++id)
            for (uint32_t i = 0; i < 32U; ++i)
                state->keys_by_report_id[id][i] = 0;
        state->buttons = 0;
        for (uint32_t id = 0; id < 256U; ++id)
            state->buttons_by_report_id[id] = 0;
        return -1;
    }
    if (count && !state->keyboard_event_logged) {
        state->keyboard_event_logged = 1;
        usb_log("CherryUSB HID keyboard input event delivered");
    }
    for (uint32_t i = 0; i < sizeof(state->held_keys); ++i)
        state->held_keys[i] = aggregate_keys[i];
    return 0;
}

static uint32_t usb_hid_mouse_button_bit(uint32_t usage) {
    switch (usage) {
    case 1: return 0;
    case 2: return 1;
    case 3: return 2;
    case 4: return 3;
    case 5: return 4;
    default: return 0;
    }
}

static int usb_hid_mouse_report_protocol(
    usb_hid_input_state_t *state, const uint8_t *report, uint32_t length) {
    os_linux_input_event_t events[16];
    uint32_t count = 0;
    int32_t dx = 0, dy = 0, vertical = 0, horizontal = 0;
    uint8_t report_id = 0;
    uint8_t report_buttons = 0;
    int has_report_buttons = 0;
    uint8_t old_buttons = state->buttons;
    uint8_t new_buttons = old_buttons;
    if (state->uses_report_ids) {
        if (!length) return -1;
        report_id = report[0];
        new_buttons = state->buttons_by_report_id[report_id];
    }
    for (uint32_t f = 0; f < state->report_field_count; ++f) {
        const usb_hid_report_field_t *field = &state->report_fields[f];
        if (state->uses_report_ids && field->report_id != report_id) continue;
        for (uint32_t i = 0; i < field->report_count; ++i) {
            uint32_t raw;
            uint16_t page, usage;
            if (usb_hid_field_usage(field, i, &page, &usage) != 0 ||
                usb_hid_read_field(state, field, report, length, i,
                                   &raw) != 0) continue;
            if (page == 0x09U && (field->report_flags & 2U)) {
                uint32_t bit = usb_hid_mouse_button_bit(usage);
                if (usage < 1U || usage > 5U) continue;
                has_report_buttons = 1;
                if (raw) report_buttons |= (uint8_t)(1U << bit);
            } else if ((field->report_flags & 6U) == 6U) {
                int32_t value = field->logical_min < 0
                    ? usb_hid_sign_extend(raw, field->report_size)
                    : (int32_t)raw;
                if (page == 0x01U && usage == 0x30U)
                    dx = value;
                else if (page == 0x01U && usage == 0x31U)
                    dy = value;
                else if (page == 0x01U && usage == 0x38U)
                    vertical = value;
                else if (page == 0x0CU && usage == 0x0238U)
                    horizontal = value;
            }
        }
    }
    if (has_report_buttons) {
        if (state->uses_report_ids)
            state->buttons_by_report_id[report_id] = report_buttons;
        else
            new_buttons = report_buttons;
    }
    if (state->uses_report_ids) {
        new_buttons = 0;
        for (uint32_t i = 0; i < 256U; ++i)
            new_buttons |= state->buttons_by_report_id[i];
    }
    static const uint32_t button_codes[5] = {
        OS_LINUX_MOUSE_BUTTON_LEFT,
        OS_LINUX_MOUSE_BUTTON_RIGHT,
        OS_LINUX_MOUSE_BUTTON_MIDDLE,
        OS_LINUX_MOUSE_BUTTON_SIDE,
        OS_LINUX_MOUSE_BUTTON_EXTRA,
    };
    for (uint32_t bit = 0; bit < 5U; ++bit) {
        if (((new_buttons ^ old_buttons) & (1U << bit)) == 0) continue;
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
            .code = button_codes[bit],
            .value = (new_buttons & (1U << bit)) != 0,
        };
    }
    int32_t move_x = dx;
    int32_t move_y = -dy;
    if (move_x > 4096) move_x = 4096;
    if (move_x < -4096) move_x = -4096;
    if (move_y > 4096) move_y = 4096;
    if (move_y < -4096) move_y = -4096;
    if (move_x || move_y)
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_MOTION,
            .x = move_x,
            .y = move_y,
        };
    int32_t vertical_value = vertical;
    int32_t horizontal_value = horizontal;
    if (vertical_value > 16) vertical_value = 16;
    if (vertical_value < -16) vertical_value = -16;
    if (horizontal_value > 16) horizontal_value = 16;
    if (horizontal_value < -16) horizontal_value = -16;
    if (vertical_value)
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_AXIS,
            .code = OS_LINUX_MOUSE_AXIS_VERTICAL,
            .value = vertical_value,
        };
    if (horizontal_value)
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_AXIS,
            .code = OS_LINUX_MOUSE_AXIS_HORIZONTAL,
            .value = horizontal_value,
        };
    if (count && usb_hid_emit(events, count) != 0) return -1;
    if (count && !state->mouse_event_logged) {
        state->mouse_event_logged = 1;
        usb_log("CherryUSB HID mouse input event delivered");
    }
    state->buttons = new_buttons;
    return 0;
}

static void usb_hid_keyboard_report(usb_hid_input_state_t *state,
                                   const uint8_t *report, uint32_t length) {
    uint8_t next_keys[32] = {0};
    os_linux_input_event_t events[32];
    uint32_t count = 0;
    if (length < 8U) return;
    for (uint32_t i = 2; i < 8U; ++i) {
        if (report[i] >= 1U && report[i] <= 3U) return;
        if (report[i]) usb_hid_key_set(next_keys, report[i]);
    }
    for (uint32_t bit = 0; bit < 8U; ++bit)
        if (report[0] & (1U << bit))
            usb_hid_key_set(next_keys, (uint8_t)(0xE0U + bit));
    for (uint32_t usage = 1; usage <= 0xEEU; ++usage) {
        int was_down = usb_hid_key_present(state->held_keys, (uint8_t)usage);
        int is_down = usb_hid_key_present(next_keys, (uint8_t)usage);
        uint32_t scan;
        if (was_down == is_down ||
            !(scan = usb_hid_usage_to_scan((uint8_t)usage))) continue;
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_KEY,
            .code = scan,
            .value = is_down,
        };
    }
    if (count && usb_hid_emit(events, count) != 0) return;
    if (count && !state->keyboard_event_logged) {
        state->keyboard_event_logged = 1;
        usb_log("CherryUSB HID keyboard input event delivered");
    }
    for (uint32_t i = 0; i < sizeof(state->held_keys); ++i)
        state->held_keys[i] = next_keys[i];
}

static void usb_hid_mouse_report(usb_hid_input_state_t *state,
                                 const uint8_t *report, uint32_t length) {
    static const uint32_t button_codes[3] = {
        OS_LINUX_MOUSE_BUTTON_LEFT,
        OS_LINUX_MOUSE_BUTTON_RIGHT,
        OS_LINUX_MOUSE_BUTTON_MIDDLE,
    };
    os_linux_input_event_t events[4];
    uint32_t count = 0;
    if (length < 3U) return;
    uint8_t buttons = report[0] & 0x07U;
    for (uint32_t bit = 0; bit < 3U; ++bit) {
        if (((buttons ^ state->buttons) & (1U << bit)) == 0) continue;
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
            .code = button_codes[bit],
            .value = (buttons & (1U << bit)) != 0,
        };
    }
    int32_t dx = (int32_t)(int8_t)report[1];
    int32_t dy = -(int32_t)(int8_t)report[2];
    if (dx || dy)
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_MOUSE_MOTION,
            .x = dx,
            .y = dy,
        };
    if (count && usb_hid_emit(events, count) != 0) return;
    if (count && !state->mouse_event_logged) {
        state->mouse_event_logged = 1;
        usb_log("CherryUSB HID mouse input event delivered");
    }
    state->buttons = buttons;
}

static void usb_hid_release_state(usb_hid_input_state_t *state) {
    if (!state) return;
    os_linux_input_event_t events[256];
    uint32_t count = 0;
    for (uint32_t usage = 1; usage <= 0xE7U; ++usage) {
        uint32_t scan;
        if (!usb_hid_key_present(state->held_keys, (uint8_t)usage) ||
            !(scan = usb_hid_usage_to_scan((uint8_t)usage))) continue;
        events[count++] = (os_linux_input_event_t){
            .type = OS_LINUX_INPUT_EVENT_KEY,
            .code = scan,
            .value = 0,
        };
    }
    static const uint32_t button_codes[5] = {
        OS_LINUX_MOUSE_BUTTON_LEFT,
        OS_LINUX_MOUSE_BUTTON_RIGHT,
        OS_LINUX_MOUSE_BUTTON_MIDDLE,
        OS_LINUX_MOUSE_BUTTON_SIDE,
        OS_LINUX_MOUSE_BUTTON_EXTRA,
    };
    for (uint32_t bit = 0; bit < 5U; ++bit)
        if (state->buttons & (1U << bit))
            events[count++] = (os_linux_input_event_t){
                .type = OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
                .code = button_codes[bit],
                .value = 0,
            };
    for (uint32_t slot = 0; slot < OS_LINUX_TOUCH_MAX_CONTACTS; ++slot)
        if (state->touch_active[slot])
            events[count++] = (os_linux_input_event_t){
                .type = OS_LINUX_INPUT_EVENT_TOUCH,
                .code = slot,
                .value = (int32_t)OS_LINUX_TOUCH_PHASE_UP,
                .x = state->touch_x[slot],
                .y = state->touch_y[slot],
            };
    if (count) (void)usb_hid_emit_sequence(events, count);
    state->buttons = 0;
    memset(state->touch_active, 0, sizeof(state->touch_active));
    memset(state->touch_x, 0, sizeof(state->touch_x));
    memset(state->touch_y, 0, sizeof(state->touch_y));
    for (uint32_t i = 0; i < sizeof(state->held_keys); ++i)
        state->held_keys[i] = 0;
    for (uint32_t id = 0; id < 256U; ++id) {
        state->buttons_by_report_id[id] = 0;
        for (uint32_t i = 0; i < sizeof(state->keys_by_report_id[id]); ++i)
            state->keys_by_report_id[id][i] = 0;
    }
}

static void usb_hid_report_done(void *argument, int transferred) {
    usb_hid_input_state_t *state = argument;
    if (!state || !state->active || !state->hid) return;
    if (transferred > 0 &&
        (uint32_t)transferred <= USB_HID_REPORT_MAX) {
        if (state->mode == USB_HID_MODE_BOOT_KEYBOARD)
            usb_hid_keyboard_report(state, state->report,
                                    (uint32_t)transferred);
        else if (state->mode == USB_HID_MODE_BOOT_MOUSE)
            usb_hid_mouse_report(state, state->report,
                                 (uint32_t)transferred);
        else if (state->mode == USB_HID_MODE_REPORT) {
            if (state->has_keyboard || state->has_consumer)
                (void)usb_hid_keyboard_report_protocol(
                    state, state->report, (uint32_t)transferred);
            if (state->has_mouse)
                (void)usb_hid_mouse_report_protocol(
                    state, state->report, (uint32_t)transferred);
            if (state->has_touch)
                (void)usb_hid_touch_report_protocol(
                    state, state->report, (uint32_t)transferred);
        }
    }
    if (transferred < 0 && transferred != -USB_ERR_NAK) {
        state->active = 0;
        usb_hid_release_state(state);
        return;
    }
    usbh_int_urb_fill(&state->hid->intin_urb, state->hid->hport,
                      state->hid->intin, state->report,
                      state->hid->intin->wMaxPacketSize, 0,
                      usb_hid_report_done, state);
    if (usbh_submit_urb(&state->hid->intin_urb) < 0) {
        state->active = 0;
        usb_hid_release_state(state);
    }
}

static int usb_hid_enable_report_protocol(struct usbh_hid *hid,
                                           usb_hid_input_state_t *state,
                                           uint32_t packet_size,
                                           uint8_t expected_protocol) {
    if (!hid->report_size || hid->report_size > USB_HID_DESCRIPTOR_MAX)
        return -1;
    int descriptor_length = usbh_hid_get_report_descriptor(
        hid, usb_hid_descriptor, hid->report_size);
    if (descriptor_length != (int)hid->report_size ||
        usb_hid_parse_report_layout(state, usb_hid_descriptor,
                                    (uint32_t)descriptor_length,
                                    packet_size) != 0 ||
        (!state->has_keyboard && !state->has_consumer &&
         !state->has_mouse && !state->has_touch) ||
        (state->has_touch && !usb_hid_touch_layout_valid(state)))
        return -1;
    if ((expected_protocol == HID_PROTOCOL_KEYBOARD &&
         !state->has_keyboard) ||
        (expected_protocol == HID_PROTOCOL_MOUSE && !state->has_mouse))
        return -1;
    state->mode = USB_HID_MODE_REPORT;
    return 0;
}

void usbh_hid_run(struct usbh_hid *hid) {
    if (!hid || hid->minor >= CONFIG_USBHOST_MAX_HID_CLASS || !hid->intin)
        return;
    struct usb_interface_descriptor *intf =
        &hid->hport->config.intf[hid->intf].altsetting[0].intf_desc;
    if (hid->intin->wMaxPacketSize > USB_HID_REPORT_MAX) return;
    usb_hid_input_state_t *state = &usb_hid_input_states[hid->minor];
    *state = (usb_hid_input_state_t){0};
    state->hid = hid;
    if (intf->bInterfaceSubClass == HID_SUBCLASS_BOOTIF &&
        (hid->protocol == HID_PROTOCOL_KEYBOARD ||
         hid->protocol == HID_PROTOCOL_MOUSE)) {
        uint32_t minimum = hid->protocol == HID_PROTOCOL_KEYBOARD ? 8U : 3U;
        if (hid->intin->wMaxPacketSize < minimum) return;
        int report_mode =
            usbh_hid_set_protocol(hid, HID_PROTOCOL_REPORT) == 0 &&
            usb_hid_enable_report_protocol(hid, state,
                hid->intin->wMaxPacketSize, hid->protocol) == 0;
        if (!report_mode) {
            *state = (usb_hid_input_state_t){0};
            state->hid = hid;
            if (usbh_hid_set_protocol(hid, HID_PROTOCOL_BOOT) != 0)
                return;
            state->mode = hid->protocol == HID_PROTOCOL_KEYBOARD
                ? USB_HID_MODE_BOOT_KEYBOARD : USB_HID_MODE_BOOT_MOUSE;
        }
    } else if (intf->bInterfaceSubClass == HID_SUBCLASS_NONE &&
               hid->protocol == HID_PROTOCOL_NONE) {
        if (usb_hid_enable_report_protocol(
                hid, state, hid->intin->wMaxPacketSize,
                HID_PROTOCOL_NONE) != 0)
            return;
    } else {
        return;
    }
    state->active = 1;
    hid->user_data = state;
    usbh_int_urb_fill(&hid->intin_urb, hid->hport, hid->intin,
                      state->report, hid->intin->wMaxPacketSize, 0,
                      usb_hid_report_done, state);
    if (usbh_submit_urb(&hid->intin_urb) < 0) {
        state->active = 0;
        hid->user_data = NULL;
        return;
    }
    if (state->mode == USB_HID_MODE_BOOT_KEYBOARD || state->has_keyboard)
        usb_log("CherryUSB HID keyboard interface ready");
    if (state->has_consumer)
        usb_log("CherryUSB HID consumer-control interface ready");
    if (state->mode == USB_HID_MODE_BOOT_MOUSE || state->has_mouse)
        usb_log("CherryUSB HID mouse interface ready");
}

void usbh_hid_stop(struct usbh_hid *hid) {
    usb_hid_input_state_t *state = hid ? hid->user_data : NULL;
    if (!state || state->hid != hid) return;
    state->active = 0;
    usb_hid_release_state(state);
    hid->user_data = NULL;
    state->hid = NULL;
}

static _Noreturn void usb_service_exit(const char *reason, uint64_t detail) {
    if (usb_device_cap_valid)
        (void)syscall2(SYS_DEVICE_BUS_MASTER, USB_DEVICE_CAP, 0);
    if (reason) usb_log(reason);
    usb_log_value("CherryUSB service exit detail", detail);
    (void)syscall1(SYS_THREAD_EXIT, 0);
    for (;;) (void)syscall0(SYS_YIELD);
}

static uint64_t usb_host_session_for_port(struct usbh_hubport *hport);

/* CherryUSB frees raw_config_desc as soon as this configured callback
 * returns. Keep a bounded copy per session for libusb descriptor queries. */
static void usb_host_cache_configured_device(uint8_t busid,
                                             uint8_t hub_index,
                                             uint8_t hub_port) {
    if (busid != USB_BUS_ID) return;
    struct usbh_hubport *hport = usbh_find_hubport(busid, hub_index, hub_port);
    if (!hport || !hport->connected || !hport->raw_config_desc) return;
    uint32_t length = hport->config.config_desc.wTotalLength;
    if (!length || length > OS_USB_HOST_MAX_CONFIG_DESCRIPTOR) return;

    size_t flags = usb_osal_enter_critical_section();
    uint64_t session_id = usb_host_session_for_port(hport);
    for (uint32_t i = 0; session_id && i < USB_HOST_SESSION_MAX; ++i) {
        usb_host_session_t *session = &usb_host_sessions[i];
        if (!session->active || session->session_id != session_id) continue;
        memcpy(usb_host_config_cache[i], hport->raw_config_desc, length);
        session->config_length = (uint16_t)length;
        break;
    }
    usb_osal_leave_critical_section(flags);
}

static void usb_event_handler(uint8_t busid, uint8_t hub_index,
                              uint8_t hub_port, uint8_t interface_number,
                              uint8_t event) {
    (void)interface_number;
    switch (event) {
    case USBH_EVENT_DEVICE_CONNECTED:
        /* usbh_hub_events emits the detailed port/speed connection record. */
        break;
    case USBH_EVENT_DEVICE_DISCONNECTED:
    {
        size_t flags = usb_osal_enter_critical_section();
        for (uint32_t i = 0; i < USB_HOST_SESSION_MAX; ++i) {
            usb_host_session_t *session = &usb_host_sessions[i];
            if (!session->active || session->hub_index != hub_index ||
                session->hub_port != hub_port)
                continue;
            uint64_t old_session_id = session->session_id;
            session->active = 0U;
            session->config_length = 0U;
            memset(usb_host_config_cache[i], 0,
                   sizeof(usb_host_config_cache[i]));
            for (uint32_t claim_index = 0;
                 claim_index < OS_USB_HOST_MAX_CLAIMS; ++claim_index)
                if (usb_host_claims[claim_index].active &&
                    usb_host_claims[claim_index].session_id == old_session_id)
                    usb_host_claims[claim_index].active = 0U;
        }
        usb_osal_leave_critical_section(flags);
        usb_log("CherryUSB device disconnected");
        break;
    }
    case USBH_EVENT_DEVICE_CONFIGURED:
        usb_host_cache_configured_device(busid, hub_index, hub_port);
        break;
    case USBH_EVENT_INTERFACE_START:
        usb_log("CherryUSB interface started");
        break;
    case USBH_EVENT_INTERFACE_STOP:
        usb_log("CherryUSB interface stopped");
        break;
    default:
        break;
    }
}

static void usb_printer_job_worker(void *argument) {
    usb_printer_job_t *job = (usb_printer_job_t *)argument;
    size_t transferred = 0;
    int result = job && job->printer
        ? usbh_printer_write(job->printer, usb_printer_job_buffer,
                             job->length, 600000U, &transferred)
        : -1;
    __atomic_store_n(&job->transferred, transferred, __ATOMIC_RELAXED);
    __atomic_store_n(&job->result, result, __ATOMIC_RELAXED);
    __atomic_store_n(&job->done, 1U, __ATOMIC_RELEASE);
}

static void usb_printer_reply(uint64_t status, uint64_t transferred,
                              uint64_t printer_id) {
    ipc_msg_t reply = {0};
    reply.label = OS_PRINTER_REPLY_LABEL;
    reply.data[0] = status;
    reply.data[1] = transferred;
    reply.data[2] = printer_id;
    reply.cap_handle = -1;
    (void)syscall2(SYS_EP_REPLY, USB_PRINTER_SERVICE_ENDPOINT_CAP,
                   (uint64_t)(uintptr_t)&reply);
}

static void usb_host_reply(uint64_t status, uint64_t transferred,
                           uint64_t value) {
    ipc_msg_t reply = {0};
    reply.label = OS_USB_HOST_REPLY_LABEL;
    reply.data[0] = status;
    reply.data[1] = transferred;
    reply.data[2] = value;
    reply.cap_handle = -1;
    (void)syscall2(SYS_EP_REPLY, USB_PRINTER_SERVICE_ENDPOINT_CAP,
                   (uint64_t)(uintptr_t)&reply);
}

static uint64_t usb_host_session_for_port(struct usbh_hubport *hport) {
    if (!hport || !hport->connected || !hport->parent ||
        !hport->parent->index || !hport->port || !hport->dev_addr)
        return 0;
    uint8_t hub_index = hport->parent->index;
    uint8_t hub_port = hport->port;
    usb_host_session_t *free_slot = NULL;
    for (uint32_t i = 0; i < USB_HOST_SESSION_MAX; ++i) {
        usb_host_session_t *entry = &usb_host_sessions[i];
        if (entry->active && entry->hub_index == hub_index &&
            entry->hub_port == hub_port &&
            entry->device_address == hport->dev_addr)
            return entry->session_id;
        if (!entry->active && !free_slot) free_slot = entry;
    }
    if (!free_slot) return 0;
    uint64_t session_id = usb_host_next_session_id++;
    if (!session_id || session_id == UINT64_MAX) {
        usb_host_next_session_id = 2U;
        session_id = 1U;
    }
    *free_slot = (usb_host_session_t){
        .session_id = session_id,
        .hub_index = hub_index,
        .hub_port = hub_port,
        .device_address = hport->dev_addr,
        .active = 1U,
    };
    memset(usb_host_config_cache[(uint32_t)(free_slot - usb_host_sessions)],
           0, OS_USB_HOST_MAX_CONFIG_DESCRIPTOR);
    return session_id;
}

static struct usbh_hubport *usb_host_find_session(uint64_t session_id) {
    if (!session_id) return NULL;
    struct usbh_hubport *result = NULL;
    size_t flags = usb_osal_enter_critical_section();
    for (uint32_t i = 0; i < USB_HOST_SESSION_MAX; ++i) {
        usb_host_session_t *entry = &usb_host_sessions[i];
        if (!entry->active || entry->session_id != session_id) continue;
        struct usbh_hubport *hport = usbh_find_hubport(
            USB_BUS_ID, entry->hub_index, entry->hub_port);
        if (!hport || !hport->connected ||
            hport->dev_addr != entry->device_address) {
            entry->active = 0U;
            entry->config_length = 0U;
            memset(usb_host_config_cache[i], 0,
                   sizeof(usb_host_config_cache[i]));
            break;
        }
        result = hport;
        break;
    }
    usb_osal_leave_critical_section(flags);
    return result;
}

static void usb_host_snapshot_hub(
    struct usbh_hub *hub, os_usb_host_device_v1_t *records,
    uint32_t capacity, uint32_t *count) {
    if (!hub || !records || !count) return;
    uint8_t port_count = hub->nports;
    if (port_count > CONFIG_USBHOST_MAX_EHPORTS)
        port_count = CONFIG_USBHOST_MAX_EHPORTS;
    for (uint32_t i = 0; i < port_count; ++i) {
        struct usbh_hubport *hport = &hub->child[i];
        if (!hport->connected || !hport->dev_addr) continue;
        if (*count < capacity) {
            uint64_t session_id = usb_host_session_for_port(hport);
            if (session_id) {
                os_usb_host_device_v1_t *record = &records[*count];
                uint16_t config_length = 0;
                for (uint32_t session_index = 0;
                     session_index < USB_HOST_SESSION_MAX; ++session_index)
                    if (usb_host_sessions[session_index].active &&
                        usb_host_sessions[session_index].session_id ==
                            session_id) {
                        config_length =
                            usb_host_sessions[session_index].config_length;
                        break;
                    }
                memset(record, 0, sizeof(*record));
                record->session_id = session_id;
                record->vendor_id = hport->device_desc.idVendor;
                record->product_id = hport->device_desc.idProduct;
                record->bcd_device = hport->device_desc.bcdDevice;
                record->bus_number = USB_BUS_ID;
                record->device_address = hport->dev_addr;
                record->speed = hport->speed;
                record->hub_index = hub->index;
                record->hub_port = hport->port;
                record->device_class = hport->device_desc.bDeviceClass;
                record->device_subclass = hport->device_desc.bDeviceSubClass;
                record->device_protocol = hport->device_desc.bDeviceProtocol;
                record->configuration_count =
                    hport->device_desc.bNumConfigurations;
                record->config_descriptor_length = config_length;
                memcpy(record->device_descriptor, &hport->device_desc,
                       sizeof(hport->device_desc));
                ++*count;
            }
        }
        if (hport->self && hport->self->connected)
            usb_host_snapshot_hub(hport->self, records, capacity, count);
    }
}

static int usb_host_map_memobj(int32_t handle, uint64_t required_bytes,
                               uint32_t map_flags, uint64_t *mapped_bytes) {
    if (handle < 0 || !mapped_bytes) return -1;
    uint64_t pages = syscall1(SYS_MEMOBJ_GET_PAGES, (uint64_t)handle);
    if (!pages || pages == UINT64_MAX ||
        pages > OS_USB_HOST_MEMORY_QUOTA_PAGES ||
        required_bytes > pages * 4096U)
        return -1;
    if (syscall3(SYS_MEMOBJ_MAP, (uint64_t)handle,
                 USB_HOST_MEMOBJ_MAP_BASE, map_flags) != 0)
        return -1;
    *mapped_bytes = pages * 4096U;
    return 0;
}

static void usb_host_unmap_memobj(int32_t handle) {
    if (handle >= 0)
        (void)syscall3(SYS_MEMOBJ_UNMAP, (uint64_t)handle,
                       USB_HOST_MEMOBJ_MAP_BASE, 0);
}

static void usb_host_drop_memobj_cap(int32_t handle) {
    if (handle >= 0)
        (void)syscall2(SYS_CAP_REVOKE, (uint64_t)handle,
                       CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA);
}

static int usb_host_interface_is_claimable(struct usbh_hubport *hport,
                                           uint8_t interface_number) {
    if (!hport || !hport->connected ||
        interface_number >= hport->config.config_desc.bNumInterfaces ||
        hport->config.intf[interface_number].class_driver)
        return 0;
    return 1;
}

static int usb_host_claim_owned(uint64_t session_id, uint8_t interface_number,
                                uint64_t group_id) {
    int found = 0;
    size_t flags = usb_osal_enter_critical_section();
    for (uint32_t i = 0; i < OS_USB_HOST_MAX_CLAIMS; ++i) {
        const usb_host_claim_t *claim = &usb_host_claims[i];
        if (claim->active && claim->session_id == session_id &&
            claim->interface_number == interface_number &&
            claim->owner_group_id == group_id) {
            found = 1;
            break;
        }
    }
    usb_osal_leave_critical_section(flags);
    return found;
}

static uint64_t usb_host_claim_interface(uint64_t session_id,
                                         uint8_t interface_number,
                                         uint64_t group_id) {
    struct usbh_hubport *hport = usb_host_find_session(session_id);
    if (!group_id || !usb_host_interface_is_claimable(hport,
                                                       interface_number))
        return OS_USB_HOST_STATUS_NOT_SUPPORTED;
    size_t flags = usb_osal_enter_critical_section();
    usb_host_claim_t *free_slot = NULL;
    for (uint32_t i = 0; i < OS_USB_HOST_MAX_CLAIMS; ++i) {
        usb_host_claim_t *claim = &usb_host_claims[i];
        if (claim->active && claim->session_id == session_id &&
            claim->interface_number == interface_number) {
            uint64_t status = claim->owner_group_id == group_id
                ? OS_USB_HOST_STATUS_OK : OS_USB_HOST_STATUS_BUSY;
            usb_osal_leave_critical_section(flags);
            return status;
        }
        if (!claim->active && !free_slot) free_slot = claim;
    }
    if (!free_slot) {
        usb_osal_leave_critical_section(flags);
        return OS_USB_HOST_STATUS_BUSY;
    }
    *free_slot = (usb_host_claim_t){session_id, group_id,
                                    interface_number, 1U};
    usb_osal_leave_critical_section(flags);
    return OS_USB_HOST_STATUS_OK;
}

static uint64_t usb_host_release_interface(uint64_t session_id,
                                           uint8_t interface_number,
                                           uint64_t group_id) {
    if (!group_id) return OS_USB_HOST_STATUS_INVALID;
    size_t flags = usb_osal_enter_critical_section();
    for (uint32_t i = 0; i < OS_USB_HOST_MAX_CLAIMS; ++i) {
        usb_host_claim_t *claim = &usb_host_claims[i];
        if (!claim->active || claim->session_id != session_id ||
            claim->interface_number != interface_number)
            continue;
        if (claim->owner_group_id != group_id)
        {
            usb_osal_leave_critical_section(flags);
            return OS_USB_HOST_STATUS_INVALID;
        }
        claim->active = 0U;
        usb_osal_leave_critical_section(flags);
        return OS_USB_HOST_STATUS_OK;
    }
    usb_osal_leave_critical_section(flags);
    return OS_USB_HOST_STATUS_INVALID;
}

static int usb_host_find_endpoint(struct usbh_hubport *hport,
                                  uint8_t interface_number,
                                  uint8_t endpoint_address,
                                  uint8_t transfer_type,
                                  struct usb_endpoint_descriptor **endpoint) {
    if (!endpoint || !usb_host_interface_is_claimable(hport,
                                                       interface_number))
        return -1;
    struct usbh_interface *interface = &hport->config.intf[interface_number];
    if (!interface->altsetting_num) return -1;
    struct usbh_interface_altsetting *alt = &interface->altsetting[0];
    uint8_t endpoint_count = alt->intf_desc.bNumEndpoints;
    if (endpoint_count > CONFIG_USBHOST_MAX_ENDPOINTS)
        endpoint_count = CONFIG_USBHOST_MAX_ENDPOINTS;
    for (uint32_t i = 0; i < endpoint_count; ++i) {
        struct usb_endpoint_descriptor *candidate = &alt->ep[i].ep_desc;
        if (candidate->bEndpointAddress != endpoint_address ||
            (candidate->bmAttributes & 3U) != transfer_type)
            continue;
        *endpoint = candidate;
        return 0;
    }
    return -1;
}

static void usb_host_transfer_worker(void *argument) {
    usb_host_job_t *job = (usb_host_job_t *)argument;
    int result = -1;
    uint32_t transferred = 0;
    if (!job) return;
    struct usbh_hubport *hport = usb_host_find_session(job->session_id);
    if (job->operation == OS_USB_HOST_OP_CONTROL_READ) {
        if (hport && job->buffer_length >= sizeof(struct usb_setup_packet) &&
            job->buffer_length >= sizeof(struct usb_setup_packet) +
                                      job->setup.wLength) {
            result = usbh_control_transfer(
                hport, &job->setup,
                job->setup.wLength
                    ? &usb_host_transfer_buffer[
                          sizeof(struct usb_setup_packet)]
                    : NULL);
            if (result >= 0) transferred = (uint32_t)result;
        }
    } else if (job->operation == OS_USB_HOST_OP_TRANSFER && hport &&
               usb_host_claim_owned(job->session_id,
                                    (uint8_t)job->interface_number,
                                    job->owner_group_id)) {
        uint8_t type = (uint8_t)(job->endpoint_address >> 8);
        uint8_t endpoint_address = (uint8_t)job->endpoint_address;
        struct usb_endpoint_descriptor *endpoint = NULL;
        if (usb_host_find_endpoint(hport, (uint8_t)job->interface_number,
                                   endpoint_address, type, &endpoint) == 0 &&
            job->buffer_length <= USB_HOST_TRANSFER_BUFFER_MAX) {
            struct usbh_urb urb = {0};
            if (type == USB_ENDPOINT_TYPE_BULK) {
                usbh_bulk_urb_fill(&urb, hport, endpoint,
                                   usb_host_transfer_buffer,
                                   job->buffer_length, job->timeout_ms,
                                   NULL, NULL);
            } else {
                usbh_int_urb_fill(&urb, hport, endpoint,
                                  usb_host_transfer_buffer,
                                  job->buffer_length, job->timeout_ms,
                                  NULL, NULL);
            }
            result = usbh_submit_urb(&urb);
            if (result == 0) transferred = urb.actual_length;
        }
    }
    __atomic_store_n(&job->transferred, transferred, __ATOMIC_RELAXED);
    __atomic_store_n(&job->result, result, __ATOMIC_RELAXED);
    __atomic_store_n(&job->done, 1U, __ATOMIC_RELEASE);
}

static void usb_host_finish_job(void) {
    int32_t result = __atomic_load_n(&usb_host_job.result, __ATOMIC_RELAXED);
    uint32_t transferred = __atomic_load_n(&usb_host_job.transferred,
                                           __ATOMIC_RELAXED);
    uint64_t status = result >= 0 ? OS_USB_HOST_STATUS_OK
                                  : OS_USB_HOST_STATUS_IO_ERROR;
    if (usb_host_job.operation == OS_USB_HOST_OP_CONTROL_READ &&
        result >= 0 && (uint32_t)result > usb_host_job.setup.wLength)
        status = OS_USB_HOST_STATUS_IO_ERROR;
    if (usb_host_job.operation == OS_USB_HOST_OP_TRANSFER &&
        result >= 0 && transferred > usb_host_job.buffer_length)
        status = OS_USB_HOST_STATUS_IO_ERROR;
    if (status == OS_USB_HOST_STATUS_OK &&
        (usb_host_job.operation == OS_USB_HOST_OP_CONTROL_READ ||
         (usb_host_job.endpoint_address & 0x80U))) {
        uint64_t mapped_bytes = 0;
        if (usb_host_map_memobj(usb_host_job.memobj_handle,
                                usb_host_job.buffer_length,
                                MEMOBJ_MAP_WRITE, &mapped_bytes) != 0) {
            status = OS_USB_HOST_STATUS_IO_ERROR;
        } else {
            uint8_t *destination = (uint8_t *)(uintptr_t)
                USB_HOST_MEMOBJ_MAP_BASE;
            if (usb_host_job.operation == OS_USB_HOST_OP_CONTROL_READ) {
                memcpy(destination + sizeof(struct usb_setup_packet),
                       usb_host_transfer_buffer +
                           sizeof(struct usb_setup_packet),
                       usb_host_job.setup.wLength);
            } else {
                memcpy(destination, usb_host_transfer_buffer,
                       usb_host_job.buffer_length);
            }
            usb_host_unmap_memobj(usb_host_job.memobj_handle);
        }
    }
    usb_host_drop_memobj_cap(usb_host_job.memobj_handle);
    usb_host_job.active = 0U;
    usb_host_job.done = 0U;
    usb_host_reply(status, status == OS_USB_HOST_STATUS_OK ? transferred : 0,
                   usb_host_job.session_id);
}

static void usb_host_start_transfer(ipc_msg_t *request) {
    uint64_t packed = request->data[2];
    uint32_t interface_number = (uint32_t)(packed & 0xFFU);
    uint32_t endpoint_address = (uint32_t)((packed >> 8) & 0xFFU);
    uint32_t length = (uint32_t)((packed >> 16) & 0xFFFFU);
    uint32_t timeout_ms = (uint32_t)((packed >> 32) & 0xFFFFU);
    uint8_t endpoint_type = (uint8_t)((packed >> 48) & 0x03U);
    int32_t memobj_handle = request->cap_handle;
    struct usbh_hubport *hport = usb_host_find_session(request->data[1]);
    uint64_t status = OS_USB_HOST_STATUS_INVALID;
    if (request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != (CAP_READ | CAP_WRITE) ||
        memobj_handle < 0 || request->sender_group_id == 0 || !length ||
        length > OS_USB_HOST_MAX_TRANSFER_BYTES || !timeout_ms ||
        timeout_ms > OS_USB_HOST_MAX_TIMEOUT_MS ||
        (endpoint_type != USB_ENDPOINT_TYPE_BULK &&
         endpoint_type != USB_ENDPOINT_TYPE_INTERRUPT)) {
        status = length > OS_USB_HOST_MAX_TRANSFER_BYTES
            ? OS_USB_HOST_STATUS_TOO_LARGE : OS_USB_HOST_STATUS_INVALID;
        goto reject;
    }
    if (!hport) {
        status = OS_USB_HOST_STATUS_NO_DEVICE;
        goto reject;
    }
    if (!usb_host_claim_owned(request->data[1], (uint8_t)interface_number,
                              request->sender_group_id)) {
        status = OS_USB_HOST_STATUS_BUSY;
        goto reject;
    }
    struct usb_endpoint_descriptor *endpoint = NULL;
    if (usb_host_find_endpoint(hport, (uint8_t)interface_number,
                               (uint8_t)endpoint_address, endpoint_type,
                               &endpoint) != 0) {
        status = OS_USB_HOST_STATUS_NOT_SUPPORTED;
        goto reject;
    }
    uint64_t mapped_bytes = 0;
    if (usb_host_map_memobj(memobj_handle, length, 0, &mapped_bytes) != 0) {
        status = OS_USB_HOST_STATUS_TOO_LARGE;
        goto reject;
    }
    if (mapped_bytes < length) {
        usb_host_unmap_memobj(memobj_handle);
        status = OS_USB_HOST_STATUS_TOO_LARGE;
        goto reject;
    }
    memset(&usb_host_job, 0, sizeof(usb_host_job));
    usb_host_job.operation = OS_USB_HOST_OP_TRANSFER;
    usb_host_job.buffer_length = length;
    usb_host_job.timeout_ms = timeout_ms;
    usb_host_job.interface_number = interface_number;
    usb_host_job.endpoint_address =
        (endpoint_type << 8) | (uint8_t)endpoint_address;
    usb_host_job.session_id = request->data[1];
    usb_host_job.owner_group_id = request->sender_group_id;
    usb_host_job.memobj_handle = memobj_handle;
    if (endpoint_address & 0x80U)
        memset(usb_host_transfer_buffer, 0, length);
    else
        memcpy(usb_host_transfer_buffer,
               (const void *)(uintptr_t)USB_HOST_MEMOBJ_MAP_BASE, length);
    usb_host_unmap_memobj(memobj_handle);
    usb_host_job.active = 1U;
    if (!usb_osal_thread_create("usb-client-transfer", 0, 0,
                                usb_host_transfer_worker, &usb_host_job)) {
        usb_host_job.active = 0U;
        status = OS_USB_HOST_STATUS_BUSY;
        goto reject;
    }
    return;

reject:
    usb_host_drop_memobj_cap(memobj_handle);
    usb_host_reply(status, 0, request->data[1]);
}

static void usb_host_start_control_read(ipc_msg_t *request) {
    int32_t memobj_handle = request->cap_handle;
    uint64_t status = OS_USB_HOST_STATUS_INVALID;
    if (request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != (CAP_READ | CAP_WRITE) ||
        memobj_handle < 0 || !request->sender_group_id) goto reject;
    uint64_t mapped_bytes = 0;
    if (usb_host_map_memobj(memobj_handle,
                            sizeof(struct usb_setup_packet), 0,
                            &mapped_bytes) != 0) {
        status = OS_USB_HOST_STATUS_TOO_LARGE;
        goto reject;
    }
    struct usb_setup_packet setup;
    memcpy(&setup, (const void *)(uintptr_t)USB_HOST_MEMOBJ_MAP_BASE,
           sizeof(setup));
    usb_host_unmap_memobj(memobj_handle);
    if ((setup.bmRequestType & 0x80U) == 0 ||
        (setup.bmRequestType & 0x60U) != 0 ||
        (setup.bRequest != USB_REQUEST_GET_DESCRIPTOR &&
         setup.bRequest != USB_REQUEST_GET_STATUS) ||
        (setup.bRequest == USB_REQUEST_GET_STATUS && setup.wLength != 2U)) {
        status = OS_USB_HOST_STATUS_NOT_SUPPORTED;
        goto reject;
    }
    if (!usb_host_find_session(request->data[1])) {
        status = OS_USB_HOST_STATUS_NO_DEVICE;
        goto reject;
    }
    uint64_t required_bytes = sizeof(struct usb_setup_packet) +
                              setup.wLength;
    if (usb_host_map_memobj(memobj_handle, required_bytes, 0,
                            &mapped_bytes) != 0 ||
        mapped_bytes < required_bytes) {
        if (mapped_bytes) usb_host_unmap_memobj(memobj_handle);
        status = OS_USB_HOST_STATUS_TOO_LARGE;
        goto reject;
    }
    memcpy(usb_host_transfer_buffer,
           (const void *)(uintptr_t)USB_HOST_MEMOBJ_MAP_BASE,
           sizeof(struct usb_setup_packet));
    memset(usb_host_transfer_buffer + sizeof(struct usb_setup_packet), 0,
           setup.wLength);
    usb_host_unmap_memobj(memobj_handle);
    memset(&usb_host_job, 0, sizeof(usb_host_job));
    usb_host_job.operation = OS_USB_HOST_OP_CONTROL_READ;
    usb_host_job.buffer_length = (uint32_t)required_bytes;
    usb_host_job.setup = setup;
    usb_host_job.session_id = request->data[1];
    usb_host_job.memobj_handle = memobj_handle;
    usb_host_job.active = 1U;
    if (!usb_osal_thread_create("usb-client-control", 0, 0,
                                usb_host_transfer_worker, &usb_host_job)) {
        usb_host_job.active = 0U;
        status = OS_USB_HOST_STATUS_BUSY;
        goto reject;
    }
    return;

reject:
    usb_host_drop_memobj_cap(memobj_handle);
    usb_host_reply(status, 0, request->data[1]);
}

static void usb_host_service_request(ipc_msg_t *request) {
    if (!request) return;
    if (usb_host_job.active) {
        if (__atomic_load_n(&usb_host_job.done, __ATOMIC_ACQUIRE))
            usb_host_finish_job();
        return;
    }
    uint64_t status = OS_USB_HOST_STATUS_INVALID;
    uint64_t value = request->data[1];
    int32_t memobj_handle = request->cap_handle;
    if (request->label != OS_USB_HOST_REQUEST_LABEL ||
        request->reserved != 0 || request->sender_group_id == 0) {
        usb_host_drop_memobj_cap(memobj_handle);
        usb_host_reply(status, 0, value);
        return;
    }
    switch (request->data[0]) {
    case OS_USB_HOST_OP_ENUMERATE: {
        uint32_t capacity = (uint32_t)request->data[1];
        if (!capacity || capacity > OS_USB_HOST_MAX_DEVICES ||
            request->cap_flags != IPC_CAP_PRESENT ||
            request->cap_rights != CAP_WRITE || memobj_handle < 0) {
            usb_host_drop_memobj_cap(memobj_handle);
            usb_host_reply(OS_USB_HOST_STATUS_INVALID, 0, 0);
            return;
        }
        uint64_t required = (uint64_t)capacity *
                            sizeof(os_usb_host_device_v1_t);
        uint64_t mapped_bytes = 0;
        if (usb_host_map_memobj(memobj_handle, required, MEMOBJ_MAP_WRITE,
                                &mapped_bytes) != 0) {
            usb_host_drop_memobj_cap(memobj_handle);
            usb_host_reply(OS_USB_HOST_STATUS_TOO_LARGE, 0, 0);
            return;
        }
        os_usb_host_device_v1_t records[OS_USB_HOST_MAX_DEVICES];
        memset(records, 0, sizeof(records));
        uint32_t count = 0;
        size_t flags = usb_osal_enter_critical_section();
        usb_host_snapshot_hub(&g_usbhost_bus[USB_BUS_ID].hcd.roothub,
                              records, capacity, &count);
        usb_osal_leave_critical_section(flags);
        memcpy((void *)(uintptr_t)USB_HOST_MEMOBJ_MAP_BASE, records,
               (size_t)count * sizeof(records[0]));
        usb_host_unmap_memobj(memobj_handle);
        usb_host_drop_memobj_cap(memobj_handle);
        usb_host_reply(OS_USB_HOST_STATUS_OK,
                       count * sizeof(records[0]), count);
        return;
    }
    case OS_USB_HOST_OP_GET_CONFIG_DESCRIPTOR: {
        uint64_t session_id = request->data[1];
        uint64_t capacity = request->data[2];
        if (request->cap_flags != IPC_CAP_PRESENT ||
            request->cap_rights != CAP_WRITE || memobj_handle < 0 ||
            !capacity || capacity > OS_USB_HOST_MAX_CONFIG_DESCRIPTOR) {
            status = capacity > OS_USB_HOST_MAX_CONFIG_DESCRIPTOR
                ? OS_USB_HOST_STATUS_TOO_LARGE : OS_USB_HOST_STATUS_INVALID;
            break;
        }
        uint64_t mapped_bytes = 0;
        if (usb_host_map_memobj(memobj_handle, capacity,
                                MEMOBJ_MAP_WRITE, &mapped_bytes) != 0) {
            status = OS_USB_HOST_STATUS_TOO_LARGE;
            break;
        }
        uint32_t descriptor_length = 0;
        size_t flags = usb_osal_enter_critical_section();
        for (uint32_t i = 0; i < USB_HOST_SESSION_MAX; ++i) {
            usb_host_session_t *session = &usb_host_sessions[i];
            if (!session->active || session->session_id != session_id)
                continue;
            descriptor_length = session->config_length;
            if (descriptor_length && capacity >= descriptor_length &&
                mapped_bytes >= descriptor_length) {
                memcpy((void *)(uintptr_t)USB_HOST_MEMOBJ_MAP_BASE,
                       usb_host_config_cache[i], descriptor_length);
                status = OS_USB_HOST_STATUS_OK;
            } else if (descriptor_length) {
                status = OS_USB_HOST_STATUS_TOO_LARGE;
            } else {
                status = OS_USB_HOST_STATUS_NOT_SUPPORTED;
            }
            break;
        }
        if (status == OS_USB_HOST_STATUS_INVALID)
            status = OS_USB_HOST_STATUS_NO_DEVICE;
        usb_osal_leave_critical_section(flags);
        usb_host_unmap_memobj(memobj_handle);
        usb_host_drop_memobj_cap(memobj_handle);
        usb_host_reply(status,
                       status == OS_USB_HOST_STATUS_OK
                           ? descriptor_length : 0,
                       session_id);
        return;
    }
    case OS_USB_HOST_OP_CLAIM_INTERFACE:
        status = usb_host_claim_interface(
            request->data[1], (uint8_t)request->data[2],
            request->sender_group_id);
        break;
    case OS_USB_HOST_OP_RELEASE_INTERFACE:
        status = usb_host_release_interface(
            request->data[1], (uint8_t)request->data[2],
            request->sender_group_id);
        break;
    case OS_USB_HOST_OP_CONTROL_READ:
        usb_host_start_control_read(request);
        return;
    case OS_USB_HOST_OP_TRANSFER:
        usb_host_start_transfer(request);
        return;
    default:
        break;
    }
    usb_host_drop_memobj_cap(memobj_handle);
    usb_host_reply(status, 0, value);
}

static void usb_printer_drop_memobj_cap(int32_t handle) {
    if (handle >= 0)
        (void)syscall2(SYS_CAP_REVOKE, (uint64_t)handle,
                       USB_PRINTER_RECEIVED_CAP_RIGHTS);
}

static void usb_printer_service_poll(void) {
    if (usb_host_job.active) {
        if (__atomic_load_n(&usb_host_job.done, __ATOMIC_ACQUIRE))
            usb_host_finish_job();
        return;
    }
    if (usb_printer_job.active) {
        if (!__atomic_load_n(&usb_printer_job.done, __ATOMIC_ACQUIRE))
            return;
        int32_t result = __atomic_load_n(&usb_printer_job.result,
                                         __ATOMIC_RELAXED);
        uint64_t transferred = __atomic_load_n(
            &usb_printer_job.transferred, __ATOMIC_RELAXED);
        uint64_t printer_id = usb_printer_job.printer_id;
        uint64_t status = result == 0 ? OS_PRINTER_STATUS_OK
                                      : OS_PRINTER_STATUS_IO_ERROR;
        usbh_printer_release(usb_printer_job.printer);
        usb_printer_job.printer = NULL;
        usb_printer_job.active = 0U;
        usb_printer_job.done = 0U;
        usb_printer_reply(status, transferred, printer_id);
        return;
    }

    ipc_msg_t request = {0};
    uint64_t receive_status = syscall2(
        SYS_EP_TRY_RECV, USB_PRINTER_SERVICE_ENDPOINT_CAP,
        (uint64_t)(uintptr_t)&request);
    if ((int64_t)receive_status == -2) return;
    if (receive_status != 0)
        usb_service_exit("CherryUSB printer service endpoint failed",
                         receive_status);

    if (request.label == OS_USB_HOST_REQUEST_LABEL) {
        usb_host_service_request(&request);
        return;
    }

    uint64_t status = OS_PRINTER_STATUS_INVALID;
    uint64_t printer_id = request.data[1];
    int32_t memobj_handle = request.cap_handle;
    uint64_t length = request.data[2];
    int valid = request.label == OS_PRINTER_REQUEST_LABEL &&
        request.data[0] == OS_PRINTER_OP_SUBMIT_JOB &&
        request.reserved == 0 && request.sender_group_id != 0 &&
        request.cap_flags == IPC_CAP_PRESENT &&
        request.cap_rights == CAP_READ && memobj_handle >= 0 &&
        printer_id < CONFIG_USBHOST_MAX_PRINTER_CLASS && length != 0;
    struct usbh_printer *printer = NULL;
    if (!valid) {
        usb_printer_drop_memobj_cap(memobj_handle);
        usb_printer_reply(status, 0, printer_id);
        return;
    }
    if (length > OS_PRINTER_MAX_JOB_BYTES) {
        status = OS_PRINTER_STATUS_TOO_LARGE;
        goto reject_job;
    }
    printer = usbh_printer_acquire((uint8_t)printer_id);
    if (!printer) {
        status = OS_PRINTER_STATUS_NO_DEVICE;
        goto reject_job;
    }

    uint64_t pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                              (uint64_t)memobj_handle);
    if (!pages || pages == UINT64_MAX ||
        pages > OS_PRINTER_MEMORY_QUOTA_PAGES ||
        length > pages * 4096U) {
        status = OS_PRINTER_STATUS_TOO_LARGE;
        usbh_printer_release(printer);
        printer = NULL;
        goto reject_job;
    }
    if (syscall3(SYS_MEMOBJ_MAP, (uint64_t)memobj_handle,
                 USB_PRINTER_MEMOBJ_MAP_BASE, 0) != 0) {
        status = OS_PRINTER_STATUS_IO_ERROR;
        usbh_printer_release(printer);
        printer = NULL;
        goto reject_job;
    }
    memcpy(usb_printer_job_buffer,
           (const void *)(uintptr_t)USB_PRINTER_MEMOBJ_MAP_BASE,
           (size_t)length);
    if (syscall3(SYS_MEMOBJ_UNMAP, (uint64_t)memobj_handle,
                 USB_PRINTER_MEMOBJ_MAP_BASE, 0) != 0) {
        usb_service_exit("CherryUSB could not unmap submitted print job",
                         printer_id);
    }
    usb_printer_drop_memobj_cap(memobj_handle);

    usb_printer_job.printer = printer;
    usb_printer_job.printer_id = printer_id;
    usb_printer_job.length = (uint32_t)length;
    usb_printer_job.transferred = 0;
    usb_printer_job.result = 0;
    usb_printer_job.done = 0;
    usb_printer_job.active = 1U;
    if (!usb_osal_thread_create("usb-print-job", 0, 0,
                                usb_printer_job_worker,
                                &usb_printer_job)) {
        usb_printer_job.active = 0U;
        usb_printer_job.printer = NULL;
        usbh_printer_release(printer);
        status = OS_PRINTER_STATUS_BUSY;
        usb_printer_reply(status, 0, printer_id);
    }
    return;

reject_job:
    usb_printer_drop_memobj_cap(memobj_handle);
    usb_printer_reply(status, 0, printer_id);
}

_Noreturn void cherryusb_host_main(void) {
    usb_log("CherryUSB service entering main");
    kernel_device_info_t device_info = {0};
    if (driver_pci_get_info(USB_DEVICE_CAP, &device_info) != 0 ||
        device_info.class_code != 0x0C0320U) {
        usb_service_exit("CherryUSB rejected a non-EHCI PCI function",
                         device_info.class_code);
    }
    usb_device_cap_valid = 1;
    usb_log("CherryUSB PCI identity validated");

    const kernel_device_bar_info_t *bar = &device_info.bars[0];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) ||
        bar->size < DRIVER_MMIO_PAGE_SIZE) {
        usb_service_exit("CherryUSB EHCI BAR0 is not a usable MMIO page",
                         bar->flags);
    }
    if (driver_mmio_mapping_create(USB_MMIO_CAP, USB_MMIO_BASE, 0, 1,
                                   MMIO_MAP_WRITE, &usb_mmio) != 0) {
        usb_service_exit("CherryUSB could not map EHCI BAR0", bar->base);
    }
    usb_log("CherryUSB EHCI BAR mapped");

    if (cherryusb_ehci_dma_provider_init(
            &usb_dma_provider, USB_MEMORY_BROKER_CAP, USB_DEVICE_CAP,
            CHERRYUSB_EHCI_DMA_DEFAULT_BASE,
            CHERRYUSB_EHCI_DMA_DEFAULT_BYTES, 32U) != 0 ||
        cherryusb_ehci_dma_provider_register(
            &usb_dma_provider, USB_BUS_ID) != 0) {
        usb_service_exit("CherryUSB EHCI DMA provider setup failed", 0);
    }
    usb_log("CherryUSB EHCI DMA provider ready");

#if defined(__aarch64__)
    /* AArch64 manifests install a Device-derived, FDT-routed INTx cap. */
    usb_irq_cap = USB_IRQ_CAP_SLOT;
    if (usb_irq_cap >= CAP_HANDLE_LIMIT ||
        syscall2(SYS_IRQ_BIND, usb_irq_cap, USB_IRQ_ENDPOINT_CAP) != 0) {
        usb_service_exit("CherryUSB could not bind its EHCI INTx", usb_irq_cap);
    }
    usb_log("CherryUSB EHCI INTx bound");
#else
    usb_irq_cap = syscall1(SYS_IRQ_MSI, USB_DEVICE_CAP);
    int poll_ehci = usb_irq_cap == UINT64_MAX;
    if (!poll_ehci &&
        syscall2(SYS_IRQ_BIND, usb_irq_cap, USB_IRQ_ENDPOINT_CAP) != 0) {
        usb_service_exit("CherryUSB could not bind an EHCI MSI", usb_irq_cap);
    }
    /* Device acquisition masks PCI INTx and disables MSI/MSI-X. Controllers
     * without MSI can therefore be serviced by polling the EHCI status bits. */
    if (poll_ehci) usb_log("CherryUSB EHCI polling (MSI unavailable)");
#endif

    /* usbh_initialize creates the hub worker as its first OSAL child. The
     * one-shot transfer gives only that worker Device DMA and broker-write
     * rights; timer workers created later receive no hardware capabilities. */
    if (cherryusb_ring3_osal_grant_input_dma_to_next_thread(
            USB_DEVICE_CAP, USB_MEMORY_BROKER_CAP) != 0) {
        usb_service_exit("CherryUSB could not arm worker DMA delegation", 0);
    }
    usb_log("CherryUSB worker DMA authority armed");
    usb_hc_driver = ehci_hc_driver;
    usb_hc_driver.init = usb_hcd_init;
    usbh_register_hc_driver(USB_BUS_ID, &usb_hc_driver);
    usb_log("CherryUSB starting EHCI host core");
    if (usbh_initialize(USB_BUS_ID, (uintptr_t)USB_MMIO_BASE,
                        usb_event_handler) != 0) {
        usb_service_exit("CherryUSB host core initialization failed", 0);
    }

    usb_log("CherryUSB host core initialized");
    usb_log("CherryUSB EHCI service started");
    uint32_t irq_debug_count = 0;
    for (;;) {
        usb_printer_service_poll();
#if !defined(__aarch64__)
        if (poll_ehci) {
            int32_t status = __atomic_load_n(&usb_hcd_init_status,
                                              __ATOMIC_ACQUIRE);
            if (status != INT32_MIN && status != 0)
                usb_service_exit("CherryUSB EHCI controller initialization failed",
                                 (uint64_t)(int64_t)status);
            if (status == 0) usbh_ehci_irq_handler(USB_BUS_ID);
            (void)syscall1(SYS_SLEEP_TICKS, 1U);
            continue;
        }
#endif
        ipc_msg_t event = {0};
        uint64_t receive_status = syscall2(
            SYS_EP_TRY_RECV, USB_IRQ_ENDPOINT_CAP,
            (uint64_t)(uintptr_t)&event);
        if ((int64_t)receive_status == -2) {
            int32_t hcd_status = __atomic_load_n(
                &usb_hcd_init_status, __ATOMIC_ACQUIRE);
            if (hcd_status != INT32_MIN && hcd_status != 0)
                usb_service_exit("CherryUSB EHCI controller initialization failed",
                                 (uint64_t)(int64_t)hcd_status);
            (void)syscall0(SYS_YIELD);
            continue;
        }
        if (receive_status != 0) {
            usb_service_exit("CherryUSB IRQ endpoint receive failed",
                             receive_status);
        }
        if (irq_debug_count < 4U) {
            usb_log_value("CherryUSB received IRQ event", event.label);
            ++irq_debug_count;
        }
        usbh_ehci_irq_handler(USB_BUS_ID);
        if (syscall1(SYS_IRQ_ACK, usb_irq_cap) != 0)
            usb_service_exit("CherryUSB EHCI IRQ acknowledgement failed",
                             event.label);
    }
}
