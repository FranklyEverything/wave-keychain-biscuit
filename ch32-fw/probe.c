// Board-mapping probe firmware for the CH32V203C8T6 LED keychain.
// Line-based ASCII commands on USART1 (PA9 TX / PA10 RX), 115200 8N1.
// Every command ends its reply with "OK" or "ERR".
#include "ch32fun.h"

// Pins we are allowed to poke. PA9/PA10 = UART, PA13/PA14 = debug pads, left alone.
static const uint8_t pins[] = {
	PA0, PA1, PA2, PA3, PA4, PA5, PA6, PA7, PA8, PA11, PA12, PA15,
	PB0, PB1, PB2, PB3, PB4, PB5, PB6, PB7, PB8, PB9, PB10, PB11, PB12, PB13, PB14, PB15,
	PC13, PC14, PC15 };
#define NPINS ((int)sizeof(pins))

#define M_FLOAT 0x4
#define M_PUPD  0x8
#define M_OUT   0x2

static void pin_float(int p) { funPinMode(p, M_FLOAT); }
static void pin_pull(int p, int up) { funPinMode(p, M_PUPD); funDigitalWrite(p, up); }
static void pin_out(int p, int v) { funDigitalWrite(p, v); funPinMode(p, M_OUT); }
static void all_float(void) { for (int i = 0; i < NPINS; i++) pin_float(pins[i]); }

// ---- UART ----
static void uart_init(void) {
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1 | RCC_APB2Periph_AFIO;
	funPinMode(PA9, 0x9);   // AF push-pull 10 MHz
	funPinMode(PA10, M_PUPD); funDigitalWrite(PA10, 1); // input, pull-up
	USART1->BRR = (FUNCONF_SYSTEM_CORE_CLOCK + 115200 / 2) / 115200;
	USART1->CTLR1 = USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE;
}
static void putc_(char c) { while (!(USART1->STATR & USART_STATR_TXE)); USART1->DATAR = c; }
static void puts_(const char *s) { while (*s) putc_(*s++); }
static void puthex(uint32_t v, int digits) { for (int i = digits - 1; i >= 0; i--) putc_("0123456789ABCDEF"[(v >> (i * 4)) & 15]); }
static void putpin(int p) { putc_('P'); putc_('A' + (p >> 4)); int n = p & 15; if (n >= 10) putc_('1'); putc_('0' + n % 10); }
static int getc_(void) {
	if (USART1->STATR & (USART_STATR_ORE | USART_STATR_FE | USART_STATR_NE)) { (void)USART1->DATAR; return -1; }
	if (USART1->STATR & USART_STATR_RXNE) return USART1->DATAR & 0xff;
	return -1;
}

// ---- bit-banged I2C on arbitrary pins (release = input pull-up, low = driven low) ----
static int scl, sda;
static void idelay(void) { Delay_Us(20); }
static void rel(int p) { funPinMode(p, M_PUPD); funDigitalWrite(p, 1); }
static void low(int p) { funDigitalWrite(p, 0); funPinMode(p, M_OUT); }
static void i2c_start(void) { rel(sda); rel(scl); idelay(); low(sda); idelay(); low(scl); idelay(); }
static void i2c_stop(void) { low(sda); idelay(); rel(scl); idelay(); rel(sda); idelay(); }
static int i2c_wr(uint8_t b) {
	for (int i = 0; i < 8; i++) { if (b & 0x80) rel(sda); else low(sda); b <<= 1; idelay(); rel(scl); idelay(); low(scl); }
	rel(sda); idelay(); rel(scl); idelay();
	int nak = funDigitalRead(sda);
	low(scl); idelay();
	return !nak;
}
static uint8_t i2c_rd(int ack) {
	uint8_t b = 0; rel(sda);
	for (int i = 0; i < 8; i++) { idelay(); rel(scl); idelay(); b = (b << 1) | funDigitalRead(sda); low(scl); }
	if (ack) low(sda); else rel(sda);
	idelay(); rel(scl); idelay(); low(scl); rel(sda); idelay();
	return b;
}
static int i2c_probe(uint8_t addr) { i2c_start(); int a = i2c_wr(addr << 1); i2c_stop(); return a; }
static int i2c_idle_ok(void) { rel(scl); rel(sda); Delay_Us(200); return funDigitalRead(scl) && funDigitalRead(sda); }

