/*
 * usb_descriptors.c -- TinyUSB descriptors for the Atari keyboard adapter.
 *
 * The device presents one boot-protocol HID keyboard.  There is deliberately
 * no CDC interface: the Pi should see a keyboard, not a serial port.
 */
#include "tusb.h"

#include <string.h>

#include "usb_descriptors.h"

/*--------------------------------------------------------------------+
 * Device descriptor
 *--------------------------------------------------------------------*/
static tusb_desc_device_t const s_DeviceDescriptor =
{
	.bLength		= sizeof (tusb_desc_device_t),
	.bDescriptorType	= TUSB_DESC_DEVICE,
	.bcdUSB			= 0x0200,
	.bDeviceClass		= 0x00,
	.bDeviceSubClass	= 0x00,
	.bDeviceProtocol	= 0x00,
	.bMaxPacketSize0	= CFG_TUD_ENDPOINT0_SIZE,
	.idVendor		= 0x2E8A,	/* Raspberry Pi */
	.idProduct		= 0x000A,
	.bcdDevice		= 0x0100,
	.iManufacturer		= 0x01,
	.iProduct		= 0x02,
	.iSerialNumber		= 0x03,
	.bNumConfigurations	= 0x01
};

uint8_t const *tud_descriptor_device_cb (void)
{
	return (uint8_t const *) &s_DeviceDescriptor;
}

/*--------------------------------------------------------------------+
 * HID report descriptor
 *--------------------------------------------------------------------*/
static uint8_t const s_HidReportDescriptor[] =
{
	TUD_HID_REPORT_DESC_KEYBOARD ()
};

uint8_t const *tud_hid_descriptor_report_cb (uint8_t instance)
{
	(void) instance;
	return s_HidReportDescriptor;
}

/*--------------------------------------------------------------------+
 * Configuration descriptor
 *--------------------------------------------------------------------*/
#define CONFIG_TOTAL_LEN	(TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
#define EPNUM_HID		0x81

static uint8_t const s_ConfigurationDescriptor[] =
{
	TUD_CONFIG_DESCRIPTOR (1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
	TUD_HID_DESCRIPTOR (ITF_NUM_HID, 0, HID_ITF_PROTOCOL_KEYBOARD,
			    sizeof (s_HidReportDescriptor), EPNUM_HID,
			    CFG_TUD_HID_EP_BUFSIZE, 1)
};

uint8_t const *tud_descriptor_configuration_cb (uint8_t index)
{
	(void) index;
	return s_ConfigurationDescriptor;
}

/*--------------------------------------------------------------------+
 * String descriptors
 *--------------------------------------------------------------------*/
static char const *const s_StringDescriptors[] =
{
	NULL,
	"Raspberry Pi",
	"Atari XL/XE Keyboard",
	"KEYPICO"
};

uint16_t const *tud_descriptor_string_cb (uint8_t index, uint16_t langid)
{
	(void) langid;

	static uint16_t desc[32];
	uint8_t nLength;

	if (index == 0)
	{
		desc[1] = 0x0409;	/* English (United States) */
		nLength = 1;
	}
	else
	{
		if (index >= sizeof (s_StringDescriptors)
			     / sizeof (s_StringDescriptors[0]))
		{
			return NULL;
		}

		char const *pString = s_StringDescriptors[index];
		nLength = (uint8_t) strlen (pString);
		if (nLength > sizeof (desc) / sizeof (desc[0]) - 1)
		{
			nLength = sizeof (desc) / sizeof (desc[0]) - 1;
		}

		for (uint8_t i = 0; i < nLength; i++)
		{
			desc[i + 1] = (uint16_t) pString[i];
		}
	}

	desc[0] = (uint16_t) ((TUSB_DESC_STRING << 8) | (2 * nLength + 2));

	return desc;
}

/*--------------------------------------------------------------------+
 * HID callbacks
 *--------------------------------------------------------------------*/
uint16_t tud_hid_get_report_cb (uint8_t instance, uint8_t report_id,
				hid_report_type_t report_type,
				uint8_t *buffer, uint16_t reqlen)
{
	(void) instance;
	(void) report_id;
	(void) report_type;
	(void) buffer;
	(void) reqlen;

	return 0;
}

void tud_hid_set_report_cb (uint8_t instance, uint8_t report_id,
			    hid_report_type_t report_type,
			    uint8_t const *buffer, uint16_t bufsize)
{
	(void) instance;
	(void) report_id;
	(void) report_type;
	(void) buffer;
	(void) bufsize;
}
