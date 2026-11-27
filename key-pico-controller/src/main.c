/*
 * main.c -- Atari XL/XE keyboard to USB HID adapter.
 *
 * The Pico scans the keyboard matrix continuously and exposes one boot-protocol
 * USB keyboard to the Raspberry Pi.  No GPIO link or Pi-side driver is needed.
 */
#include "bsp/board_api.h"
#include "tusb.h"

#include "pico/stdlib.h"
#include "pico/time.h"

#include "keyboard.h"
#include "status_led.h"

#define SCAN_INTERVAL_MS	5
#define REFRESH_INTERVAL_MS	100
#define USB_MOUNT_TIMEOUT_MS	5000
#define HID_READY_TIMEOUT_MS	2000
#define REPORT_FAILURE_LIMIT	3

static volatile bool s_bReportDirty = true;

static bool s_bUsbInitFailed;
static bool s_bUsbMounted;
static bool s_bUsbTimeout;
static bool s_bHidTimeout;
static bool s_bReportFailure;

static uint32_t s_nUsbWaitStart;
static uint32_t s_nHidWaitStart;
static unsigned s_nReportFailures;

void tud_mount_cb (void)
{
	s_bReportDirty = true;
}

static bool SendReport (void)
{
	if (!tud_mounted () || !tud_hid_ready ())
	{
		return false;
	}

	keyboard_report_t Report;
	keyboard_build_report (&Report);

	return tud_hid_keyboard_report (0, Report.modifiers, Report.keycode);
}

static uint8_t CurrentError (void)
{
	if (s_bUsbInitFailed)
	{
		return STATUS_ERROR_USB_INIT;
	}
	if (keyboard_line_fault ())
	{
		return STATUS_ERROR_MATRIX;
	}
	if (s_bUsbTimeout)
	{
		return STATUS_ERROR_USB_TIMEOUT;
	}
	if (s_bHidTimeout)
	{
		return STATUS_ERROR_HID_TIMEOUT;
	}
	if (s_bReportFailure)
	{
		return STATUS_ERROR_HID_REPORT;
	}

	return STATUS_OK;
}

int main (void)
{
	status_led_init ();

	board_init ();

	tusb_rhport_init_t DeviceInit =
	{
		.role = TUSB_ROLE_DEVICE,
		.speed = TUSB_SPEED_AUTO
	};
	if (!tusb_init (0, &DeviceInit))
	{
		s_bUsbInitFailed = true;
	}

	keyboard_init ();

	uint32_t nNow = to_ms_since_boot (get_absolute_time ());
	uint32_t nLastScan = nNow;
	uint32_t nLastRefresh = nNow;
	s_nUsbWaitStart = nNow;
	s_nHidWaitStart = nNow;

	while (true)
	{
		tud_task ();

		nNow = to_ms_since_boot (get_absolute_time ());

		if (tud_mounted ())
		{
			if (!s_bUsbMounted)
			{
				s_bUsbMounted = true;
				s_nHidWaitStart = nNow;
			}
			s_bUsbTimeout = false;
		}
		else
		{
			if (s_bUsbMounted)
			{
				s_bUsbMounted = false;
				s_nUsbWaitStart = nNow;
			}
			if (!s_bUsbTimeout
			    && nNow - s_nUsbWaitStart >= USB_MOUNT_TIMEOUT_MS)
			{
				s_bUsbTimeout = true;
			}
		}

		if (s_bUsbMounted && !tud_suspended ())
		{
			if (tud_hid_ready ())
			{
				s_bHidTimeout = false;
			}
			else if (!s_bHidTimeout
				 && nNow - s_nHidWaitStart >= HID_READY_TIMEOUT_MS)
			{
				s_bHidTimeout = true;
			}
		}
		else
		{
			s_bHidTimeout = false;
		}

		if (nNow - nLastScan >= SCAN_INTERVAL_MS)
		{
			nLastScan = nNow;
			if (keyboard_scan ())
			{
				s_bReportDirty = true;
			}
		}

		/* Keep the host's view fresh even while no key changes. */
		if (nNow - nLastRefresh >= REFRESH_INTERVAL_MS)
		{
			nLastRefresh = nNow;
			s_bReportDirty = true;
		}

		if (s_bReportDirty)
		{
			if (SendReport ())
			{
				s_nReportFailures = 0;
				s_bReportFailure = false;
				s_bReportDirty = false;
			}
			else if (tud_mounted () && tud_hid_ready ())
			{
				if (++s_nReportFailures >= REPORT_FAILURE_LIMIT)
				{
					s_bReportFailure = true;
				}
			}
		}

		if (!s_bUsbMounted)
		{
			s_bReportFailure = false;
		}

		status_led_set_error (CurrentError ());
		status_led_task ();

		tight_loop_contents ();
	}

	return 0;
}
