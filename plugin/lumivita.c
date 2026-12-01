/*
 * lumivita.skprx - PS Vita LED pattern engine (kernel plugin)
 *
 * Controls the PS button LED (gpio port0 pin7) and game card LED
 * (gpio port0 pin6) by polling a command file written by the
 * LumiVita .vpk app:
 *
 *   ux0:data/lumivita/cmd.bin   (fallback: ur0:data/lumivita/cmd.bin)
 *
 * Command file format (16 bytes, little endian):
 *   u32 magic    = 0x494D554C ("LUMI")
 *   u32 version  = 1
 *   u8  mask     = bit0: PS button LED, bit1: cart LED,
 *                  bit2: EQ audio processing on/off
 *   u8  pattern  = 0..11
 *   u16 period   = unit duration ms, 0 = pattern default
 *   u8  duty     = EQ band0 gain 0-100 (PAT_EQ only)
 *   u8  flags    = EQ band1 gain 0-100
 *   u8  rsv[4]   = EQ band2..5 gains 0-100; all six zero = flat
 *
 * PAT_EQ: 6-band equalizer applied to the audio path itself
 * (bands: <150, 150-400, 400-1k, 1k-2.5k, 2.5k-6k, >6k Hz).
 * The LED follows the loudest gain-weighted band.
 *
 * Install: copy lumivita.skprx to ux0:tai/ (or ur0:tai/) and add
 *   *KERNEL
 *   ux0:tai/lumivita.skprx
 * to taiHEN config.txt, then reboot.
 */

#include <psp2common/types.h>
#include <psp2common/kernel/modulemgr.h>
#include <psp2kern/kernel/threadmgr.h>
#include <psp2kern/kernel/threadmgr/misc.h>
#include <psp2kern/kernel/sysmem/data_transfers.h>
#include <psp2kern/kernel/suspend.h>
#include <psp2kern/lowio/gpio.h>
#include <psp2kern/io/fcntl.h>
#include <vitasdk/build_utils.h>
#include "taihen.h"

/* kernel env has no libc memset - stop gcc emitting it for init loops */
#pragma GCC optimize("no-tree-loop-distribute-patterns")

void _start() __attribute__((weak, alias("module_start")));

#define LUMI_MAGIC   0x494D554Cu
#define LUMI_VERSION 1u

#define TICK_US      10000u   /* 10 ms engine tick */
#define POLL_TICKS   10u      /* re-read cmd file every 100 ms */

/* gpio pins (bus 0) */
#define PIN_CART     6
#define PIN_PSBTN    7

/* pattern ids */
#define PAT_STOCK    0
#define PAT_OFF      1
#define PAT_SOLID    2
#define PAT_BLINK    3
#define PAT_FAST     4
#define PAT_STROBE   5
#define PAT_HEART    6
#define PAT_DOUBLE   7
#define PAT_SOS      8
#define PAT_REACTIVE 9
#define PAT_BASS     10
#define PAT_EQ       11
#define PAT_COUNT    12

/* mask bits: 0-1 = LED targets, bit2 = EQ audio enable (PAT_EQ gains) */
#define MASK_PSBTN   0x01
#define MASK_CART    0x02
#define MASK_EQAUDIO 0x04

typedef struct {
	SceUInt    magic;
	SceUInt    version;
	SceUChar8   mask;
	SceUChar8   pattern;
	SceUShort16  period;
	SceUChar8   duty;
	SceUChar8   flags;
	SceUChar8   rsv[4];
} LumiCmd;
VITASDK_BUILD_ASSERT_EQ(16, LumiCmd);

typedef struct {
	SceUInt16 on;    /* units */
	SceUInt16 off;   /* units */
} Seg;

static const char * const CMD_PATHS[2] = {
	"ux0:data/lumivita/cmd.bin",
	"ur0:data/lumivita/cmd.bin",
};