// addresses used by the accelerometers that turn up in cheap gadgets
static const uint8_t accel_addrs[] = { 0x18, 0x19, 0x1C, 0x1D, 0x1E, 0x0E, 0x0F, 0x12, 0x15, 0x26, 0x27, 0x4C, 0x4E, 0x53, 0x62, 0x68, 0x69, 0x6A, 0x6B };

static void cmd_auto(void) {
	for (int a = 0; a < NPINS; a++) for (int b = 0; b < NPINS; b++) {
		if (a == b) continue;
		scl = pins[a]; sda = pins[b];
		all_float();
		if (!i2c_idle_ok()) continue;
		if (i2c_probe(0x7E) || i2c_probe(0x03)) continue; // answers to nonsense => not a real bus
		for (unsigned k = 0; k < sizeof(accel_addrs); k++) if (i2c_probe(accel_addrs[k])) {
			puts_("HIT scl="); putpin(scl); puts_(" sda="); putpin(sda); puts_(" addr=0x"); puthex(accel_addrs[k], 2); puts_("\n");
		}
	}
	all_float();
}

// ---- LED search ----
static int is_i2c(int p) { return p == PA3 || p == PA4; }
static void putdec(int v) { char b[8]; int n = 0; do { b[n++] = '0' + v % 10; v /= 10; } while (v); while (n) putc_(b[--n]); }
// Digital: discharge b, let it float, drive a high. An LED a->b charges b up through its junction.
static void cmd_scan(void) {
	for (int i = 0; i < NPINS; i++) for (int j = 0; j < NPINS; j++) {
		int a = pins[i], b = pins[j];
		if (i == j || is_i2c(a) || is_i2c(b)) continue;
		all_float();
		pin_out(b, 0); Delay_Us(200); pin_float(b);
		Delay_Ms(1); if (funDigitalRead(b)) continue;      // floats high on its own: useless as a sense pin
		pin_out(a, 1); Delay_Ms(3);
		int r = funDigitalRead(b);
		pin_float(a);
		if (r) { puts_("LED "); putpin(a); puts_(" > "); putpin(b); puts_("\n"); }
	}
	all_float();
}
// Analog: a high, b weakly pulled down, measure b. Only PA0-7, PB0, PB1 can be measured.
static void cmd_ascan(void) {
	funAnalogInit();
	for (int j = 0; j < NPINS; j++) {
		int b = pins[j], ch = (b <= PA7) ? b : (b == PB0) ? 8 : (b == PB1) ? 9 : -1;
		if (ch < 0 || is_i2c(b)) continue;
		for (int i = 0; i < NPINS; i++) {
			int a = pins[i]; if (a == b || is_i2c(a)) continue;
			all_float(); pin_pull(b, 0); pin_out(a, 1); Delay_Ms(2);
			int v = funAnalogRead(ch); v = funAnalogRead(ch);
			if (v > 300) { puts_("A "); putpin(a); puts_(" > "); putpin(b); puts_(" adc="); putdec(v); puts_("\n"); }
		}
	}
	all_float();
}

// ---- dimmed multiplexed display of a list of (anode, cathode) pairs on PB0..PB15 ----
static uint8_t lit[16][2];   // lit[a] = 16-bit mask of cathodes to light for anode a (stored as 2 bytes)
static uint16_t getm(int a) { return lit[a][0] | (lit[a][1] << 8); }
static void setm(int a, uint16_t m) { lit[a][0] = m; lit[a][1] = m >> 8; }
static void pb_off(void) { GPIOB->CFGLR = 0x44444444; GPIOB->CFGHR = 0x44444444; }
static void pb_pair(int a, int b) {
	uint32_t lo = 0x44444444, hi = 0x44444444;
	if (a < 8) lo = (lo & ~(0xf << (4 * a))) | (0x2 << (4 * a)); else hi = (hi & ~(0xf << (4 * (a - 8)))) | (0x2 << (4 * (a - 8)));
	if (b < 8) lo = (lo & ~(0xf << (4 * b))) | (0x2 << (4 * b)); else hi = (hi & ~(0xf << (4 * (b - 8)))) | (0x2 << (4 * (b - 8)));
	GPIOB->OUTDR = 1 << a;
	GPIOB->CFGLR = lo; GPIOB->CFGHR = hi;
}
static void cmd_run(int on_us, int off_us) {
	while (!(USART1->STATR & USART_STATR_RXNE)) {
		for (int a = 0; a < 16; a++) { uint16_t m = getm(a);
			for (int b = 0; m; b++, m >>= 1) if (m & 1) { pb_pair(a, b); Delay_Us(on_us); pb_off(); Delay_Us(off_us); } }
	}
	pb_off();
}

