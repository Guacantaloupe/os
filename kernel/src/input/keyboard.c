#include "keyboard.h"
#include "ps2_mouse.h"
#include "../sync.h"

#define KEYBOARD_QUEUE_CAPACITY 256U

static spinlock_t keyboard_lock = SPINLOCK_INIT;
static os_linux_input_event_t keyboard_queue[KEYBOARD_QUEUE_CAPACITY];
static uint32_t keyboard_head;
static uint32_t keyboard_tail;

static void
input_enqueue_locked(const os_linux_input_event_t *event)
{
	uint32_t next = (keyboard_head + 1U) % KEYBOARD_QUEUE_CAPACITY;
	if (next == keyboard_tail) {
		/* A lost release can leave a key or button stuck in user space. Drop
		 * the backlog as a unit and make consumers resynchronize their state. */
		keyboard_tail = keyboard_head;
		keyboard_queue[keyboard_head] = (os_linux_input_event_t){
			.type = OS_LINUX_INPUT_EVENT_STATE_RESET,
		};
		keyboard_head = (keyboard_head + 1U) % KEYBOARD_QUEUE_CAPACITY;
		next = (keyboard_head + 1U) % KEYBOARD_QUEUE_CAPACITY;
	}
	keyboard_queue[keyboard_head] = *event;
	keyboard_head = next;
	}

static void
input_enqueue(uint32_t type, uint32_t code, int value, int32_t x, int32_t y)
{
	os_linux_input_event_t event = {
		.type = type,
		.code = code,
		.value = value,
		.x = x,
		.y = y,
	};
	uint64_t flags = spin_lock_irqsave(&keyboard_lock);
	input_enqueue_locked(&event);
	spin_unlock_irqrestore(&keyboard_lock, flags);
}

static int
input_event_valid(const os_linux_input_event_t *event)
{
	if (!event || event->reserved)
		return 0;
	switch (event->type) {
	case OS_LINUX_INPUT_EVENT_KEY:
		return event->code != 0 && event->code <= 0xFFU &&
		       (event->code & 0x7FU) != 0 &&
		       (event->value == 0 || event->value == 1) &&
		       event->x == 0 && event->y == 0;
	case OS_LINUX_INPUT_EVENT_MOUSE_MOTION:
		return !event->code && !event->value &&
		       event->x >= -4096 && event->x <= 4096 &&
		       event->y >= -4096 && event->y <= 4096;
	case OS_LINUX_INPUT_EVENT_MOUSE_BUTTON:
		return event->code >= OS_LINUX_MOUSE_BUTTON_LEFT &&
		       event->code <= OS_LINUX_MOUSE_BUTTON_EXTRA &&
		       (event->value == 0 || event->value == 1) &&
		       event->x == 0 && event->y == 0;
	case OS_LINUX_INPUT_EVENT_MOUSE_AXIS:
		return event->code <= OS_LINUX_MOUSE_AXIS_HORIZONTAL &&
		       event->value >= -16 && event->value <= 16 &&
		       event->x == 0 && event->y == 0;
	case OS_LINUX_INPUT_EVENT_TOUCH:
		return event->code < OS_LINUX_TOUCH_MAX_CONTACTS &&
		       event->value >= (int32_t)OS_LINUX_TOUCH_PHASE_UP &&
		       event->value <= (int32_t)OS_LINUX_TOUCH_PHASE_MOTION &&
		       event->x >= 0 &&
		       event->x <= (int32_t)OS_LINUX_TOUCH_COORD_MAX &&
		       event->y >= 0 &&
		       event->y <= (int32_t)OS_LINUX_TOUCH_COORD_MAX;
	case OS_LINUX_INPUT_EVENT_STATE_RESET:
		return !event->code && !event->value && !event->x && !event->y;
	default:
		return 0;
	}
}

int
keyboard_inject_events(const os_linux_input_event_t *events, size_t count)
{
	uint64_t flags;
	if (!events || !count || count > 32U)
		return -1;
	for (size_t i = 0; i < count; ++i)
		if (!input_event_valid(&events[i]))
			return -1;
	flags = spin_lock_irqsave(&keyboard_lock);
	for (size_t i = 0; i < count; ++i)
		input_enqueue_locked(&events[i]);
	spin_unlock_irqrestore(&keyboard_lock, flags);
	return 0;
}

#if defined(__x86_64__)
#include "../io.h"

