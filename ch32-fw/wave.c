// Keychain display firmware for the CH32V203C8T6 "wave" board.          build: ./build.sh wave -DFW_FAST
//   - 16x15 charlieplexed LED matrix on PB0..PB15 (map in tables.h)
//   - SC7A20 accelerometer on bit-banged I2C: SCL = PA4, SDA = PA3, address 0x18
//   - USART1 (PA9 TX / PA10 RX, 115200 8N1) link to the XIAO
//
// Default mode is a tilt-reactive liquid: a small FLIP particle fluid simulation in fixed point.
// The display sleeps after 10 s without movement and wakes on movement.
// It follows the Biscuit firmware's log (see handle_line) and takes commands as 0x01 + one byte:
//   'L' = spinning logo     'W' = liquid     '0'..'9' = brightness     'X' = flip tilt left/right
//   'A' = print accelerometer reading        '?' = print status     'D' = dump the picture as text
#include "ch32fun.h"
#include "tables.h"

#define W 16
#define H 15

// ================================================================ UART
static volatile uint8_t rxbuf[256];     // big enough for the log text that arrives during one simulation step
static volatile uint8_t rxhead, rxtail;
// Diagnostic record of everything heard on the UART, kept in RAM that survives a reset (not a power cut):
// the first FIRST_N bytes after it was cleared, and the most recent LAST_N. Read with command 'G', clear with 'Z'.
#define FIRST_N 1024
#define LAST_N 2000
typedef struct { uint32_t magic, total, errors; uint8_t first[FIRST_N], last[LAST_N]; } rxlog_t;
#define RXLOG ((volatile rxlog_t *)0x20003400)
#define RXLOG_MAGIC 0xB15C0171
static inline void rx_poll(void) {
	uint32_t st = USART1->STATR;
	if (st & (USART_STATR_RXNE | USART_STATR_ORE | USART_STATR_FE | USART_STATR_NE)) {
		uint8_t c = USART1->DATAR;          // reading DATAR also clears the error flags
		if (st & (USART_STATR_FE | USART_STATR_NE)) RXLOG->errors++;
		if (st & USART_STATR_RXNE) { uint32_t n = RXLOG->total++; if (n < FIRST_N) RXLOG->first[n] = c; RXLOG->last[n % LAST_N] = c; }
		if (st & USART_STATR_RXNE) { uint8_t n = rxhead + 1; if (n != rxtail) { rxbuf[rxhead] = c; rxhead = n; } }
	}
}
void USART1_IRQHandler(void) INTERRUPT_DECORATOR;
void USART1_IRQHandler(void) { rx_poll(); }
static int uart_get(void) { if (rxhead == rxtail) return -1; uint8_t c = rxbuf[rxtail]; rxtail = rxtail + 1; return c; }
static void uart_init(void) {
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1 | RCC_APB2Periph_AFIO;
	funPinMode(PA9, 0x8); funDigitalWrite(PA9, 1);         // TX stays a pulled-up input until a command arrives (see handle_uart):
	                                                       // the Biscuit firmware drives this wire as its SD-card select
	funPinMode(PA10, 0x8); funDigitalWrite(PA10, 1);       // RX: input with pull-up
	USART1->BRR = (FUNCONF_SYSTEM_CORE_CLOCK + 115200 / 2) / 115200;
	USART1->CTLR1 = USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_RXNEIE;
	NVIC_EnableIRQ(USART1_IRQn);
}
static void uputc(char c) { while (!(USART1->STATR & USART_STATR_TXE)); USART1->DATAR = c; }
static void uputs(const char *s) { while (*s) uputc(*s++); }
static void uputi(int v) { if (v < 0) { uputc('-'); v = -v; } char b[11]; int n = 0; do { b[n++] = '0' + v % 10; v /= 10; } while (v); while (n) uputc(b[--n]); }

