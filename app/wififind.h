/* Wi-Fi finder: for 5 min (or until stopped) the LEDs show the signal of the
   access point, to find a good place for the module or the access point.
     blue  = signal compared with the best one since the start:
             full = as good as the best, dimmer = worse (dark at 15 dB below)
     green = the signal is getting better
     red   = the signal is getting worse
   The signal is read twice a second and smoothed; better or worse = at least
   1 dB against the value 2 s before. Full LED scale, whatever the brightness
   setting. */
#ifndef WIFIFIND_H
#define WIFIFIND_H
#include <stdint.h>
void wififind_start(uint32_t ms);
void wififind_stop(void);
int  wififind_left(void);             /* seconds left, 0 = off */
void wififind_tick(uint32_t ms, int connected);
void wififind_rssi(int8_t rssi);      /* an answer to m2m_wifi_req_curr_rssi() */
/* LED levels 0..100 for blue, green, red; returns 0 while the finder is off */
int  wififind_leds(uint8_t *blue, uint8_t *green, uint8_t *red);
/* "left;now;best;trend": seconds, smoothed dBm (0 = none yet), trend 1 better, -1 worse, 0 same */
int  wififind_text(char *b, int max);
#endif