/* segment tables in "unit" ticks; unit ms comes from cmd.period or default */
static const Seg P_BLINK[]  = {{1, 1}};
static const Seg P_FAST[]   = {{1, 1}};
static const Seg P_STROBE[] = {{1, 1}};
static const Seg P_HEART[]  = {{1, 1}, {1, 11}};              /* lub-dub + rest */
static const Seg P_DOUBLE[] = {{1, 1}, {1, 1}, {0, 9}};       /* two blinks, pause */
static const Seg P_SOS[]    = {{1, 1}, {1, 1}, {1, 3},        /* ... */
				   {3, 1}, {3, 1}, {3, 3},        /* --- */
				   {1, 1}, {1, 1}, {1, 7}};       /* ... + word gap */

static const Seg * const PAT_TERMS[PAT_COUNT] = {
	NULL, P_BLINK, P_BLINK, P_BLINK, P_FAST, P_STROBE,
	P_HEART, P_DOUBLE, P_SOS, NULL, NULL, NULL,
};
static const SceUInt16 PAT_COUNTS[PAT_COUNT] = {
	0, 1, 1, 1, 1, 1, 2, 3, 9, 0, 0, 0,
};
static const SceUInt16 PAT_UNIT_MS[PAT_COUNT] = {
	0, 900, 900, 900, 240, 150, 140, 180, 100, 0, 0, 0,
};

static LumiCmd cmd;
static int cmd_valid;

static SceUInt tick;
static SceUID thread_id = -1;

static int cur_on;
static SceUInt seg_idx;
static SceUInt seg_start;

/* nonzero while an active pattern owns at least one LED pin */
static int owned;
static int hooked;
static volatile int suspended;

static tai_hook_ref_t ref_gpio_set, ref_gpio_clear;
static SceUID tai_set_uid = -1, tai_clear_uid = -1;

/* true when the OS is trying to drive a pin our pattern owns */
static int pin_owned(int bus, int port)
{
	if (!owned || suspended || bus != 0)
		return 0;
	if (port == PIN_PSBTN)
		return (cmd.mask & MASK_PSBTN) != 0;
	if (port == PIN_CART)
		return (cmd.mask & MASK_CART) != 0;
	return 0;
}

static int hook_gpio_set(int bus, int port)
{
	if (pin_owned(bus, port))
		return 0;   /* swallow: pretend success, keep our state */
	return TAI_CONTINUE(int, ref_gpio_set, bus, port);
}

static int hook_gpio_clear(int bus, int port)
{
	if (pin_owned(bus, port))
		return 0;
	return TAI_CONTINUE(int, ref_gpio_clear, bus, port);
}

/* call the ORIGINAL gpio functions, bypassing our own hooks */
static void gpio_set_orig(int bus, int pin)
{
	if (hooked)
		TAI_CONTINUE(int, ref_gpio_set, bus, pin);
	else
		ksceGpioPortSet(bus, pin);
}

static void gpio_clear_orig(int bus, int pin)
{
	if (hooked)
		TAI_CONTINUE(int, ref_gpio_clear, bus, pin);
	else
		ksceGpioPortClear(bus, pin);
}

/* drive the masked pins independently: on_ps -> PS button, on_cart -> cart.
 * The taiHEN hooks on ksceGpioPortSet/Clear stop the OS from fighting us;
 * these calls go straight to the originals. */
static void drive2(int on_ps, int on_cart)
{
	if (cmd.mask & MASK_PSBTN) {
		if (on_ps) gpio_set_orig(0, PIN_PSBTN);
		else       gpio_clear_orig(0, PIN_PSBTN);
	}
	if (cmd.mask & MASK_CART) {
		if (on_cart) gpio_set_orig(0, PIN_CART);
		else         gpio_clear_orig(0, PIN_CART);
	}
	owned = 1;
}

static void drive(int on)
{
	drive2(on, on);
}

static void release_pins(void)
{
	/* hand the LEDs back to the system; leave them ON (normal awake look) */
	gpio_set_orig(0, PIN_PSBTN);
	gpio_set_orig(0, PIN_CART);
	owned = 0;
}

/* ------------------------------------------------------------------ *
 * Audio-reactive mode (PAT_REACTIVE)
 *
 * Hooks sceAudioOutOutput/OpenPort/SetConfig/ReleasePort in the
 * userland SceAudio module (KERNEL_PID => every process). The Output
 * hook measures PCM energy per port; the LED thread turns it into a
 * PWM brightness level. We never modify the audio path.
 * ------------------------------------------------------------------ */