#define KEYBOARD_POLL_BUDGET 32U
#define KEYBOARD_CONTROLLER_WAIT_BUDGET 100000U

static uint8_t keyboard_extended;
static uint8_t keyboard_pause_bytes;
static uint8_t mouse_packet[4];
static uint8_t mouse_packet_bytes;
static uint8_t mouse_packet_length = 3;
static uint8_t mouse_extra_button_mode;
static uint8_t mouse_buttons;
static uint8_t mouse_enabled;

static void keyboard_consume_byte(uint8_t byte);

static int
keyboard_wait_input_empty(void)
{
	for (uint32_t budget = 0; budget < KEYBOARD_CONTROLLER_WAIT_BUDGET;
	     ++budget) {
		uint8_t status = inb(0x64);
		if (status == 0xFF)
			return -1;
		if (!(status & 0x02U))
			return 0;
		cpu_pause();
	}
	return -1;
}

static int
keyboard_controller_command(uint8_t command)
{
	if (keyboard_wait_input_empty() != 0)
		return -1;
	outb(0x64, command);
	return 0;
}

static int
mouse_send_byte(uint8_t value)
{
	for (uint32_t attempt = 0; attempt < 3U; ++attempt) {
		if (keyboard_controller_command(0xD4) != 0 ||
		    keyboard_wait_input_empty() != 0)
			return -1;
		outb(0x60, value);
		int resend = 0;
		for (uint32_t budget = 0;
		     budget < KEYBOARD_CONTROLLER_WAIT_BUDGET; ++budget) {
			uint8_t status = inb(0x64);
			if (status == 0xFF)
				return -1;
			if (!(status & 0x01U)) {
				cpu_pause();
				continue;
			}
			uint8_t response = inb(0x60);
			if (status & 0xC0U) {
				if (status & 0x20U)
					mouse_packet_bytes = 0;
				else {
					keyboard_extended = 0;
					keyboard_pause_bytes = 0;
				}
				continue;
			}
			if (!(status & 0x20U)) {
				keyboard_consume_byte(response);
				continue;
			}
			if (response == 0xFAU)
				return 0;
			if (response == 0xFEU) {
				resend = 1;
				break;
			}
			return -1;
		}
		if (!resend)
			return -1;
	}
	return -1;
}

static int
mouse_read_response(uint8_t *response)
{
	if (!response)
		return -1;
	for (uint32_t budget = 0;
	     budget < KEYBOARD_CONTROLLER_WAIT_BUDGET; ++budget) {
		uint8_t status = inb(0x64);
		if (status == 0xFF)
			return -1;
		if (!(status & 0x01U)) {
			cpu_pause();
			continue;
		}
		uint8_t value = inb(0x60);
		if (status & 0xC0U) {
			if (status & 0x20U)
				mouse_packet_bytes = 0;
			else {
				keyboard_extended = 0;
				keyboard_pause_bytes = 0;
			}
			continue;
		}
		if (!(status & 0x20U)) {
			keyboard_consume_byte(value);
			continue;
		}
		*response = value;
		return 0;
	}
	return -1;
}

static int
mouse_set_sample_rates(uint8_t first, uint8_t second, uint8_t third)
{
	return mouse_send_byte(0xF3U) == 0 && mouse_send_byte(first) == 0 &&
	       mouse_send_byte(0xF3U) == 0 && mouse_send_byte(second) == 0 &&
	       mouse_send_byte(0xF3U) == 0 && mouse_send_byte(third) == 0
		   ? 0 : -1;
}

static int
mouse_identify(uint8_t *device_id)
{
	return device_id && mouse_send_byte(0xF2U) == 0 &&
	       mouse_read_response(device_id) == 0 ? 0 : -1;
}

static int
mouse_enable_streaming(void)
{
	uint8_t device_id = 0;
	mouse_packet_length = 3;
	mouse_extra_button_mode = 0;
	if (mouse_send_byte(0xF5U) == 0 && /* Disable reporting while probing. */
	    mouse_set_sample_rates(200U, 100U, 80U) == 0 &&
	    mouse_identify(&device_id) == 0 &&
	    (device_id == 3U || device_id == 4U)) {
		mouse_packet_length = 4;
		mouse_extra_button_mode = device_id == 4U;
		/* IntelliMouse Explorer advertises ID 3 after the wheel probe. A
		 * second sample-rate sequence enables its two side buttons (ID 4). */
		if (device_id == 3U &&
		    mouse_set_sample_rates(200U, 200U, 80U) == 0 &&
		    mouse_identify(&device_id) == 0 && device_id == 4U)
			mouse_extra_button_mode = 1;
	}
	if (mouse_send_byte(0xF4U) != 0) /* Enable streaming. */
		return -1;
	return 0;
}

