/* ~8 s watchdog, clocked from the always-on OSCULP32K so it runs even if the
   WINC/main clocks misbehave. The main loop (and long scan loop) must call
   wdt_kick() more often than the timeout, or the chip resets and re-inits. */
#ifndef WDT_H
#define WDT_H
void wdt_init(void);
void wdt_kick(void);
#endif
