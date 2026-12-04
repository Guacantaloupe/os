#ifndef KERNEL_INPUT_KEYBOARD_H
#define KERNEL_INPUT_KEYBOARD_H

#include <stddef.h>
#include "../../include/abi/linux_display.h"

/* i8042 initialization is bounded; polling from the BSP timer never waits for
 * hardware and reads at most a bounded number of controller bytes. */
int keyboard_init(void);
void keyboard_poll(void);
size_t keyboard_read_events(os_linux_input_event_t *events, size_t capacity);
/* Accept a bounded batch only after syscall-level source authorization. */
int keyboard_inject_events(const os_linux_input_event_t *events,
                           size_t count);
#if defined(__aarch64__)
/* Select the DMA-free Microsoft serial mouse stream on the PL011 input. */
void keyboard_set_serial_mouse_mode(int enabled);
void keyboard_set_aux_serial_mouse_mode(int enabled);
#endif

#endif