static void
mouse_consume_byte(uint8_t byte)
{
	if (!mouse_enabled)
		return;
	if (mouse_packet_bytes == 0) {
		if (!(byte & 0x08U))
			return;
		mouse_packet[0] = byte;
		mouse_packet_bytes = 1;
		return;
	}
	mouse_packet[mouse_packet_bytes++] = byte;
	if (mouse_packet_bytes < mouse_packet_length)
		return;
	mouse_packet_bytes = 0;
	uint8_t flags = mouse_packet[0];
	uint8_t buttons = flags & 0x07U;
	static const uint8_t button_codes[5] = {
		OS_LINUX_MOUSE_BUTTON_LEFT,
		OS_LINUX_MOUSE_BUTTON_RIGHT,
		OS_LINUX_MOUSE_BUTTON_MIDDLE,
		OS_LINUX_MOUSE_BUTTON_SIDE,
		OS_LINUX_MOUSE_BUTTON_EXTRA,
	};
	if (mouse_extra_button_mode && mouse_packet_length == 4U) {
		if (mouse_packet[3] & 0x10U) buttons |= 1U << 3;
		if (mouse_packet[3] & 0x20U) buttons |= 1U << 4;
	}
	/* Deliver movement before a button transition in the same packet so
	 * hit testing uses the position at which the button changed. */
	{
        int32_t dx = ps2_mouse_axis_delta(mouse_packet[1], flags, 0x10U, 0x40U);
        int32_t dy = -ps2_mouse_axis_delta(mouse_packet[2], flags, 0x20U, 0x80U);
		if (dx || dy)
			input_enqueue(OS_LINUX_INPUT_EVENT_MOUSE_MOTION,
			              0, 0, dx, dy);
	}
	for (uint32_t i = 0; i < 5; ++i) {
		uint8_t bit = (uint8_t)(1U << i);
		if ((buttons ^ mouse_buttons) & bit)
			input_enqueue(OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
			             button_codes[i], (buttons & bit) != 0, 0, 0);
	}
	mouse_buttons = buttons;
	if (mouse_packet_length == 4U) {
		uint8_t wheel_packet = mouse_packet[3];
		uint32_t axis = OS_LINUX_MOUSE_AXIS_VERTICAL;
		int32_t wheel;
		if (mouse_extra_button_mode &&
		    (wheel_packet & 0xC0U) == 0x80U) {
			wheel = wheel_packet & 0x3FU;
			if (wheel & 0x20) wheel -= 0x40;
		} else if (mouse_extra_button_mode &&
		           (wheel_packet & 0xC0U) == 0x40U) {
			axis = OS_LINUX_MOUSE_AXIS_HORIZONTAL;
			wheel = wheel_packet & 0x3FU;
			if (wheel & 0x20) wheel -= 0x40;
		} else {
			wheel = wheel_packet & 0x0FU;
			if (wheel & 0x08) wheel -= 16;
		}
		if (wheel)
			input_enqueue(OS_LINUX_INPUT_EVENT_MOUSE_AXIS,
			              axis, -wheel, 0, 0);
	}
}

static void
keyboard_consume_byte(uint8_t byte)
{
	uint8_t code;
	int down;
	if (keyboard_pause_bytes) {
		--keyboard_pause_bytes;
		return;
	}
	if (byte == 0xE1U) {
		keyboard_extended = 0;
		keyboard_pause_bytes = 5;
		return;
	}
	if (byte == 0xE0U) {
		keyboard_extended = 1;
		return;
	}
	code = byte & 0x7FU;
	down = (byte & 0x80U) == 0;
	if (code != 0)
		input_enqueue(OS_LINUX_INPUT_EVENT_KEY,
		             (uint32_t)code |
		             (keyboard_extended ? OS_LINUX_INPUT_KEY_EXTENDED : 0),
		             down, 0, 0);
	keyboard_extended = 0;
}

