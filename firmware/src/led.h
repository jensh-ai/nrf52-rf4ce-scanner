/* On-board LED: short flash per received frame. */

#ifndef LED_H
#define LED_H

int led_init(void);
/* Safe to call from any context. */
void led_flash(void);

#endif /* LED_H */
