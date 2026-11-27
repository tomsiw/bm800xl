/*
 * status_led.h -- built-in LED status and blink error codes.
 *
 * With no error the LED is on continuously.  An error is shown as a repeated
 * group of short flashes; the number of flashes identifies the error.
 */
#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdint.h>

typedef enum
{
	STATUS_OK = 0,
	STATUS_ERROR_USB_INIT = 1,
	STATUS_ERROR_MATRIX = 2,
	STATUS_ERROR_USB_TIMEOUT = 3,
	STATUS_ERROR_HID_TIMEOUT = 4,
	STATUS_ERROR_HID_REPORT = 5
} status_error_t;

void status_led_init (void);

/* Set the current error, or STATUS_OK to show the steady-on state. */
void status_led_set_error (uint8_t nError);

/* Non-blocking blink state machine; call from the main loop. */
void status_led_task (void);

#endif