int
keyboard_init(void)
{
	uint8_t status = inb(0x64);
	uint8_t command_byte;
	uint32_t budget;

	mouse_enabled = 0;
	mouse_packet_bytes = 0;
	mouse_packet_length = 3;
	mouse_extra_button_mode = 0;
	mouse_buttons = 0;
	if (status == 0xFF)
		return -1;
	if (keyboard_controller_command(0xAD) != 0 ||
	    keyboard_controller_command(0xA7) != 0)
		goto failed;
	for (budget = 0; budget < KEYBOARD_CONTROLLER_WAIT_BUDGET; ++budget) {
		status = inb(0x64);
		if (status == 0xFF)
			goto failed;
		if (!(status & 0x01U))
			break;
		(void)inb(0x60);
	}
	if (budget == KEYBOARD_CONTROLLER_WAIT_BUDGET ||
	    keyboard_controller_command(0x20) != 0)
		goto failed;
	for (budget = 0; budget < KEYBOARD_CONTROLLER_WAIT_BUDGET; ++budget) {
		status = inb(0x64);
		if (status == 0xFF)
			goto failed;
		if (status & 0x01U)
			break;
		cpu_pause();
	}
	if (budget == KEYBOARD_CONTROLLER_WAIT_BUDGET)
		goto failed;
	command_byte = inb(0x60);
	/* Poll the controller, enable set-2 to set-1 translation, and make sure
	 * the keyboard interface is enabled. */
	command_byte = (uint8_t)((command_byte | 0x40U) & ~0x33U);
	if (keyboard_controller_command(0x60) != 0 ||
	    keyboard_wait_input_empty() != 0)
		goto failed;
	outb(0x60, command_byte);
	if (keyboard_controller_command(0xAE) != 0)
		goto failed;
	if (keyboard_controller_command(0xA8) == 0 &&
	    mouse_enable_streaming() == 0) {
		mouse_enabled = 1;
	} else {
		(void)keyboard_controller_command(0xA7);
	}
	return 0;

failed:
	/* Best effort: don't leave a usable keyboard port disabled after a
	 * partial controller setup. */
	(void)keyboard_controller_command(0xAE);
	(void)keyboard_controller_command(0xA7);
	return -1;
}

void
keyboard_poll(void)
{
	for (uint32_t budget = 0; budget < KEYBOARD_POLL_BUDGET; ++budget) {
		uint8_t status = inb(0x64);
		uint8_t byte;

		if (status == 0xFF || !(status & 0x01U))
			break;
		byte = inb(0x60);
		if (status & 0xC0U) {
			if (status & 0x20U)
				mouse_packet_bytes = 0;
			else {
				keyboard_extended = 0;
				keyboard_pause_bytes = 0;
			}
			continue; /* controller timeout/parity error */
		}
		if (status & 0x20U) {
			mouse_consume_byte(byte);
			continue;
		}
		keyboard_consume_byte(byte);
	}
}

#else
#include "../serial.h"
#include "../kprintf.h"

static uint8_t serial_mouse_mode;
static uint8_t aux_serial_mouse_mode;
static uint8_t serial_mouse_packet[3];
static uint8_t serial_mouse_packet_bytes;
static uint8_t serial_mouse_buttons;
static uint8_t aux_mouse_rx_reported;
static uint8_t serial_escape_state;
static uint8_t serial_escape_idle_polls;
static uint8_t serial_csi_bytes[8];
static uint8_t serial_csi_length;