// Timed variant: show the current list for roughly `ms` milliseconds. Returns 1 if a UART byte arrived.
static int show_ms(int on_us, int off_us, int ms) {
	int n = 0; for (int a = 0; a < 16; a++) for (uint16_t m = getm(a); m; m >>= 1) n += m & 1;
	if (!n) { for (int i = 0; i < ms; i++) { if (USART1->STATR & USART_STATR_RXNE) return 1; Delay_Ms(1); } return 0; }
	uint32_t t0 = SysTick->CNT, ticks = (uint32_t)ms * 1000 * DELAY_US_TIME;
	while ((uint32_t)(SysTick->CNT - t0) < ticks) {
		if (USART1->STATR & USART_STATR_RXNE) { pb_off(); return 1; }
		for (int a = 0; a < 16; a++) { uint16_t m = getm(a);
			for (int b = 0; m; b++, m >>= 1) if (m & 1) { pb_pair(a, b); Delay_Us(on_us); pb_off(); Delay_Us(off_us); } }
	}
	pb_off(); return 0;
}
static void clr(void) { for (int a = 0; a < 16; a++) setm(a, 0); }
static void all_on(void) { for (int a = 0; a < 16; a++) setm(a, 0xffff & ~(1 << a)); }
// Mapping movie: ALL, then each anode set, ALL, then each cathode set, ALL, long dark pause; repeats.
static void cmd_seq(int ms) {
	for (;;) {
		clr(); if (show_ms(0, 0, 2500)) return;
		all_on(); if (show_ms(10, 30, 1200)) return;
		for (int k = 0; k < 16; k++) { clr(); if (show_ms(0, 0, 150)) return; setm(k, 0xffff & ~(1 << k)); if (show_ms(10, 700, ms)) return; }
		clr(); if (show_ms(0, 0, 150)) return;
		all_on(); if (show_ms(10, 30, 600)) return;
		for (int k = 0; k < 16; k++) { clr(); if (show_ms(0, 0, 150)) return; for (int a = 0; a < 16; a++) if (a != k) setm(a, 1 << k); if (show_ms(10, 700, ms)) return; }
		clr(); if (show_ms(0, 0, 150)) return;
		all_on(); if (show_ms(10, 30, 1200)) return;
	}
}

// ---- command parsing ----
static char line[64];
static char *lp;
static void skipsp(void) { while (*lp == ' ') lp++; }
static int num(void) { // decimal, or hex with 0x
	skipsp(); int v = 0;
	if (lp[0] == '0' && lp[1] == 'x') { lp += 2; for (;;) { char c = *lp; int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1; if (d < 0) break; v = v * 16 + d; lp++; } return v; }
	while (*lp >= '0' && *lp <= '9') v = v * 10 + (*lp++ - '0');
	return v;
}
static int pin(void) { // "PA5" / "PB12" -> pin id, or -1
	skipsp();
	if (lp[0] != 'P' || lp[1] < 'A' || lp[1] > 'C') return -1;
	int port = lp[1] - 'A'; lp += 2; int n = num(); int p = port * 16 + n;
	for (int i = 0; i < NPINS; i++) if (pins[i] == p) return p;
	return -1;
}
static int word(const char *w) { skipsp(); const char *s = lp; while (*w) if (*s++ != *w++) return 0; if (*s && *s != ' ') return 0; lp = (char *)s; return 1; }