/* SceAudio export NIDs (same as EQVita) */
#define NID_AUDIO_OUT       0x02DB3F5F
#define NID_AUDIO_OPEN      0x5BC341E4
#define NID_AUDIO_SETCONF   0xB8BA0D07
#define NID_AUDIO_RELEASE   0x69E2E6B5
#define AUDIO_LIB_NID       0x438BB957

/* per-(pid,port) config: packed u32 = len | channels<<16 | valid<<24.
 * len <= 65472 fits u16; single-word access => no tearing. */
#define AUDIO_PORT_SLOTS    128
#define AUDIO_CFG_VALID     0x01000000u
#define AUDIO_MAX_FRAMES    1024   /* hard cap on samples measured per call */
#define AUDIO_MIN_LEN       64     /* SCE_AUDIO_MIN_LEN */
#define AUDIO_MAX_LEN       8192

typedef struct {
	SceUID     pid;
	SceUShort16 port;
	SceUShort16 pad;
	SceUInt32  cfg;      /* packed, see above */
} AudioPortEnt;

static AudioPortEnt audio_ports[AUDIO_PORT_SLOTS];

static volatile SceUInt32 audio_peak;    /* max rms seen since last read */
static volatile SceUInt32 audio_band[6]; /* per-band rms for PAT_EQ LED */
static volatile SceUInt32 audio_seq;     /* increments per measured buffer */
static volatile int audio_busy;          /* scratch exclusion + recursion guard */
static SceInt16 audio_scratch[AUDIO_MAX_FRAMES];
static SceInt64 audio_lpf[5];            /* EQ band-split one-pole states, Q16 */

/* 6-band EQ: 5 one-pole low-passes at ~150/400/1k/2.5k/6k Hz
 * (alpha = 1-exp(-2*pi*fc/48000), Q16). Bands are differences of
 * adjacent low-pass outputs; top band = x - lp5. */
#define EQ_BANDS     6
#define EQ_ALPHA0    1274    /* ~150 Hz */
#define EQ_ALPHA1    3342    /* ~400 Hz */
#define EQ_ALPHA2    8033    /* ~1 kHz  */
#define EQ_ALPHA3    18279   /* ~2.5 kHz */
#define EQ_ALPHA4    35647   /* ~6 kHz  */
static const SceUInt32 EQ_ALPHAS[5] = {
	EQ_ALPHA0, EQ_ALPHA1, EQ_ALPHA2, EQ_ALPHA3, EQ_ALPHA4
};

/* EQ band gains 0-100 (%); all-zero raw bytes mean flat (100) */
static SceInt32 eq_gain[EQ_BANDS];
static volatile int eq_active;          /* PAT_EQ selected & cmd valid */

/* EQ processing scratch: frames*channels int16, capped.
 * 8192 covers 4096-frame stereo ports (same ceiling as EQVita);
 * anything larger plays unmodified rather than risking a stall. */
#define EQ_MAX_SAMPLES 8192
static SceInt16 eq_buf[EQ_MAX_SAMPLES];
static SceInt64 eq_lp[2][5];            /* per-channel filter states */
static int eq_flat = 1;                 /* all gains 100 -> bypass DSP */

static tai_hook_ref_t ref_audio_out, ref_audio_open, ref_audio_setconf, ref_audio_rel;
static SceUID tai_audio_out_uid = -1, tai_audio_open_uid = -1;
static SceUID tai_audio_setconf_uid = -1, tai_audio_rel_uid = -1;
static int audio_hooked;

static SceUInt32 audio_cfg_pack(int len, int channels)
{
	/* reject anything outside sane sceAudioOutOpenPort ranges so a
	 * corrupt/torn entry can never make us read past the PCM buffer */
	if (len < AUDIO_MIN_LEN || len > AUDIO_MAX_LEN)
		return 0;
	if (channels < 1 || channels > 2)
		return 0;
	return ((SceUInt32)len) | ((SceUInt32)channels << 16) | AUDIO_CFG_VALID;
}