static int
serial_ascii_key(uint8_t ch, uint8_t *scan, int *shift)
{
	static const char letters[] = "qwertyuiopasdfghjklzxcvbnm";
	static const uint8_t letter_scans[] = {
		0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
		0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
		0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32,
	};
	static const char digits[] = "1234567890";
	static const uint8_t digit_scans[] = {
		0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
	};
	*shift = 0;
	if (ch >= 'A' && ch <= 'Z') {
		ch = (uint8_t)(ch - 'A' + 'a');
		*shift = 1;
	}
	for (size_t i = 0; i < sizeof(letters) - 1U; ++i) {
		if ((uint8_t)letters[i] == ch) {
			*scan = letter_scans[i];
			return 1;
		}
	}
	for (size_t i = 0; i < sizeof(digits) - 1U; ++i) {
		if ((uint8_t)digits[i] == ch) {
			*scan = digit_scans[i];
			return 1;
		}
	}
	switch (ch) {
	case ' ': *scan = 0x39; return 1;
	case '\t': *scan = 0x0F; return 1;
	case '\r': case '\n': *scan = 0x1C; return 1;
	case '\b': case 0x7F: *scan = 0x0E; return 1;
	case 0x1B: *scan = 0x01; return 1;
	case '-': *scan = 0x0C; return 1;
	case '_': *scan = 0x0C; *shift = 1; return 1;
	case '=': *scan = 0x0D; return 1;
	case '+': *scan = 0x0D; *shift = 1; return 1;
	case '[': *scan = 0x1A; return 1;
	case '{': *scan = 0x1A; *shift = 1; return 1;
	case ']': *scan = 0x1B; return 1;
	case '}': *scan = 0x1B; *shift = 1; return 1;
	case ';': *scan = 0x27; return 1;
	case ':': *scan = 0x27; *shift = 1; return 1;
	case '\'': *scan = 0x28; return 1;
	case '"': *scan = 0x28; *shift = 1; return 1;
	case '`': *scan = 0x29; return 1;
	case '~': *scan = 0x29; *shift = 1; return 1;
	case '\\': *scan = 0x2B; return 1;
	case '|': *scan = 0x2B; *shift = 1; return 1;
	case ',': *scan = 0x33; return 1;
	case '<': *scan = 0x33; *shift = 1; return 1;
	case '.': *scan = 0x34; return 1;
	case '>': *scan = 0x34; *shift = 1; return 1;
	case '/': *scan = 0x35; return 1;
	case '?': *scan = 0x35; *shift = 1; return 1;
	case '!': *scan = 0x02; *shift = 1; return 1;
	case '@': *scan = 0x03; *shift = 1; return 1;
	case '#': *scan = 0x04; *shift = 1; return 1;
	case '$': *scan = 0x05; *shift = 1; return 1;
	case '%': *scan = 0x06; *shift = 1; return 1;
	case '^': *scan = 0x07; *shift = 1; return 1;
	case '&': *scan = 0x08; *shift = 1; return 1;
	case '*': *scan = 0x09; *shift = 1; return 1;
	case '(': *scan = 0x0A; *shift = 1; return 1;
	case ')': *scan = 0x0B; *shift = 1; return 1;
	default: return 0;
	}
}

static void
serial_emit_scan(uint8_t scan, int extended, int shift)
{
	uint32_t code = (uint32_t)scan |
		(extended ? OS_LINUX_INPUT_KEY_EXTENDED : 0U);
	if (shift)
		input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x2A, 1, 0, 0);
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, code, 1, 0, 0);
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, code, 0, 0, 0);
	if (shift)
		input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x2A, 0, 0, 0);
}

static void
serial_emit_alt_scan(uint8_t scan, int extended, int shift)
{
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x38, 1, 0, 0);
	serial_emit_scan(scan, extended, shift);
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x38, 0, 0, 0);
}

static void
serial_emit_ascii(uint8_t ch)
{
	uint8_t scan;
	int shift;
	if (serial_ascii_key(ch, &scan, &shift))
		serial_emit_scan(scan, 0, shift);
}

static void
serial_emit_alt_ascii(uint8_t ch)
{
	uint8_t scan;
	int shift;
	if (!serial_ascii_key(ch, &scan, &shift))
		return;
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x38, 1, 0, 0);
	serial_emit_scan(scan, 0, shift);
	input_enqueue(OS_LINUX_INPUT_EVENT_KEY, 0x38, 0, 0, 0);
}

static void
serial_emit_csi_key(uint8_t final)
{
	uint8_t scan;
	switch (final) {
	case 'A': scan = 0x48; break; /* Up */
	case 'B': scan = 0x50; break; /* Down */
	case 'C': scan = 0x4D; break; /* Right */
	case 'D': scan = 0x4B; break; /* Left */
	case 'H': scan = 0x47; break; /* Home */
	case 'F': scan = 0x4F; break; /* End */
	default: return;
	}
	serial_emit_scan(scan, 1, 0);
}