// ================================================================ accelerometer (bit-banged I2C)
#define SCL PA4
#define SDA PA3
static void idly(void) { Delay_Us(3); }
static void rel(int p) { funPinMode(p, 0x8); funDigitalWrite(p, 1); }   // release = input with pull-up (board has pull-ups too)
static void low(int p) { funDigitalWrite(p, 0); funPinMode(p, 0x2); }
static void i2c_start(void) { rel(SDA); rel(SCL); idly(); low(SDA); idly(); low(SCL); idly(); }
static void i2c_stop(void) { low(SDA); idly(); rel(SCL); idly(); rel(SDA); idly(); }
static int i2c_wr(uint8_t b) {
	for (int i = 0; i < 8; i++) { if (b & 0x80) rel(SDA); else low(SDA); b <<= 1; idly(); rel(SCL); idly(); low(SCL); }
	rel(SDA); idly(); rel(SCL); idly(); int nak = funDigitalRead(SDA); low(SCL); idly();
	return !nak;
}
static uint8_t i2c_rd(int ack) {
	uint8_t b = 0; rel(SDA);
	for (int i = 0; i < 8; i++) { idly(); rel(SCL); idly(); b = (b << 1) | funDigitalRead(SDA); low(SCL); }
	if (ack) low(SDA); else rel(SDA);
	idly(); rel(SCL); idly(); low(SCL); rel(SDA); idly();
	return b;
}
static int acc_write(uint8_t reg, uint8_t val) { i2c_start(); int ok = i2c_wr(0x30) && i2c_wr(reg) && i2c_wr(val); i2c_stop(); return ok; }
static int acc_ok;
static int16_t acc[3];                 // ~1024 counts per g
static void acc_init(void) { acc_ok = acc_write(0x20, 0x57) && acc_write(0x23, 0x88); }   // 100 Hz, all axes, high-res
static void acc_read(void) {
	if (!acc_ok) { acc_init(); return; }
	uint8_t d[6];
	i2c_start();
	if (!i2c_wr(0x30) || !i2c_wr(0xA8)) { i2c_stop(); acc_ok = 0; return; }
	i2c_start();
	if (!i2c_wr(0x31)) { i2c_stop(); acc_ok = 0; return; }
	for (int i = 0; i < 6; i++) d[i] = i2c_rd(i < 5);
	i2c_stop();
	for (int i = 0; i < 3; i++) acc[i] = (int16_t)(d[2 * i] | (d[2 * i + 1] << 8)) >> 4;
}

// ================================================================ display (timer-interrupt driven)
// Every millisecond the interrupt pulses the lit LEDs of two anode pins, one LED at a time, so a full
// frame takes 8 ms (125 Hz) and every LED gets the same on-time regardless of what else is lit.
static volatile uint16_t fb[H];        // bit x of fb[y] = pixel (x, y)
static volatile uint8_t display_on = 1;
static volatile uint16_t on_ticks = 12;   // LED pulse length in SysTick ticks (6 per microsecond)
static volatile uint32_t isr_count;
static uint8_t bright = 3;             // 0..9

static inline void pb_off(void) { GPIOB->CFGLR = 0x44444444; GPIOB->CFGHR = 0x44444444; }
static inline void pb_mode(int pin, uint32_t mode) {       // 0x4 floating, 0x2 output, 0x8 input with pull
	if (pin < 8) GPIOB->CFGLR = (GPIOB->CFGLR & ~(0xf << (4 * pin))) | (mode << (4 * pin));
	else GPIOB->CFGHR = (GPIOB->CFGHR & ~(0xf << (4 * (pin - 8)))) | (mode << (4 * (pin - 8)));
}
static inline void wait_ticks(uint32_t t) { uint32_t t0 = SysTick->CNT; while ((uint32_t)(SysTick->CNT - t0) < t) { } }