static void audio_cfg_store(SceUID pid, int port, int len, int mode)
{
	int i, oldest = 0;
	SceUInt32 cfg = audio_cfg_pack(len, mode == 1 ? 2 : 1);
	for (i = 0; i < AUDIO_PORT_SLOTS; i++) {
		if (audio_ports[i].pid == pid && audio_ports[i].port == port) {
			audio_ports[i].cfg = cfg;
			return;
		}
	}
	/* empty slot? */
	for (i = 0; i < AUDIO_PORT_SLOTS; i++) {
		if (!(audio_ports[i].cfg & AUDIO_CFG_VALID)) {
			oldest = i;
			goto fill;
		}
	}
	/* table full: overwrite slot 0 (rare; slight measurement glitch ok) */
	oldest = 0;
fill:
	audio_ports[oldest].port = (SceUShort16)port;
	audio_ports[oldest].pad = 0;
	audio_ports[oldest].pid = pid;
	audio_ports[oldest].cfg = cfg;         /* publish last */
}

static void audio_cfg_clear(SceUID pid, int port)
{
	int i;
	for (i = 0; i < AUDIO_PORT_SLOTS; i++) {
		if (audio_ports[i].pid == pid && audio_ports[i].port == port) {
			audio_ports[i].cfg = 0;
			return;
		}
	}
}

static SceUInt32 audio_cfg_lookup(SceUID pid, int port, int *frames, int *channels)
{
	int i;
	for (i = 0; i < AUDIO_PORT_SLOTS; i++) {
		SceUInt32 c;
		if (audio_ports[i].pid != pid || audio_ports[i].port != port)
			continue;
		c = audio_ports[i].cfg;
		if (!(c & AUDIO_CFG_VALID))
			return 0;
		*frames = c & 0xFFFF;
		*channels = (c >> 16) & 3;
		return c;
	}
	return 0;
}

static SceUInt32 isqrt32(SceUInt32 x)
{
	SceUInt32 r = 0, bit = 1u << 30;
	while (bit > x) bit >>= 2;
	while (bit) {
		if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
		else             { r >>= 1; }
		bit >>= 2;
	}
	return r;
}

/* runs in the audio-calling thread: must be fast, never sleep.
 * Measures full-range rms plus per-band rms for the EQ display. */
static void audio_measure(int port, const void *buf)
{
	SceInt16 *s = audio_scratch;
	SceUID pid;
	int frames = 0, channels = 0, n, i, k;
	SceUInt64 sum = 0, bsum[EQ_BANDS];
	SceInt32 v[5];
	SceUInt32 mean, rms;

	for (k = 0; k < EQ_BANDS; k++)
		bsum[k] = 0;
	if (!buf || suspended)
		return;
	pid = ksceKernelGetProcessId();
	if (pid < 0)
		return;
	if (!audio_cfg_lookup(pid, port, &frames, &channels))
		return;

	n = frames * channels;
	if (n <= 0)
		return;
	if (n > AUDIO_MAX_FRAMES)
		n = AUDIO_MAX_FRAMES;   /* partial read is always in-bounds */

	/* user memory is NOT mapped in this context - must copy through
	 * ksceKernelCopyFromUser into kernel scratch (same as EQVita) */
	if (ksceKernelCopyFromUser(audio_scratch, buf,
				   (SceSize)n * sizeof(SceInt16)) < 0)
		return;

	for (i = 0; i < n; i++) {
		SceInt32 x = s[i];
		SceInt32 band[EQ_BANDS];
		SceUInt32 a;
		for (k = 0; k < 5; k++)
			audio_lpf[k] += ((SceInt64)((x << 16) - audio_lpf[k]) *
					 EQ_ALPHAS[k]) >> 16;
		for (k = 0; k < 5; k++)
			v[k] = (SceInt32)(audio_lpf[k] >> 16);
		band[0] = v[0];
		for (k = 1; k < 5; k++)
			band[k] = v[k] - v[k - 1];
		band[5] = x - v[4];

		a = x < 0 ? (SceUInt32)(-x) : (SceUInt32)x;
		sum += (SceUInt64)a * a;
		for (k = 0; k < EQ_BANDS; k++) {
			a = band[k] < 0 ? (SceUInt32)(-band[k])
					: (SceUInt32)band[k];
			bsum[k] += (SceUInt64)a * a;
		}
	}
	mean = (SceUInt32)(sum / (SceUInt64)n);
	rms = isqrt32(mean);
	if (rms > audio_peak)
		audio_peak = rms;
	for (k = 0; k < EQ_BANDS; k++) {
		SceUInt32 br = isqrt32((SceUInt32)(bsum[k] / (SceUInt64)n));
		if (br > audio_band[k])
			audio_band[k] = br;
	}
	audio_seq++;
}