static void
serial_emit_csi_sequence(void)
{
	if (!serial_csi_length)
		return;
	uint8_t final = serial_csi_bytes[serial_csi_length - 1U];
	if (serial_csi_length == 1U) {
		serial_emit_csi_key(final);
		return;
	}
	int function_key = final >= 'P' && final <= 'S';
	if (final != '~' && !function_key)
		return;

	size_t index = 0;
	uint32_t sequence = 0;
	while (index + 1U < serial_csi_length &&
	       serial_csi_bytes[index] >= '0' &&
	       serial_csi_bytes[index] <= '9') {
		sequence = sequence * 10U +
			(uint32_t)(serial_csi_bytes[index] - '0');
		if (sequence > 999U)
			return;
		++index;
	}
	uint32_t modifier = 1U;
	if (index + 1U < serial_csi_length && serial_csi_bytes[index] == ';') {
		++index;
		modifier = 0;
		while (index + 1U < serial_csi_length &&
		       serial_csi_bytes[index] >= '0' &&
		       serial_csi_bytes[index] <= '9') {
			modifier = modifier * 10U +
				(uint32_t)(serial_csi_bytes[index] - '0');
			if (modifier > 9U)
				return;
			++index;
		}
	}
	if (index != serial_csi_length - 1U)
		return;

	uint8_t scan;
	if (function_key) {
		/* xterm encodes modified F1-F4 as CSI 1;modifier P through S. */
		if (sequence != 1U)
			return;
		scan = (uint8_t)(0x3B + final - 'P');
	} else {
		switch (sequence) {
		case 11U: scan = 0x3B; break; /* F1 */
		case 12U: scan = 0x3C; break; /* F2 */
		case 13U: scan = 0x3D; break; /* F3 */
		case 14U: scan = 0x3E; break; /* F4 */
		case 15U: scan = 0x3F; break; /* F5 */
		case 17U: scan = 0x40; break; /* F6 */
		case 18U: scan = 0x41; break; /* F7 */
		case 19U: scan = 0x42; break; /* F8 */
		case 20U: scan = 0x43; break; /* F9 */
		case 21U: scan = 0x44; break; /* F10 */
		case 23U: scan = 0x57; break; /* F11 */
		case 24U: scan = 0x58; break; /* F12 */
		default: return;
		}
	}
	int shift = modifier == 2U || modifier == 4U;
	int alt = modifier == 3U || modifier == 4U;
	if (alt)
		serial_emit_alt_scan(scan, 0, shift);
	else
		serial_emit_scan(scan, 0, shift);
}

static uint8_t serial_last_was_cr;

static void
serial_mouse_consume_byte(uint8_t byte)
{
	if (!serial_mouse_packet_bytes) {
		/* Microsoft serial mouse packets begin with 01xxxxxx. */
		if ((byte & 0xC0U) == 0x40U) {
			serial_mouse_packet[0] = byte;
			serial_mouse_packet_bytes = 1;
		}
		return;
	}
	if (byte & 0xC0U) {
		/* A new packet marker also recovers from a truncated packet. */
		serial_mouse_packet[0] =
			(byte & 0xC0U) == 0x40U ? byte : 0;
		serial_mouse_packet_bytes = serial_mouse_packet[0] ? 1U : 0U;
		return;
	}
	serial_mouse_packet[serial_mouse_packet_bytes++] = byte;
	if (serial_mouse_packet_bytes < 3U)
		return;

	uint8_t header = serial_mouse_packet[0];
	uint8_t buttons = (uint8_t)(((header & 0x20U) ? 1U : 0U) |
		((header & 0x10U) ? 2U : 0U));
	int32_t dx = (int32_t)(int8_t)(((header & 0x03U) << 6) |
	                               serial_mouse_packet[1]);
	int32_t dy = (int32_t)(int8_t)(((header & 0x0CU) << 4) |
	                               serial_mouse_packet[2]);
	static const uint8_t button_codes[2] = {
		OS_LINUX_MOUSE_BUTTON_LEFT,
		OS_LINUX_MOUSE_BUTTON_RIGHT,
	};
	for (uint32_t i = 0; i < 2U; ++i) {
		uint8_t bit = (uint8_t)(1U << i);
		if ((buttons ^ serial_mouse_buttons) & bit)
			input_enqueue(OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
			              button_codes[i], (buttons & bit) != 0, 0, 0);
	}
	serial_mouse_buttons = buttons;
	if (dx || dy)
		input_enqueue(OS_LINUX_INPUT_EVENT_MOUSE_MOTION, 0, 0, dx, dy);
	serial_mouse_packet_bytes = 0;
}

int
keyboard_init(void)
{
	serial_mouse_mode = 0;
	aux_serial_mouse_mode = 0;
	serial_mouse_packet_bytes = 0;
	serial_mouse_buttons = 0;
	aux_mouse_rx_reported = 0;
	serial_escape_state = 0;
	serial_escape_idle_polls = 0;
	serial_csi_length = 0;
	serial_last_was_cr = 0;
	return 0; /* PL011 receive polling is configured by serial_init(). */
}

