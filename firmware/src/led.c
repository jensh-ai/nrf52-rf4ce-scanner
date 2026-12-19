/* On-board LED: switched on per received frame, off again after FLASH_MS. */

#include <errno.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

#include "led.h"

#define FLASH_MS	20

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static void led_off(struct k_work *work)
{
	ARG_UNUSED(work);
	gpio_pin_set_dt(&led, 0);
}

static K_WORK_DELAYABLE_DEFINE(off_work, led_off);

void led_flash(void)
{
	gpio_pin_set_dt(&led, 1);
	k_work_reschedule(&off_work, K_MSEC(FLASH_MS));
}

int led_init(void)
{
	if (!gpio_is_ready_dt(&led))
		return -ENODEV;
	return gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
}