static int run(void) {
	lp = line;
	if (word("?")) { puts_("PROBE v4\n"); return 1; }
	if (word("Z")) { all_float(); return 1; }
	if (word("H")) { int p = pin(); if (p < 0) return 0; pin_out(p, 1); return 1; }
	if (word("L")) { int p = pin(); if (p < 0) return 0; pin_out(p, 0); return 1; }
	if (word("F")) { int p = pin(); if (p < 0) return 0; pin_float(p); return 1; }
	if (word("ONE")) { int p = pin(); if (p < 0) return 0; for (int i = 0; i < NPINS; i++) pin_out(pins[i], pins[i] == p); return 1; }
	if (word("INV")) { int p = pin(); if (p < 0) return 0; for (int i = 0; i < NPINS; i++) pin_out(pins[i], pins[i] != p); return 1; }
	if (word("PAIR")) { int a = pin(), b = pin(); if (a < 0 || b < 0) return 0; all_float(); pin_out(b, 0); pin_out(a, 1); return 1; }
	if (word("R")) { // how each pin reads with a weak pull-up, then a weak pull-down
		all_float();
		for (int i = 0; i < NPINS; i++) {
			int p = pins[i];
			pin_pull(p, 1); Delay_Ms(2); int u = funDigitalRead(p);
			pin_pull(p, 0); Delay_Ms(2); int d = funDigitalRead(p);
			pin_float(p);
			putpin(p); puts_(" up="); putc_('0' + u); puts_(" down="); putc_('0' + d); puts_("\n");
		}
		return 1;
	}
	if (word("CLR")) { for (int a = 0; a < 16; a++) setm(a, 0); return 1; }
	if (word("ADD")) { int a = num(), b = num(); if (a > 15 || b > 15 || a == b) return 0; setm(a, getm(a) | (1 << b)); return 1; }
	if (word("DEL")) { int a = num(), b = num(); if (a > 15 || b > 15) return 0; setm(a, getm(a) & ~(1 << b)); return 1; }
	if (word("ADDA")) { int a = num(); if (a > 15) return 0; setm(a, 0xffff & ~(1 << a)); return 1; }
	if (word("ADDC")) { int b = num(); if (b > 15) return 0; for (int a = 0; a < 16; a++) if (a != b) setm(a, getm(a) | (1 << b)); return 1; }
	if (word("RUN")) { int on = num(), off = num(); if (on < 1) on = 20; puts_("OK\n"); all_float(); cmd_run(on, off); return 1; }
	if (word("SEQ")) { int ms = num(); if (ms < 50) ms = 500; puts_("OK\n"); all_float(); cmd_seq(ms); pb_off(); return 1; }
	if (word("SCAN")) { cmd_scan(); return 1; }
	if (word("ASCAN")) { cmd_ascan(); return 1; }
	if (word("AUTO")) { cmd_auto(); return 1; }
	if (word("I2C")) { // full address scan on a given pair
		scl = pin(); sda = pin(); if (scl < 0 || sda < 0) return 0;
		if (!i2c_idle_ok()) { puts_("bus not idle-high\n"); return 0; }
		for (int a = 8; a < 0x78; a++) if (i2c_probe(a)) { puts_("ACK 0x"); puthex(a, 2); puts_("\n"); }
		return 1;
	}
	if (word("RD")) { // RD scl sda addr reg count
		scl = pin(); sda = pin(); if (scl < 0 || sda < 0) return 0;
		int addr = num(), reg = num(), n = num(); if (n < 1) n = 1; if (n > 32) n = 32;
		i2c_start(); if (!i2c_wr(addr << 1) || !i2c_wr(reg)) { i2c_stop(); return 0; }
		i2c_start(); if (!i2c_wr((addr << 1) | 1)) { i2c_stop(); return 0; }
		for (int i = 0; i < n; i++) { puthex(i2c_rd(i < n - 1), 2); putc_(' '); }
		i2c_stop(); puts_("\n"); return 1;
	}
	if (word("WR")) { // WR scl sda addr reg value
		scl = pin(); sda = pin(); if (scl < 0 || sda < 0) return 0;
		int addr = num(), reg = num(), val = num();
		i2c_start(); int ok = i2c_wr(addr << 1) && i2c_wr(reg) && i2c_wr(val); i2c_stop(); return ok;
	}
	return 0;
}

int main() {
	SystemInit();
	funGpioInitAll();
	all_float();
	uart_init();
	puts_("PROBE v4 ready\n");
	int n = 0;
	for (;;) {
		int c = getc_();
		if (c < 0) continue;
		if (c == '\r') continue;
		if (c == '\n') { line[n] = 0; if (n) puts_(run() ? "OK\n" : "ERR\n"); n = 0; continue; }
		if (n < (int)sizeof(line) - 1) line[n++] = c;
	}
}
