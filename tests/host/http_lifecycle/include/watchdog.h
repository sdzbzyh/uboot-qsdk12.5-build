#ifndef PA220_HOST_WATCHDOG_H
#define PA220_HOST_WATCHDOG_H
void pa220_host_watchdog_reset(void);
#define WATCHDOG_RESET() pa220_host_watchdog_reset()
#endif