// Charlieplex scan without ghosting. Undriven pins float, and each has enough capacitance that a pin
// resting near 3.3 V or 0 V dumps its charge through some unrelated LED on the next pulse - a faint
// stray pixel (it showed up on whichever cathode was pulsed first). So before every anode's turn all
// 16 pins are parked together at mid-supply, where no LED can conduct to either rail:
//   - all pins are driven to 0 V at once (no LED sees any voltage, the charge leaves through the MCU),
//   - then all are raised together by their weak pull-ups, each one let go as soon as it reads high.
// After that the anode is driven high and its lit LEDs are pulsed by pulling each cathode low in turn.
static volatile uint16_t park_ticks;
static inline void park_pins(void) {
	GPIOB->OUTDR = 0;
	GPIOB->CFGLR = 0x22222222; GPIOB->CFGHR = 0x22222222;          // everything low
	GPIOB->CFGLR = 0x88888888; GPIOB->CFGHR = 0x88888888;          // inputs, pulled down...
	GPIOB->OUTDR = 0xffff;                                         // ...now pulled up
	uint32_t t0 = SysTick->CNT, lo = 0x88888888, hi = 0x88888888, done = 0;
	while (done != 0xffff && (uint32_t)(SysTick->CNT - t0) < 900) {    // 150 us limit
		uint32_t up = GPIOB->INDR & ~done;
		if (!up) continue;
		done |= up;
		for (int i = 0; i < 8; i++) { if (up & (1 << i)) lo ^= 0xC << (4 * i); if (up & (0x100 << i)) hi ^= 0xC << (4 * i); }   // 0x8 -> 0x4 floating
		GPIOB->CFGLR = lo; GPIOB->CFGHR = hi;
	}
	pb_off();
	GPIOB->OUTDR = 0;
	park_ticks = SysTick->CNT - t0;
}
void TIM2_IRQHandler(void) INTERRUPT_DECORATOR;
void TIM2_IRQHandler(void) {
	static uint8_t an;
	TIM2->INTFR = (uint16_t)~TIM_UIF;
	isr_count++;
	uint32_t t = on_ticks;
	if (display_on) for (int a = an; a < an + 2; a++) {
		uint16_t m = 0;
		for (int c = 0; c < 16; c++) { uint8_t p = ledpix[a][c]; if (p != 0xFF && ((fb[p >> 4] >> (p & 15)) & 1)) m |= 1 << c; }
		if (!m) continue;
		park_pins();
		GPIOB->OUTDR = 1 << a;
		pb_mode(a, 0x2);
		for (int c = 0; c < 16; c++) if (m & (1 << c)) {
			pb_mode(c, 0x2); wait_ticks(t); pb_mode(c, 0x4);
			rx_poll();
		}
		park_pins();
		rx_poll();
	}
	an = (an + 2) & 15;
}
static void display_init(void) {
	RCC->APB1PCENR |= RCC_APB1Periph_TIM2;
	TIM2->PSC = FUNCONF_SYSTEM_CORE_CLOCK / 1000000 - 1;   // 1 MHz count
	TIM2->ATRLR = 1000 - 1;                                // 1 kHz interrupt
	TIM2->SWEVGR = 1;
	TIM2->INTFR = 0;
	TIM2->DMAINTENR = TIM_UIE;
	TIM2->CTLR1 = TIM_CEN;
	NVIC_EnableIRQ(TIM2_IRQn);
}
static void set_bright(int b) { bright = b; on_ticks = 2 + b * b; }     // ~0.3 us .. ~14 us
static uint32_t now(void) { return SysTick->CNT; }
#define US(n) ((uint32_t)(n) * DELAY_US_TIME)

// ================================================================ FLIP fluid simulation (fixed point, Q12)
// Grid cells are 1.0 wide; the display is the 16x15 interior of an 18x17 grid whose border is solid wall.
#define Q 12
#define ONE (1 << Q)
#define HALF (ONE / 2)
#define NX (W + 2)
#define NY (H + 2)
#define NC (NX * NY)
#define NP_MAX 200
#define NP_FILL 108
#define RADIUS ((ONE * 2) / 5)          // particle radius 0.4 cell
#define MIND (2 * RADIUS)
#define ITERS 20
enum { AIR, FLUID, SOLID };

static int32_t ppx[NP_MAX], ppy[NP_MAX];
static int16_t pvx[NP_MAX], pvy[NP_MAX];
static int np;
static int32_t gu[NC], gv[NC], gdu[NC], gdv[NC], gpu[NC], gpv[NC];
static int16_t dens[NC];
static uint8_t ctype[NC], solid_s[NC];
static uint16_t cstart[NC + 1];
static uint8_t cids[NP_MAX];
static int32_t rest_density;
static int flip_x = 0;

