/* Host stub: just enough of Zephyr for target.c, ccm.c and mac.c. */
#ifndef STUB_KERNEL_H
#define STUB_KERNEL_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ARG_UNUSED(x) (void)(x)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
typedef struct { int64_t ms; } k_timeout_t;
int64_t k_uptime_get(void);
static inline int32_t k_msleep(int32_t ms) { (void)ms; return 0; }
#endif