/* PAT_EQ: actually equalize the audio - copy the user buffer in,
 * run each channel through the band bank with per-band gains,
 * copy back. Runs before TAI_CONTINUE so the hardware consumes
 * the processed signal. */
static void eq_process(int port, const void *buf)
{
	SceUID pid;
	int frames = 0, channels = 0, n, f, c, k;
	SceSize bytes;

	if (eq_flat || suspended)
		return;
	pid = ksceKernelGetProcessId();
	if (pid < 0)
		return;
	if (!audio_cfg_lookup(pid, port, &frames, &channels))
		return;
	if (channels < 1 || channels > 2)
		return;
	n = frames * channels;
	if (n <= 0 || n > EQ_MAX_SAMPLES)
		return;   /* oversized buffer: leave audio untouched */
	bytes = (SceSize)n * sizeof(SceInt16);
	if (ksceKernelCopyFromUser(eq_buf, buf, bytes) < 0)
		return;

	for (f = 0; f < frames; f++) {
		for (c = 0; c < channels; c++) {
			int idx = f * channels + c;
			SceInt32 x = eq_buf[idx];
			SceInt32 v[5], band[EQ_BANDS];
			SceInt64 acc = 0;
			SceInt32 y;
			for (k = 0; k < 5; k++)
				eq_lp[c][k] += ((SceInt64)((x << 16) - eq_lp[c][k]) *
						EQ_ALPHAS[k]) >> 16;
			for (k = 0; k < 5; k++)
				v[k] = (SceInt32)(eq_lp[c][k] >> 16);
			band[0] = v[0];
			for (k = 1; k < 5; k++)
				band[k] = v[k] - v[k - 1];
			band[5] = x - v[4];
			for (k = 0; k < EQ_BANDS; k++)
				acc += (SceInt64)eq_gain[k] * band[k];
			y = (SceInt32)(acc / 100);
			if (y > 32767) y = 32767;
			else if (y < -32768) y = -32768;
			eq_buf[idx] = (SceInt16)y;
		}
	}
	ksceKernelCopyToUser((void *)buf, eq_buf, bytes);
}

static volatile SceUInt32 audio_calls;

static int hook_audio_output(int port, const void *buf)
{
	int ret;
	/* one lock guards both scratch buffers and prevents reentrancy.
	 * EQ runs BEFORE the original so it sees (and rewrites) the
	 * buffer the hardware will consume; measure then reads the
	 * already-processed audio. */
	if (buf && !suspended &&
	    !__sync_lock_test_and_set(&audio_busy, 1)) {
		if (eq_active)
			eq_process(port, buf);
		audio_measure(port, buf);
		__sync_lock_release(&audio_busy);
	}
	ret = TAI_CONTINUE(int, ref_audio_out, port, buf);
	audio_calls++;
	return ret;
}

static int hook_audio_open(int type, int len, int freq, int mode)
{
	int ret = TAI_CONTINUE(int, ref_audio_open, type, len, freq, mode);
	if (ret >= 0)
		audio_cfg_store(ksceKernelGetProcessId(), ret, len, mode);
	return ret;
}

static int hook_audio_setconf(int port, SceSize len, int freq, int mode)
{
	int ret = TAI_CONTINUE(int, ref_audio_setconf, port, len, freq, mode);
	if (ret >= 0)
		audio_cfg_store(ksceKernelGetProcessId(), port, (int)len, mode);
	return ret;
}

static int hook_audio_release(int port)
{
	int ret = TAI_CONTINUE(int, ref_audio_rel, port);
	audio_cfg_clear(ksceKernelGetProcessId(), port);
	return ret;
}