void
keyboard_set_serial_mouse_mode(int enabled)
{
	serial_mouse_mode = enabled != 0;
	serial_mouse_packet_bytes = 0;
	serial_mouse_buttons = 0;
	serial_escape_state = 0;
	serial_escape_idle_polls = 0;
	serial_csi_length = 0;
}

void
keyboard_set_aux_serial_mouse_mode(int enabled)
{
	aux_serial_mouse_mode = enabled != 0;
	serial_mouse_packet_bytes = 0;
	serial_mouse_buttons = 0;
	aux_mouse_rx_reported = 0;
}

void
keyboard_poll(void)
{
	int received_any = 0;
	for (uint32_t budget = 0; budget < 32U; ++budget) {
		char input;
		if (!serial_try_getc(&input)) break;
		received_any = 1;
		if (serial_mouse_mode) {
			serial_mouse_consume_byte((uint8_t)input);
			continue;
		}
		uint8_t byte = (uint8_t)input;
		if (!serial_escape_state && byte == '\n' && serial_last_was_cr) {
			serial_last_was_cr = 0;
			continue;
		}
		serial_last_was_cr = byte == '\r';
		if (!serial_escape_state) {
			if (byte == 0x1B) {
				serial_escape_state = 1;
				serial_escape_idle_polls = 0;
			} else {
				serial_emit_ascii(byte);
			}
		} else if (serial_escape_state == 1U) {
			if (byte == '[') {
				serial_escape_state = 2;
				serial_csi_length = 0;
				serial_escape_idle_polls = 0;
			} else if (byte == 0x1B) {
				serial_emit_scan(0x01, 0, 0);
				serial_escape_idle_polls = 0;
			} else {
				serial_emit_alt_ascii(byte);
				serial_escape_state = 0;
				serial_escape_idle_polls = 0;
			}
		} else {
			if (serial_csi_length >= sizeof(serial_csi_bytes)) {
				serial_escape_state = 0;
				serial_csi_length = 0;
				continue;
			}
			serial_csi_bytes[serial_csi_length++] = byte;
			if (byte >= 0x40U && byte <= 0x7EU) {
				serial_emit_csi_sequence();
				serial_escape_state = 0;
				serial_csi_length = 0;
				serial_escape_idle_polls = 0;
			} else if (byte < 0x30U || byte > 0x3FU) {
				serial_escape_state = 0;
				serial_csi_length = 0;
				serial_escape_idle_polls = 0;
			}
		}
	}
	/* A second, FDT-described PL011 can carry a DMA-free serial mouse stream
	 * while the primary UART remains available for keyboard input/console. */
	if (aux_serial_mouse_mode) {
		for (uint32_t budget = 0; budget < 32U; ++budget) {
			char input;
			if (!serial_aux_try_getc(&input)) break;
			if (!aux_mouse_rx_reported) {
				kprintf("input: auxiliary PL011 received mouse data\n");
				aux_mouse_rx_reported = 1;
			}
			serial_mouse_consume_byte((uint8_t)input);
		}
	}
	if (serial_escape_state && !received_any &&
	    ++serial_escape_idle_polls >= 5U) {
		serial_emit_scan(0x01, 0, 0);
		if (serial_escape_state == 2U) {
			serial_emit_ascii('[');
			for (uint8_t i = 0; i < serial_csi_length; ++i)
				serial_emit_ascii(serial_csi_bytes[i]);
		}
		serial_escape_state = 0;
		serial_csi_length = 0;
		serial_escape_idle_polls = 0;
	}
}
#endif

size_t
keyboard_read_events(os_linux_input_event_t *events, size_t capacity)
{
	size_t count = 0;
	uint64_t flags;

	if (!events || !capacity)
		return 0;
#if defined(__aarch64__)
	keyboard_poll();
#endif
	flags = spin_lock_irqsave(&keyboard_lock);
	while (keyboard_tail != keyboard_head && count < capacity) {
		events[count++] = keyboard_queue[keyboard_tail];
		keyboard_tail = (keyboard_tail + 1U) % KEYBOARD_QUEUE_CAPACITY;
	}
	spin_unlock_irqrestore(&keyboard_lock, flags);
	return count;
}
