/*
 * After copying a UF2 image the Adafruit bootloader starts the application
 * without a reset and leaves the crystal oscillator (HFXO) running. The
 * clock driver then triggers HFCLKSTART again, no HFCLKSTARTED event
 * follows, and every request for the high frequency clock waits forever:
 * the 802.15.4 radio driver never gets its clock until the next reset.
 * Stop a running HFXO before the clock driver initialises, so it starts
 * from the same state as after a reset.
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <hal/nrf_clock.h>

#define HFXO_STOP_TIMEOUT_US	1000

static bool hfxo_running(void)
{
	uint32_t running = CLOCK_HFCLKSTAT_STATE_Msk |
			   (CLOCK_HFCLKSTAT_SRC_Xtal << CLOCK_HFCLKSTAT_SRC_Pos);

	return (NRF_CLOCK->HFCLKSTAT & running) == running;
}

static int hfxo_handover(void)
{
	if (!hfxo_running())
		return 0;

	NRF_CLOCK->TASKS_HFCLKSTOP = 1;
	for (int i = 0; i < HFXO_STOP_TIMEOUT_US && hfxo_running(); i++)
		k_busy_wait(1);
	NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
	return 0;
}

/* Before the clock driver (PRE_KERNEL_1, CONFIG_CLOCK_CONTROL_INIT_PRIORITY) */
SYS_INIT(hfxo_handover, PRE_KERNEL_1, 0);
