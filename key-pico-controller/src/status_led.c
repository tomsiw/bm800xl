/*
 * status_led.c -- built-in LED status and blink error codes.
 */
#include "status_led.h"

#include "pico/stdlib.h"
#include "pico/time.h"

#if defined(KEY_PICO_USE_CYW43)
#include "pico/cyw43_arch.h"
#endif

#define LED_PAUSE_MS	1000
#define LED_ON_MS	150
#define LED_OFF_MS	200

static bool s_bReady;
static uint8_t s_nError;
static uint8_t s_nPhase;
static uint8_t s_nBlinkIndex;
static uint32_t s_nPhaseStart;

static void LedWrite (bool bOn)
{
#if defined(KEY_PICO_USE_CYW43)
	cyw43_arch_gpio_put (CYW43_WL_GPIO_LED_PIN, bOn ? 1 : 0);
#elif defined(PICO_DEFAULT_LED_PIN)
	gpio_put (PICO_DEFAULT_LED_PIN, bOn ? 1 : 0);
#else
	(void) bOn;
#endif
}

void status_led_init (void)
{
#if defined(KEY_PICO_USE_CYW43)
	if (cyw43_arch_init () != 0)
	{
		return;
	}
#elif defined(PICO_DEFAULT_LED_PIN)
	gpio_init (PICO_DEFAULT_LED_PIN);
	gpio_set_dir (PICO_DEFAULT_LED_PIN, GPIO_OUT);
#else
	return;
#endif

	s_bReady = true;
	s_nError = STATUS_OK;
	s_nPhase = 0;
	s_nBlinkIndex = 0;
	s_nPhaseStart = to_ms_since_boot (get_absolute_time ());
	LedWrite (true);
}

void status_led_set_error (uint8_t nError)
{
	if (!s_bReady || nError == s_nError)
	{
		return;
	}

	s_nError = nError;
	s_nPhase = 0;
	s_nBlinkIndex = 0;
	s_nPhaseStart = to_ms_since_boot (get_absolute_time ());
	LedWrite (nError == STATUS_OK);
}

void status_led_task (void)
{
	if (!s_bReady)
	{
		return;
	}

	uint32_t nNow = to_ms_since_boot (get_absolute_time ());

	if (s_nError == STATUS_OK)
	{
		LedWrite (true);
		return;
	}

	uint32_t nElapsed = nNow - s_nPhaseStart;

	switch (s_nPhase)
	{
	case 0:		/* pause before the next group */
		LedWrite (false);
		if (nElapsed >= LED_PAUSE_MS)
		{
			s_nBlinkIndex = 0;
			s_nPhase = 1;
			s_nPhaseStart = nNow;
			LedWrite (true);
		}
		break;

	case 1:		/* flash on */
		LedWrite (true);
		if (nElapsed >= LED_ON_MS)
		{
			s_nPhase = 2;
			s_nPhaseStart = nNow;
			LedWrite (false);
		}
		break;

	default:	/* flash off, then either next flash or next group */
		LedWrite (false);
		if (nElapsed >= LED_OFF_MS)
		{
			if (++s_nBlinkIndex >= s_nError)
			{
				s_nPhase = 0;
				s_nPhaseStart = nNow;
			}
			else
			{
				s_nPhase = 1;
				s_nPhaseStart = nNow;
				LedWrite (true);
			}
		}
		break;
	}
}
