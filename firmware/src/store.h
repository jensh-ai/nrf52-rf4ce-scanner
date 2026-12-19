/*
 * Box mode state in flash (Zephyr settings on NVS, storage partition):
 * restored at boot, written shortly after it changes.
 */

#ifndef STORE_H
#define STORE_H

/* Load and restore the saved state; call once the radio is up. */
int store_init(void);
/* Call regularly (main loop): writes pending changes. */
void store_poll(void);

#endif /* STORE_H */