static int install_audio_hooks(void)
{
	if (tai_audio_out_uid < 0)
		tai_audio_out_uid = taiHookFunctionExportForKernel(KERNEL_PID,
			&ref_audio_out, "SceAudio", AUDIO_LIB_NID,
			NID_AUDIO_OUT, hook_audio_output);
	if (tai_audio_open_uid < 0)
		tai_audio_open_uid = taiHookFunctionExportForKernel(KERNEL_PID,
			&ref_audio_open, "SceAudio", AUDIO_LIB_NID,
			NID_AUDIO_OPEN, hook_audio_open);
	if (tai_audio_setconf_uid < 0)
		tai_audio_setconf_uid = taiHookFunctionExportForKernel(KERNEL_PID,
			&ref_audio_setconf, "SceAudio", AUDIO_LIB_NID,
			NID_AUDIO_SETCONF, hook_audio_setconf);
	if (tai_audio_rel_uid < 0)
		tai_audio_rel_uid = taiHookFunctionExportForKernel(KERNEL_PID,
			&ref_audio_rel, "SceAudio", AUDIO_LIB_NID,
			NID_AUDIO_RELEASE, hook_audio_release);
	audio_hooked = (tai_audio_out_uid >= 0 && tai_audio_open_uid >= 0 &&
			tai_audio_setconf_uid >= 0 && tai_audio_rel_uid >= 0);
	return audio_hooked;
}

static SceUID try_open_cmd(void)
{
	SceUID fd;
	int i;
	for (i = 0; i < 2; i++) {
		fd = ksceIoOpen(CMD_PATHS[i], SCE_O_RDONLY, 0);
		if (fd > 0)
			return fd;
	}
	return -1;
}

static void poll_cmd(void)
{
	LumiCmd tmp;
	SceUID fd = try_open_cmd();
	int n;
	if (fd < 0)
		return;
	n = ksceIoRead(fd, &tmp, sizeof(tmp));
	ksceIoClose(fd);
	if (n < (int)sizeof(tmp))
		return;
	if (tmp.magic != LUMI_MAGIC || tmp.version != LUMI_VERSION)
		return;
	if (tmp.pattern >= PAT_COUNT || (tmp.mask & 0xF8))
		return;
	if (tmp.pattern != cmd.pattern || tmp.mask != cmd.mask ||
	    tmp.period != cmd.period || !cmd_valid) {
		cmd = tmp;
		cmd_valid = 1;
		cur_on = 0;
		seg_idx = 0;
		seg_start = tick;
		if (cmd.pattern == PAT_STOCK)
			release_pins();
	}

	/* EQ band gains ride in the spare cmd bytes (duty, flags, rsv).
	 * Re-parsed every poll so slider edits apply live. All six
	 * zero means flat (keeps old cmd files working). */
	{
		const SceUChar8 *g = &tmp.duty;
		int allzero = 1, k;
		for (k = 0; k < EQ_BANDS; k++)
			if (g[k]) { allzero = 0; break; }
		eq_flat = 1;
		for (k = 0; k < EQ_BANDS; k++) {
			SceInt32 v = allzero ? 100 : g[k];
			if (v > 100) v = 100;
			eq_gain[k] = v;
			if (v != 100) eq_flat = 0;
		}
	}
	eq_active = cmd_valid && (cmd.mask & MASK_EQAUDIO);
}

/* reactive-mode state: envelope follower + PWM phase */
#define PWM_PERIOD   16u     /* fast ticks per PWM cycle (~32 ms) */
#define LEVEL_FULL   8000u   /* rms at full brightness (was pegged at 5000) */
#define IDLE_TICKS   1500u   /* ~3 s of silence -> idle pulse */
#define BASS_GAIN    2       /* sub band is quiet; compensate */
#define EQ_LED_GAIN  2       /* narrow bands carry less energy */

static SceUInt32 audio_lvl, audio_lvl2;
static SceUInt32 last_audio_seq;
static SceUInt   idle_ticks;

