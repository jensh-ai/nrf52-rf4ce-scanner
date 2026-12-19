/*
 * Hand-over from the UF2 bootloader.
 *
 * After copying a UF2 image the Adafruit bootloader starts the application
 * without a reset. Whatever it used is left running:
 *
 * - The crystal oscillator (HFXO): the clock driver triggers HFCLKSTART
 *   again, no HFCLKSTARTED event follows, and every request for the high
 *   frequency clock waits forever. This one is verified.
 * - The low frequency clock, the radio, timers, RTC0/RTC2, PPI channels,
 *   event generators and pending interrupts. The radio can still hang after
 *   flashing with only the HFXO handled (docs/status.md); which of these is
 *   the cause is **unverified**, so all of them are put back.
 *
 * This runs before any driver (PRE_KERNEL_1, priority 0) and brings these
 * peripherals into their state after reset. RTC1 (system timer) and USBD
 * are left alone: their drivers reinitialise them completely.
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <hal/nrf_clock.h>

#define CLOCK_STOP_TIMEOUT_US	1000

static bool hfxo_running(void)
{
	uint32_t running = CLOCK_HFCLKSTAT_STATE_Msk |
			   (CLOCK_HFCLKSTAT_SRC_Xtal << CLOCK_HFCLKSTAT_SRC_Pos);

	return (NRF_CLOCK->HFCLKSTAT & running) == running;
}

static bool lfclk_running(void)
{
	return NRF_CLOCK->LFCLKSTAT & CLOCK_LFCLKSTAT_STATE_Msk;
}

static void stop_hfxo(void)
{
	if (!hfxo_running())
		return;
	NRF_CLOCK->TASKS_HFCLKSTOP = 1;
	for (int i = 0; i < CLOCK_STOP_TIMEOUT_US && hfxo_running(); i++)
		k_busy_wait(1);
	NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
}

static void stop_lfclk(void)
{
	if (!lfclk_running())
		return;
	NRF_CLOCK->TASKS_LFCLKSTOP = 1;
	for (int i = 0; i < CLOCK_STOP_TIMEOUT_US && lfclk_running(); i++)
		k_busy_wait(1);
	NRF_CLOCK->EVENTS_LFCLKSTARTED = 0;
}

/* RADIO.POWER off and on resets all radio registers. */
static void reset_radio(void)
{
	NRF_RADIO->POWER = 0;
	NRF_RADIO->POWER = 1;
}

static void reset_timer(NRF_TIMER_Type *timer)
{
	timer->TASKS_STOP = 1;
	timer->TASKS_CLEAR = 1;
	timer->INTENCLR = 0xffffffff;
	timer->SHORTS = 0;
}

static void reset_rtc(NRF_RTC_Type *rtc)
{
	rtc->TASKS_STOP = 1;
	rtc->TASKS_CLEAR = 1;
	rtc->INTENCLR = 0xffffffff;
	rtc->EVTENCLR = 0xffffffff;
}

static void reset_ppi(void)
{
	NRF_PPI->CHENCLR = 0xffffffff;
	for (int i = 0; i < ARRAY_SIZE(NRF_PPI->TASKS_CHG); i++)
		NRF_PPI->TASKS_CHG[i].DIS = 1;
}

static void reset_egus(void)
{
	NRF_EGU_Type *const egus[] = { NRF_EGU0, NRF_EGU1, NRF_EGU2, NRF_EGU3, NRF_EGU4, NRF_EGU5 };

	for (int i = 0; i < ARRAY_SIZE(egus); i++)
		egus[i]->INTENCLR = 0xffffffff;
}

/* Disable and clear every interrupt the bootloader may have left enabled. */
static void reset_nvic(void)
{
	for (int i = 0; i < ARRAY_SIZE(NVIC->ICER); i++) {
		NVIC->ICER[i] = 0xffffffff;
		NVIC->ICPR[i] = 0xffffffff;
	}
}

static int bootloader_handover(void)
{
	reset_nvic();
	reset_ppi();
	reset_egus();
	reset_timer(NRF_TIMER0);
	reset_timer(NRF_TIMER1);
	reset_timer(NRF_TIMER2);
	reset_rtc(NRF_RTC0);
	reset_rtc(NRF_RTC2);
	reset_radio();
	stop_hfxo();
	stop_lfclk();
	return 0;
}

/* Before the clock driver (PRE_KERNEL_1, CONFIG_CLOCK_CONTROL_INIT_PRIORITY) */
SYS_INIT(bootloader_handover, PRE_KERNEL_1, 0);
