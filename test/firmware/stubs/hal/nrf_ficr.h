#include <stdint.h>
#define NRF_FICR 0
static inline uint32_t nrf_ficr_deviceid_get(int reg, int i) { (void)reg; return i ? 0x00a1b2c3 : 0x11223344; }