static void reactive_tick(void)
{
	SceUInt32 pk = audio_peak;
	SceUInt32 bands[EQ_BANDS];
	SceUInt32 lvl_ps, lvl_cart, duty_ps, duty_ct;
	int on_ps, on_ct, idle, k;

	/* snapshot band peaks BEFORE clearing them (same as audio_peak) */
	for (k = 0; k < EQ_BANDS; k++)
		bands[k] = audio_band[k];
	audio_peak = 0;
	for (k = 0; k < EQ_BANDS; k++)
		audio_band[k] = 0;
	if (audio_seq != last_audio_seq) {
		last_audio_seq = audio_seq;
		idle_ticks = 0;
	} else if (idle_ticks < IDLE_TICKS) {
		idle_ticks++;
	}
	idle = idle_ticks >= IDLE_TICKS;

	switch (cmd.pattern) {
	case PAT_BASS:
		lvl_ps = lvl_cart = bands[0] * BASS_GAIN;
		break;
	case PAT_EQ: {
		/* LED follows the loudest gain-weighted band */
		SceUInt32 best = 0;
		for (k = 0; k < EQ_BANDS; k++) {
			SceUInt32 w = bands[k] * (SceUInt32)eq_gain[k] / 100;
			if (w > best)
				best = w;
		}
		lvl_ps = lvl_cart = best * EQ_LED_GAIN;
		break;
	}
	default:                        /* PAT_REACTIVE: full-range mix */
		lvl_ps = lvl_cart = pk;
		break;
	}

	/* envelopes: instant attack, ~130 ms decay */
	if (lvl_ps > audio_lvl) audio_lvl = lvl_ps;
	else                    audio_lvl -= audio_lvl >> 5;
	if (lvl_cart > audio_lvl2) audio_lvl2 = lvl_cart;
	else                      audio_lvl2 -= audio_lvl2 >> 5;

	if (idle) {
		/* no audio for a while: gentle 0.5 Hz pulse so it looks alive */
		on_ps = on_ct = ((tick / 100) & 1) == 0;
	} else {
		duty_ps = audio_lvl  >= LEVEL_FULL ? PWM_PERIOD
		         : (audio_lvl  * PWM_PERIOD) / LEVEL_FULL;
		duty_ct = audio_lvl2 >= LEVEL_FULL ? PWM_PERIOD
		         : (audio_lvl2 * PWM_PERIOD) / LEVEL_FULL;
		on_ps = (tick % PWM_PERIOD) < duty_ps;
		on_ct = (tick % PWM_PERIOD) < duty_ct;
	}
	drive2(on_ps, on_ct);

	/* install audio hooks lazily: SceAudio may not exist at boot,
	 * and resolving exports against a missing module can crash.
	 * By the time Reactive is selected, audio is definitely up. */
	if (!audio_hooked && (tick % 50) == 0)
		install_audio_hooks();
}

static void engine_tick(void)
{
	SceUInt unit_ms, dur_ms, elapsed_ms;
	const Seg *segs;
	SceUInt nseg;

	if (!cmd_valid)
		return;

	switch (cmd.pattern) {
	case PAT_STOCK:
		return;
	case PAT_OFF:
		drive(0);
		return;
	case PAT_SOLID:
		drive(1);
		return;
	case PAT_REACTIVE:
	case PAT_BASS:
	case PAT_EQ:
		reactive_tick();
		return;
	default:
		break;
	}

	unit_ms = cmd.period ? cmd.period : PAT_UNIT_MS[cmd.pattern];
	segs = PAT_TERMS[cmd.pattern];
	nseg = PAT_COUNTS[cmd.pattern];

	elapsed_ms = (tick - seg_start) * (TICK_US / 1000);
	dur_ms = (cur_on ? segs[seg_idx].on : segs[seg_idx].off) * unit_ms;

	if (elapsed_ms >= dur_ms) {
		if (cur_on) {
			cur_on = 0;
			seg_start = tick;
		} else {
			seg_idx = (seg_idx + 1) % nseg;
			/* on==0 segments are pure silence: stay dark for their off time */
			cur_on = segs[seg_idx].on > 0 ? 1 : 0;
			seg_start = tick;
		}
	}

	drive(cur_on);
}

/* system sleep/resume: while suspended the OS must drive the LEDs
 * freely (power sequencing), so we release ownership and let the
 * engine sleep. On resume the pattern simply continues. */
static int sys_event_handler(int resume, int eventid, void *args, void *opt)
{
	(void)eventid; (void)args; (void)opt;
	suspended = (resume == 0);
	if (suspended)
		owned = 0;
	return 0;
}

