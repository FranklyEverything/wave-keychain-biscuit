#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H
#define FUNCONF_USE_HSI 1
#ifdef FW_FAST
// 8 MHz internal oscillator x6 = 48 MHz: needed for the fluid simulation
#define FUNCONF_USE_PLL 1
#define FUNCONF_PLL_MULTIPLIER 6
#else
// Probe firmware: straight off the 8 MHz internal oscillator
#define FUNCONF_USE_PLL 0
#define FUNCONF_PLL_MULTIPLIER 2
#define FUNCONF_SYSTEM_CORE_CLOCK 8000000
#endif
#define FUNCONF_USE_DEBUGPRINTF 0
#define FUNCONF_USE_UARTPRINTF 0
#define FUNCONF_DEBUG_HARDFAULT 0
#endif