static int32_t isqrt(int32_t v) { int32_t r = 0, b = 1 << 30; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

static void sim_init(void) {
	for (int i = 0; i < NX; i++) for (int j = 0; j < NY; j++)
		solid_s[i * NY + j] = (i == 0 || i == NX - 1 || j == 0 || j == NY - 1) ? 0 : 1;
	// a block of liquid at the bottom, hexagonally packed at the rest spacing; NP_FILL sets the depth
	// (about 24 particles per display row: 108 settles at roughly 4.5 rows)
	np = 0;
	int32_t dy = (MIND * 222) >> 8;                       // 0.866 * spacing
	for (int r = 0; np < NP_FILL; r++) {
		int32_t y = (NY - 1) * ONE - RADIUS - r * dy;
		if (y < ONE + 9 * ONE + HALF) break;
		for (int32_t x = ONE + RADIUS + ((r & 1) ? RADIUS : 0); x <= (NX - 1) * ONE - RADIUS && np < NP_FILL; x += MIND) {
			ppx[np] = x; ppy[np] = y; pvx[np] = pvy[np] = 0; np++;
		}
	}
	rest_density = 0;
}

static void sim_integrate(int32_t gx, int32_t gy) {
	const int32_t lo_x = ONE + RADIUS, hi_x = (NX - 1) * ONE - RADIUS, lo_y = ONE + RADIUS, hi_y = (NY - 1) * ONE - RADIUS;
	for (int i = 0; i < np; i++) {
		int32_t vx = clampi(pvx[i] + gx, -3900, 3900), vy = clampi(pvy[i] + gy, -3900, 3900);
		int32_t x = ppx[i] + vx, y = ppy[i] + vy;
		if (x < lo_x) { x = lo_x; vx = 0; } else if (x > hi_x) { x = hi_x; vx = 0; }
		if (y < lo_y) { y = lo_y; vy = 0; } else if (y > hi_y) { y = hi_y; vy = 0; }
		ppx[i] = x; ppy[i] = y; pvx[i] = vx; pvy[i] = vy;
	}
}

static void sim_bin(void) {                              // counting sort of particles into grid cells
	for (int i = 0; i <= NC; i++) cstart[i] = 0;
	for (int i = 0; i < np; i++) cstart[(ppx[i] >> Q) * NY + (ppy[i] >> Q)]++;
	int first = 0;
	for (int i = 0; i < NC; i++) { first += cstart[i]; cstart[i] = first; }
	cstart[NC] = first;
	for (int i = 0; i < np; i++) cids[--cstart[(ppx[i] >> Q) * NY + (ppy[i] >> Q)]] = i;
}

static void sim_push_apart(void) {
	const int32_t lo_x = ONE + RADIUS, hi_x = (NX - 1) * ONE - RADIUS, lo_y = ONE + RADIUS, hi_y = (NY - 1) * ONE - RADIUS;
	for (int i = 0; i < np; i++) {
		int cx = ppx[i] >> Q, cy = ppy[i] >> Q;
		for (int xi = cx - 1; xi <= cx + 1; xi++) for (int yi = cy - 1; yi <= cy + 1; yi++) {
			if (xi < 1 || xi > NX - 2 || yi < 1 || yi > NY - 2) continue;
			int c = xi * NY + yi;
			for (int k = cstart[c]; k < cstart[c + 1]; k++) {
				int j = cids[k];
				if (j <= i) continue;
				int32_t dx = ppx[j] - ppx[i], dy = ppy[j] - ppy[i];
				if (dx >= MIND || dx <= -MIND || dy >= MIND || dy <= -MIND) continue;
				int32_t d2 = dx * dx + dy * dy;
				if (d2 >= MIND * MIND) continue;
				if (d2 == 0) { dx = 64; d2 = 64 * 64; }
				int32_t d = isqrt(d2);
				int32_t s = ((MIND - d) << (Q - 1)) / d;      // half the overlap, as a fraction of d
				dx = (dx * s) >> Q; dy = (dy * s) >> Q;
				ppx[i] -= dx; ppy[i] -= dy; ppx[j] += dx; ppy[j] += dy;
			}
		}
		ppx[i] = clampi(ppx[i], lo_x, hi_x); ppy[i] = clampi(ppy[i], lo_y, hi_y);
	}
	for (int i = 0; i < np; i++) { ppx[i] = clampi(ppx[i], lo_x, hi_x); ppy[i] = clampi(ppy[i], lo_y, hi_y); }
}

// Bilinear stencil for one particle on the staggered grid of velocity component `comp`
// (0 = horizontal velocities, 1 = vertical, 2 = cell centres).
static inline void stencil(int i, int comp, int n[4], int32_t w[4]) {
	int32_t ox = comp == 0 ? 0 : HALF, oy = comp == 1 ? 0 : HALF;
	int32_t x = clampi(ppx[i], ONE, (NX - 1) * ONE) - ox, y = clampi(ppy[i], ONE, (NY - 1) * ONE) - oy;
	int x0 = x >> Q, y0 = y >> Q;
	if (x0 > NX - 2) x0 = NX - 2;
	if (y0 > NY - 2) y0 = NY - 2;
	int32_t tx = x - (x0 << Q), ty = y - (y0 << Q);
	int x1 = x0 + 1 > NX - 2 ? NX - 2 : x0 + 1, y1 = y0 + 1 > NY - 2 ? NY - 2 : y0 + 1;
	int32_t sx = ONE - tx, sy = ONE - ty;
	w[0] = (sx * sy) >> Q; w[1] = (tx * sy) >> Q; w[2] = (tx * ty) >> Q; w[3] = (sx * ty) >> Q;
	n[0] = x0 * NY + y0; n[1] = x1 * NY + y0; n[2] = x1 * NY + y1; n[3] = x0 * NY + y1;
}

static void sim_to_grid(void) {
	for (int i = 0; i < NC; i++) { gu[i] = gv[i] = gdu[i] = gdv[i] = 0; dens[i] = 0; ctype[i] = solid_s[i] ? AIR : SOLID; }
	for (int i = 0; i < np; i++) { int c = (ppx[i] >> Q) * NY + (ppy[i] >> Q); if (ctype[c] == AIR) ctype[c] = FLUID; }
	int n[4]; int32_t w[4];
	for (int i = 0; i < np; i++) {
		stencil(i, 0, n, w); for (int k = 0; k < 4; k++) { gu[n[k]] += pvx[i] * w[k]; gdu[n[k]] += w[k]; }
		stencil(i, 1, n, w); for (int k = 0; k < 4; k++) { gv[n[k]] += pvy[i] * w[k]; gdv[n[k]] += w[k]; }
		stencil(i, 2, n, w); for (int k = 0; k < 4; k++) dens[n[k]] += w[k] >> 2;       // Q10 particle count
	}
	for (int i = 0; i < NC; i++) { if (gdu[i] > 0) gu[i] /= gdu[i]; if (gdv[i] > 0) gv[i] /= gdv[i]; }
	for (int i = 0; i < NX; i++) for (int j = 0; j < NY; j++) {       // no flow through walls
		int c = i * NY + j, solid = ctype[c] == SOLID;
		if (solid || (i > 0 && ctype[c - NY] == SOLID)) gu[c] = 0;
		if (solid || (j > 0 && ctype[c - 1] == SOLID)) gv[c] = 0;
	}
	if (rest_density == 0) {
		int32_t sum = 0, cnt = 0;
		for (int i = 0; i < NC; i++) if (ctype[i] == FLUID) { sum += dens[i]; cnt++; }
		if (cnt) rest_density = sum / cnt;
	}
}

static void sim_solve(void) {                             // make the grid velocity field divergence-free
	static const int32_t relax[5] = { 0, 0, 973, 649, 486 };          // 1.9 / s in Q10
	for (int i = 0; i < NC; i++) { gpu[i] = gu[i]; gpv[i] = gv[i]; }
	for (int it = 0; it < ITERS; it++)
		for (int i = 1; i < NX - 1; i++) for (int j = 1; j < NY - 1; j++) {
			int c = i * NY + j;
			if (ctype[c] != FLUID) continue;
			int l = c - NY, r = c + NY, b = c - 1, t = c + 1;
			int s = solid_s[l] + solid_s[r] + solid_s[b] + solid_s[t];
			if (s < 2) { if (s == 0) continue; }
			int32_t div = gu[r] - gu[c] + gv[t] - gv[c];
			int32_t comp = dens[c] - rest_density;
			if (comp > 0) div -= comp;                        // push back against over-full cells
			int32_t p = s >= 2 ? (-div * relax[s]) >> 10 : (-div * 1946) >> 10;
			if (solid_s[l]) gu[c] -= p;
			if (solid_s[r]) gu[r] += p;
			if (solid_s[b]) gv[c] -= p;
			if (solid_s[t]) gv[t] += p;
		}
}

static void sim_from_grid(void) {
	int n[4]; int32_t w[4];
	for (int i = 0; i < np; i++) for (int comp = 0; comp < 2; comp++) {
		const int32_t *f = comp ? gv : gu, *pf = comp ? gpv : gpu;
		int off = comp ? 1 : NY;
		stencil(i, comp, n, w);
		int32_t d = 0, pic = 0, corr = 0;
		for (int k = 0; k < 4; k++) if (ctype[n[k]] != AIR || ctype[n[k] - off] != AIR) { d += w[k]; pic += w[k] * f[n[k]]; corr += w[k] * (f[n[k]] - pf[n[k]]); }
		if (d > 0) {
			int32_t v = comp ? pvy[i] : pvx[i];
			v = (pic / d + 31 * (v + corr / d)) / 32;         // 3% PIC (smooth) + 97% FLIP (lively, low viscosity)
			if (comp) pvy[i] = clampi(v, -3900, 3900); else pvx[i] = clampi(v, -3900, 3900);
		}
	}
}

static void sim_step(void) {
	// gravity in display coordinates (row 0 is the top when the USB-C port is on the right); 1 g = 190 per step^2
	int32_t gx = flip_x ? acc[0] : -acc[0], gy = -acc[1];
	if (!acc_ok) { gx = 0; gy = 1024; }
	gx = (gx * 190) >> 10; gy = (gy * 190) >> 10;
	sim_integrate(gx, gy);
	sim_bin();
	sim_push_apart();
	sim_to_grid();
	sim_solve();
	sim_from_grid();
	for (int y = 0; y < H; y++) {
		uint16_t row = 0;
		for (int x = 0; x < W; x++) {
			int c = (x + 1) * NY + (y + 1);
			// lit if the cell holds liquid, or is a one-cell gap inside the liquid (3 of its 4 neighbours are liquid or wall)
			if (ctype[c] == FLUID || (ctype[c - NY] != AIR) + (ctype[c + NY] != AIR) + (ctype[c - 1] != AIR) + (ctype[c + 1] != AIR) >= 3) row |= 1 << x;
		}
		fb[y] = row;
	}
}

// ================================================================ main
enum { MODE_WAVE, MODE_LOGO };
static int mode = MODE_WAVE;
static uint32_t step_us, idle_steps;
#define STEP_US 13333                   // 75 simulation steps per second
#define SLEEP_STEPS (10 * 75)           // sleep after 10 s without movement

// The XIAO runs the Biscuit node firmware, patched (see patch-biscuit.py) to announce on its UART when
// the phone app connects or disconnects over Bluetooth. Those announcements switch the display to the
// logo and back to the liquid. They carry no line ending, so the incoming text is matched as it arrives.
// Our own commands are a 0x01 byte followed by one character (0x01 never occurs in log text).
static int ends_with(const char *buf, int len, const char *tail) {
	int n = 0; while (tail[n]) n++;
	if (len < n) return 0;
	for (int i = 0; i < n; i++) if (buf[len - n + i] != tail[i]) return 0;
	return 1;
}
static void set_mode(int m) { mode = m; idle_steps = 0; display_on = 1; }
static void handle_text(const char *b, int len) {
	if (ends_with(b, len, "app connected - discovery paused")) set_mode(MODE_LOGO);
	else if (ends_with(b, len, "app disconnected - discovery resumed")) set_mode(MODE_WAVE);
	else if (ends_with(b, len, "restored IRK")) set_mode(MODE_WAVE);      // Bluetooth-stack line seen on every disconnect: a second cue
	else if (ends_with(b, len, "ESP-ROM:")) set_mode(MODE_WAVE);          // the XIAO restarted
}
static void command(int c) {
	if (c == 'L') set_mode(MODE_LOGO);
	else if (c == 'W') set_mode(MODE_WAVE);
	else if (c >= '0' && c <= '9') set_bright(c - '0');
	else if (c == 'X') flip_x ^= 1;
	else if (c == 'Z') { RXLOG->total = 0; RXLOG->errors = 0; }
	else if (c == 'G') {
		static const char hx[] = "0123456789abcdef";
		uint32_t tot = RXLOG->total, nf = tot < FIRST_N ? tot : FIRST_N, nl = tot < LAST_N ? tot : LAST_N;
		uputs("total "); uputi(tot); uputs(" errors "); uputi(RXLOG->errors); uputs("\nfirst ");
		for (uint32_t i = 0; i < nf; i++) { uint8_t b = RXLOG->first[i]; uputc(hx[b >> 4]); uputc(hx[b & 15]); }
		uputs("\nlast ");
		for (uint32_t i = 0; i < nl; i++) { uint8_t b = RXLOG->last[(tot - nl + i) % LAST_N]; uputc(hx[b >> 4]); uputc(hx[b & 15]); }
		uputs("\nend\n");
	}
	else if (c == 'D') { for (int y = 0; y < H; y++) { for (int x = 0; x < W; x++) uputc((fb[y] >> x & 1) ? '#' : '.'); uputc('\n'); } }
	else if (c == 'A') { uputs("acc "); uputi(acc[0]); uputc(' '); uputi(acc[1]); uputc(' '); uputi(acc[2]); uputs(acc_ok ? "\n" : " (no sensor)\n"); }
	else if (c == '?') {
		uint32_t t0 = now(), c0 = isr_count; while ((uint32_t)(now() - t0) < US(100000)) { }
		uputs(mode == MODE_LOGO ? "mode logo" : "mode wave"); uputs(" bright "); uputi(bright);
		uputs(" particles "); uputi(np); uputs(" step_us "); uputi(step_us); uputs(" refresh_hz "); uputi((isr_count - c0) * 10 / 8); uputs(" park_us "); uputi(park_ticks / 6);
		uputs(display_on ? "" : " asleep"); uputs(flip_x ? " flip\n" : "\n");
	}
}
static void handle_uart(void) {
	static char text[64];
	static uint8_t len, esc;
	int c;
	while ((c = uart_get()) >= 0) {
		if (esc) { esc = 0; funPinMode(PA9, 0x9); command(c); }       // someone is talking to us: enable TX
		else if (c == 1) esc = 1;
		else if (c < 32 || c > 126) len = 0;
		else {
			if (len == sizeof(text)) { for (int i = 0; i < 32; i++) text[i] = text[i + 32]; len = 32; }   // keep the recent half
			text[len++] = c;
			handle_text(text, len);
		}
	}
}

int main() {
	SystemInit();
	funGpioInitAll();
	pb_off();
	GPIOB->OUTDR = 0;
	if (RXLOG->magic != RXLOG_MAGIC) { RXLOG->magic = RXLOG_MAGIC; RXLOG->total = 0; RXLOG->errors = 0; }
	uart_init();
	acc_init();
	sim_init();
	set_bright(bright);
	display_init();

	uint32_t next = now(), tick = 0;
	int16_t last[3] = { 0, 0, 0 };
	for (;;) {
		handle_uart();
		acc_read();
		// movement detection for sleep / wake
		int moved = 0;
		for (int i = 0; i < 3; i++) { int d = acc[i] - last[i]; if (d > 45 || d < -45) moved = 1; }
		if (moved) { for (int i = 0; i < 3; i++) last[i] = acc[i]; idle_steps = 0; if (mode == MODE_WAVE) display_on = 1; }
		else if (idle_steps < 0xffff) idle_steps++;

		if (mode == MODE_LOGO) {
			uint32_t f = (tick / 6) % LOGO_FRAMES;            // 80 ms per frame, one turn every 2 seconds
			for (int y = 0; y < H; y++) fb[y] = logo[f][y];
			display_on = 1;
		} else if (idle_steps >= SLEEP_STEPS) {
			display_on = 0;                                   // asleep: just keep watching the accelerometer
		} else {
			uint32_t t0 = now();
			sim_step();
			step_us = (uint32_t)(now() - t0) / DELAY_US_TIME;
		}
		tick++;
		next += US(STEP_US);
		if ((int32_t)(next - now()) < 0) next = now();        // running behind: don't try to catch up
		while ((int32_t)(next - now()) > 0) handle_uart();
	}
}