static volatile int stop_flag;

static int led_thread(SceSize args, void *argp)
{
	SceUInt delay;
	(void)args; (void)argp;
	for (;;) {
		if (stop_flag)
			break;
		if (suspended) {
			ksceKernelDelayThread(50000);
			continue;
		}
		tick++;
		if (cmd_valid && (cmd.pattern == PAT_REACTIVE ||
				  cmd.pattern == PAT_BASS ||
				  cmd.pattern == PAT_EQ)) {
			/* 2 ms tick while reactive: smoother PWM + faster cmd poll */
			if ((tick % 5) == 0)
				poll_cmd();
			delay = 2000;
		} else {
			if ((tick % POLL_TICKS) == 0)
				poll_cmd();
			delay = TICK_US;
		}
		engine_tick();
		ksceKernelDelayThread(delay);
	}
	ksceKernelExitDeleteThread(0);
	return 0;
}

int module_start(SceSize argc, const void *args)
{
	static const char * const ENABLE_PATHS[2] = {
		"ux0:data/lumivita/enable",
		"ur0:data/lumivita/enable",
	};
	int i, enabled = 0;
	(void)argc; (void)args;

	/* SAFETY GATE: do nothing unless an enable file exists. A broken
	 * plugin build can therefore never hook anything or boot-loop
	 * the console - worst case it silently does nothing. */
	for (i = 0; i < 2; i++) {
		SceUID e = ksceIoOpen(ENABLE_PATHS[i], SCE_O_RDONLY, 0);
		if (e > 0) { ksceIoClose(e); enabled = 1; break; }
	}
	if (!enabled)
		return SCE_KERNEL_START_SUCCESS;

	ksceGpioSetPortMode(0, PIN_PSBTN, SCE_GPIO_PORT_MODE_OUTPUT);
	ksceGpioSetPortMode(0, PIN_CART, SCE_GPIO_PORT_MODE_OUTPUT);

	/* swallow OS writes to LED pins while a pattern owns them */
	tai_set_uid = taiHookFunctionExportForKernel(KERNEL_PID, &ref_gpio_set,
						     "SceLowio", TAI_ANY_LIBRARY,
						     0xD454A584, hook_gpio_set);
	tai_clear_uid = taiHookFunctionExportForKernel(KERNEL_PID, &ref_gpio_clear,
						       "SceLowio", TAI_ANY_LIBRARY,
						       0xF6310435, hook_gpio_clear);
	hooked = (tai_set_uid >= 0 && tai_clear_uid >= 0);

	ksceKernelRegisterSysEventHandler("lumivita", sys_event_handler, NULL);

	thread_id = ksceKernelCreateThread("lumivita_led", led_thread,
					   0x10000100, 0x8000, 0, 0, NULL);
	if (thread_id > 0)
		ksceKernelStartThread(thread_id, 0, NULL);
	return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args)
{
	(void)argc; (void)args;
	if (thread_id > 0) {
		SceUInt t = 0;
		stop_flag = 1;
		ksceKernelWaitThreadEnd(thread_id, NULL, &t);
		thread_id = -1;
	}
	if (hooked) {
		if (tai_set_uid >= 0)
			taiHookReleaseForKernel(tai_set_uid, ref_gpio_set);
		if (tai_clear_uid >= 0)
			taiHookReleaseForKernel(tai_clear_uid, ref_gpio_clear);
		hooked = 0;
	}
	if (audio_hooked) {
		if (tai_audio_out_uid >= 0)
			taiHookReleaseForKernel(tai_audio_out_uid, ref_audio_out);
		if (tai_audio_open_uid >= 0)
			taiHookReleaseForKernel(tai_audio_open_uid, ref_audio_open);
		if (tai_audio_setconf_uid >= 0)
			taiHookReleaseForKernel(tai_audio_setconf_uid, ref_audio_setconf);
		if (tai_audio_rel_uid >= 0)
			taiHookReleaseForKernel(tai_audio_rel_uid, ref_audio_rel);
		audio_hooked = 0;
	}
	release_pins();
	return SCE_KERNEL_STOP_SUCCESS;
}
