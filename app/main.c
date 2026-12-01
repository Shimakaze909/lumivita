/*
 * LumiVita - PS Vita LED controller (Live Area app)
 *
 * Writes ux0:data/lumivita/cmd.bin which the lumivita.skprx
 * kernel plugin polls and translates into GPIO LED patterns.
 *
 * START button quits the app; the LED pattern keeps running.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <psp2/types.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/display.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include "debugScreen.h"
#include "sttext.h"

/* ---- command file format (must match plugin/lumivita.c) ---- */

#define LUMI_MAGIC   0x494D554Cu
#define LUMI_VERSION 1u

#define CMD_DIR      "ux0:data/lumivita"
#define CMD_PATH     "ux0:data/lumivita/cmd.bin"
#define CMD_TMP      "ux0:data/lumivita/cmd.tmp"

enum {
    PAT_STOCK = 0, PAT_OFF, PAT_SOLID, PAT_BLINK, PAT_FAST,
    PAT_STROBE, PAT_HEART, PAT_DOUBLE, PAT_SOS, PAT_REACTIVE, PAT_BASS,
    PAT_EQ, PAT_COUNT
};

enum { M_PS = 0x01, M_CART = 0x02, M_BOTH = 0x03, M_EQ = 0x04 };

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint8_t  mask;
    uint8_t  pattern;
    uint16_t period;
    uint8_t  duty;
    uint8_t  flags;
    uint8_t  rsv[4];
} LumiCmd;

static const char * const PAT_NAMES[PAT_COUNT] = {
    "Stock", "Off", "Solid", "Blink", "Fast",
    "Strobe", "Heartbeat", "Double", "SOS", "Reactive", "Bass", "EQ"
};
static const char * const PAT_DESC[PAT_COUNT] = {
    "system default", "always dark", "always lit",
    "~1s cycle", "quick pulse", "rapid strobe",
    "lub-dub", "two blinks", "morse signal",
    "follows audio volume", "bass only", "low/high split"
};
static const char * const TGT_NAMES[4] = {
    "-", "PS button", "cart slot", "both LEDs"
};

/* ---- pixel ui ---- */

#define PX(r,g,b) (0xFF000000u | ((uint32_t)(b)<<16) | ((uint32_t)(g)<<8) | (uint32_t)(r))

static const uint32_t COL_BG     = PX(7, 9, 16);
static const uint32_t COL_PANEL  = PX(17, 23, 38);
static const uint32_t COL_PILL   = PX(24, 32, 52);
static const uint32_t COL_LINE   = PX(38, 50, 78);
static const uint32_t COL_TEXT   = PX(228, 236, 255);
static const uint32_t COL_DIM    = PX(104, 120, 148);
static const uint32_t COL_ACCENT = PX(77, 163, 255);
static const uint32_t COL_ACCENT2= PX(140, 200, 255);
static const uint32_t COL_SEL    = PX(30, 52, 92);

static uint32_t *FB;

static inline void plot(uint32_t *buf, int x, int y, uint32_t c)
{
    if ((unsigned)x < 960u && (unsigned)y < 544u) buf[y * 960 + x] = c;
}
static inline void pxc(int x, int y, uint32_t c) { plot(FB, x, y, c); }

static void fill(int x0, int y0, int x1, int y1, uint32_t c)
{
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > 960) x1 = 960; if (y1 > 544) y1 = 544;
    for (int y = y0; y < y1; y++) {
        uint32_t *r = FB + y * 960 + x0;
        for (int x = x0; x < x1; x++) *r++ = c;
    }
}

static void rrect(int x0, int y0, int x1, int y1, int r, uint32_t c)
{
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            int qx = 0, qy = 0;
            if (x < x0 + r) qx = x0 + r - x;
            else if (x > x1 - 1 - r) qx = x - (x1 - 1 - r);
            if (y < y0 + r) qy = y0 + r - y;
            else if (y > y1 - 1 - r) qy = y - (y1 - 1 - r);
            if (qx * qx + qy * qy <= r * r) pxc(x, y, c);
        }
}

static void hline(int x0, int x1, int y, uint32_t c)
{
    if (y < 0 || y >= 544) return;
    if (x0 < 0) x0 = 0; if (x1 > 960) x1 = 960;
    uint32_t *r = FB + y * 960 + x0;
    for (int x = x0; x < x1; x++) *r++ = c;
}

/* ---- command file ---- */

/* EQ band gains 0-100 (%), packed into the cmd spare bytes.
 * All-zero means flat to the plugin, so defaults are explicit 100s. */
static uint8_t eq_gain[6] = {100, 100, 100, 100, 100, 100};
static int eq_edit;             /* EQ slider editor visible */

static void eq_gains_unpack(const LumiCmd *c)
{
    const uint8_t *g = &c->duty;   /* duty, flags, rsv[0..3] contiguous */
    int allzero = 1;
    for (int i = 0; i < 6; i++)
        if (g[i]) { allzero = 0; break; }
    for (int i = 0; i < 6; i++) {
        int v = allzero ? 100 : g[i];
        eq_gain[i] = v > 100 ? 100 : (uint8_t)v;
    }
}

static void cmd_read(LumiCmd *out)
{
    memset(out, 0, sizeof(*out));
    FILE *f = fopen(CMD_PATH, "rb");
    if (!f) { out->magic = LUMI_MAGIC; out->version = LUMI_VERSION;
              out->mask = M_BOTH; out->pattern = PAT_STOCK; return; }
    LumiCmd tmp;
    size_t n = fread(&tmp, 1, sizeof(tmp), f);
    fclose(f);
    if (n == sizeof(tmp) && tmp.magic == LUMI_MAGIC &&
        tmp.version == LUMI_VERSION && tmp.pattern < PAT_COUNT &&
        tmp.mask <= 7) {
        *out = tmp;
        eq_gains_unpack(&tmp);
    } else {
        out->magic = LUMI_MAGIC; out->version = LUMI_VERSION;
        out->mask = M_BOTH; out->pattern = PAT_STOCK;
    }
}

static int cmd_apply(uint8_t mask, uint8_t pattern)
{
    sceIoMkdir(CMD_DIR, 0777);
    LumiCmd c;
    memset(&c, 0, sizeof(c));
    c.magic = LUMI_MAGIC;
    c.version = LUMI_VERSION;
    c.mask = mask;
    c.pattern = pattern;
    c.period = 0;
    c.duty = eq_gain[0];
    c.flags = eq_gain[1];
    c.rsv[0] = eq_gain[2];
    c.rsv[1] = eq_gain[3];
    c.rsv[2] = eq_gain[4];
    c.rsv[3] = eq_gain[5];

    FILE *f = fopen(CMD_TMP, "wb");
    if (!f) return -1;
    size_t w = fwrite(&c, 1, sizeof(c), f);
    fclose(f);
    if (w != sizeof(c)) { sceIoRemove(CMD_TMP); return -1; }
    sceIoRemove(CMD_PATH);
    return sceIoRename(CMD_TMP, CMD_PATH);
}

extern unsigned char PLUGIN_SKPRX[];
extern unsigned int PLUGIN_SKPRX_len;

/* ---- kernel driver self-install ----
 * The .skprx ships inside this app. On first run we drop it into
 * ux0:tai/, create the enable file, and merge our line into the
 * taiHEN config (ux0:tai/config.txt shadows ur0:, so we edit
 * whichever file is authoritative). A reboot activates it. */

#define DRV_SKPRX   "ux0:tai/lumivita.skprx"
#define DRV_ENABLE  "ux0:data/lumivita/enable"
#define DRV_LINE    "ux0:tai/lumivita.skprx"
#define CFG_UX0     "ux0:tai/config.txt"
#define CFG_UR0     "ur0:tai/config.txt"

static int path_exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int cfg_read(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) return -1;
    n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (int)n;
}

/* write buf[0..n) to path with DRV_LINE inserted under *KERNEL
 * (section created at top if missing). 0 ok, <0 write failed. */
static int cfg_write_merged(const char *path, const char *buf, int n)
{
    static char out[32768];
    const char *k = strstr(buf, "*KERNEL");
    int nout;
    if (k) {
        const char *eol = strchr(k, '\n');
        size_t head;
        if (!eol) eol = buf + n;
        head = (size_t)(eol - buf) + (*eol ? 1 : 0);
        nout = snprintf(out, sizeof(out), "%.*s%s\n%s",
                        (int)head, buf, DRV_LINE, buf + head);
    } else {
        nout = snprintf(out, sizeof(out), "*KERNEL\n%s\n%s",
                        DRV_LINE, buf);
    }
    if (nout < 0 || (size_t)nout >= sizeof(out))
        return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(out, 1, (size_t)nout, f);
    fclose(f);
    return 0;
}

static void driver_install(void)
{
    static char buf[16384];
    int n;
    FILE *f;

    sceIoMkdir("ux0:tai", 0777);
    sceIoMkdir(CMD_DIR, 0777);

    f = fopen(DRV_SKPRX, "wb");
    if (f) { fwrite(PLUGIN_SKPRX, 1, PLUGIN_SKPRX_len, f); fclose(f); }
    f = fopen(DRV_ENABLE, "wb");
    if (f) { fputs("1\n", f); fclose(f); }

    if (path_exists(CFG_UX0)) {
        n = cfg_read(CFG_UX0, buf, sizeof(buf));
        if (n >= 0 && !strstr(buf, DRV_LINE))
            cfg_write_merged(CFG_UX0, buf, n);
    } else if (path_exists(CFG_UR0)) {
        n = cfg_read(CFG_UR0, buf, sizeof(buf));
        if (n >= 0 && !strstr(buf, DRV_LINE)) {
            if (cfg_write_merged(CFG_UR0, buf, n) < 0)
                cfg_write_merged(CFG_UX0, buf, n);  /* ur0 ro: mirror */
        }
    } else {
        if (cfg_write_merged(CFG_UR0, "*KERNEL\n", 8) < 0)
            cfg_write_merged(CFG_UX0, "*KERNEL\n", 8);
    }
}

static int driver_ok(void)
{
    static char buf[16384];
    if (!path_exists(DRV_SKPRX) || !path_exists(DRV_ENABLE))
        return 0;
    if (cfg_read(CFG_UX0, buf, sizeof(buf)) >= 0 && strstr(buf, DRV_LINE))
        return 1;
    if (cfg_read(CFG_UR0, buf, sizeof(buf)) >= 0 && strstr(buf, DRV_LINE))
        return 1;
    return 0;
}

/* ---- ui state ---- */

static LumiCmd cur;            /* applied command */
static int drv_ok;

/* layout */
#define ROW_X0   170
#define ROW_X1   790
#define ROW_H    25
#define ROW_GAP  2
#define ROW_Y0   156
#define CHIP_Y0  110
#define CHIP_H   34

static int row_y(int i) { return ROW_Y0 + i * (ROW_H + ROW_GAP); }

static int target_hit(int x, int y)
{
    /* three chips across the top */
    int cw = 180, gap = 16, x0 = (960 - (cw * 3 + gap * 2)) / 2;
    for (int i = 0; i < 3; i++) {
        int cx0 = x0 + i * (cw + gap);
        if (x >= cx0 && x < cx0 + cw && y >= CHIP_Y0 && y < CHIP_Y0 + CHIP_H)
            return i + 1;   /* 1=PS, 2=CART, 3=BOTH */
    }
    return 0;
}

static int preset_hit(int x, int y)
{
    for (int i = 0; i < PAT_COUNT; i++) {
        int ry = row_y(i);
        if (x >= ROW_X0 && x < ROW_X1 && y >= ry && y < ry + ROW_H)
            return i;
    }
    return -1;
}

static void draw_target_chips(void)
{
    int cw = 180, gap = 16, x0 = (960 - (cw * 3 + gap * 2)) / 2;
    for (int i = 0; i < 3; i++) {
        int mask = i == 0 ? M_PS : i == 1 ? M_CART : M_BOTH;
        int cx0 = x0 + i * (cw + gap);
        int sel = (cur.mask == mask);
        rrect(cx0, CHIP_Y0, cx0 + cw, CHIP_Y0 + CHIP_H, 10,
              sel ? COL_SEL : COL_PILL);
        rrect(cx0 + 1, CHIP_Y0 + 1, cx0 + cw - 1, CHIP_Y0 + CHIP_H - 1, 9,
              sel ? COL_ACCENT : COL_PANEL);
        const char *t = i == 0 ? "PS BUTTON" : i == 1 ? "CART SLOT" : "BOTH";
        int tw = st_text_w(t);
        st_text(cx0 + (cw - tw) / 2, CHIP_Y0 + 5, (char *)t,
                sel ? COL_TEXT : COL_DIM);
    }
}

/* EQ shortcut button next to the header preview dot */
#define EQ_BTN_X0 640
#define EQ_BTN_X1 850
#define EQ_BTN_Y0 20
#define EQ_BTN_Y1 60

/* EQ editor layout (replaces preset list while editing) */
static const char * const EQ_BAND_NAMES[6] = {
    "<150", "150-400", "400-1k", "1k-2.5k", "2.5k-6k", "6k+"
};
#define EQ_X0   170
#define EQ_X1   790
#define EQ_TOP  215
#define EQ_BOT  460
#define BACK_X0 170
#define BACK_X1 330
#define BACK_Y0 156
#define BACK_Y1 192

static int eq_slider_hit(int x, int y, int *band)
{
    if (x < EQ_X0 || x >= EQ_X1 || y < EQ_TOP || y >= EQ_BOT)
        return 0;
    int k = (x - EQ_X0) * 6 / (EQ_X1 - EQ_X0);
    if (k > 5) k = 5;
    *band = k;
    return 1;
}

static void draw_eq(void)
{
    /* back chip */
    rrect(BACK_X0, BACK_Y0, BACK_X1, BACK_Y1, 10, COL_PILL);
    rrect(BACK_X0 + 1, BACK_Y0 + 1, BACK_X1 - 1, BACK_Y1 - 1, 9,
          COL_PANEL);
    st_text(BACK_X0 + 18, BACK_Y0 + 5, "< PRESETS", COL_TEXT);

    int slot = (EQ_X1 - EQ_X0) / 6;
    for (int i = 0; i < 6; i++) {
        int bx0 = EQ_X0 + i * slot + (slot - 58) / 2;
        int bx1 = bx0 + 58;
        int fh = (EQ_BOT - EQ_TOP) * eq_gain[i] / 100;
        char pc[8];
        snprintf(pc, sizeof(pc), "%d", eq_gain[i]);

        rrect(bx0, EQ_TOP, bx1, EQ_BOT, 8, COL_PANEL);
        if (fh > 0)
            rrect(bx0 + 2, EQ_BOT - fh, bx1 - 2, EQ_BOT - 2, 6,
                  COL_ACCENT);
        /* range label centered on the whole slot (wider than bar) */
        int nw = st_text_w(EQ_BAND_NAMES[i]);
        int sx0 = EQ_X0 + i * slot + (slot - nw) / 2;
        st_text(sx0, EQ_BOT + 8, EQ_BAND_NAMES[i], COL_DIM);
        int pw = st_text_w(pc);
        st_text(bx0 + (58 - pw) / 2, EQ_TOP - 24, pc, COL_ACCENT2);
    }
    {
        const char *cap = "band range (Hz)";
        st_text(EQ_X1 - st_text_w(cap) - 8, EQ_TOP - 42, cap, COL_DIM);
    }
}

static void draw_presets(void)
{
    for (int i = 0; i < PAT_COUNT; i++) {
        int ry = row_y(i);
        int sel = (cur.pattern == i);
        rrect(ROW_X0, ry, ROW_X1, ry + ROW_H, 10,
              sel ? COL_SEL : COL_PANEL);
        hline(ROW_X0 + 14, ROW_X0 + 22, ry + ROW_H / 2, COL_ACCENT);
        st_text(ROW_X0 + 36, ry + 4, (char *)PAT_NAMES[i],
                sel ? COL_ACCENT2 : COL_TEXT);
        st_text_r(ROW_X1 - 14, ry + 4, (char *)PAT_DESC[i], COL_DIM);
    }
}

static void render(void)
{
    psvDebugScreenBeginFrame();
    FB = (uint32_t *)psvDebugScreenGetFB();
    fill(0, 0, 960, 544, COL_BG);

    /* header */
    st_text(40, 26, "LUMIVITA", COL_ACCENT2);
    st_text(40, 56, "ps button + cart led controller", COL_DIM);

    /* live led dot: pulses to show app is alive */
    {
        int on = (sceKernelGetProcessTimeWide() / 500000) & 1;
        int cx = 880, cy = 40, r = on ? 13 : 9;
        for (int y = cy - r; y <= cy + r; y++)
            for (int x = cx - r; x <= cx + r; x++) {
                int dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy <= r * r)
                    pxc(x, y, on ? COL_ACCENT : COL_LINE);
            }
    }

    /* EQ shortcut: toggles sound equalizer, opens band editor */
    {
        int eq_on = (cur.mask & M_EQ);
        rrect(EQ_BTN_X0, EQ_BTN_Y0, EQ_BTN_X1, EQ_BTN_Y1, 10,
              eq_on ? COL_SEL : COL_PILL);
        rrect(EQ_BTN_X0 + 1, EQ_BTN_Y0 + 1, EQ_BTN_X1 - 1,
              EQ_BTN_Y1 - 1, 9, eq_on ? COL_ACCENT : COL_PANEL);
        int tw = st_text_w("EQ");
        st_text(EQ_BTN_X0 + ((EQ_BTN_X1 - EQ_BTN_X0) - tw) / 2,
                EQ_BTN_Y0 + 12, "EQ", eq_on ? COL_TEXT : COL_DIM);
    }

    st_text(40, 80, "TARGET", COL_DIM);
    draw_target_chips();

    hline(60, 900, 152, COL_LINE);

    if (eq_edit)
        draw_eq();
    else
        draw_presets();

    /* status + hints */
    {
        char st[96];
        snprintf(st, sizeof(st), "current: %s  -  %s  |  drv:%s",
                 PAT_NAMES[cur.pattern < PAT_COUNT ? cur.pattern : 0],
                 TGT_NAMES[cur.mask & 3], drv_ok ? "ok" : "MISSING");
        st_text(40, 492, st, COL_ACCENT);
    }
    st_text(40, 516, "tap preset to apply  |  START quits (led keeps running)",
            COL_DIM);

    psvDebugScreenEndFrame();
}

/* ---- input ---- */

static SceCtrlData pad;
static SceTouchData touch, prev_touch;
static int tx0, ty0, tx1, ty1;

static void touch_tap(int x, int y)
{
    if (tx1 <= tx0 || ty1 <= ty0) return;
    int sx = (x - tx0) * 960 / (tx1 - tx0);
    int sy = (y - ty0) * 544 / (ty1 - ty0);

    if (sx >= EQ_BTN_X0 && sx < EQ_BTN_X1 &&
        sy >= EQ_BTN_Y0 && sy < EQ_BTN_Y1) {
        /* toggle EQ audio processing; keep current LED pattern */
        cur.mask ^= M_EQ;
        cmd_apply(cur.mask, cur.pattern);
        eq_edit = 1;
        return;
    }

    int t = target_hit(sx, sy);
    if (t) {
        uint8_t m = (t == 1 ? M_PS : t == 2 ? M_CART : M_BOTH) |
                    (cur.mask & M_EQ);   /* preserve EQ audio flag */
        if (m != cur.mask) {
            cur.mask = m;
            cmd_apply(cur.mask, cur.pattern);
        }
        return;
    }

    if (eq_edit) {
        if (sx >= BACK_X0 && sx < BACK_X1 && sy >= BACK_Y0 && sy < BACK_Y1) {
            eq_edit = 0;
            return;
        }
        int b;
        if (eq_slider_hit(sx, sy, &b)) {
            int g = (EQ_BOT - sy) * 100 / (EQ_BOT - EQ_TOP);
            if (g < 0) g = 0;
            if (g > 100) g = 100;
            if (g != eq_gain[b]) {
                eq_gain[b] = (uint8_t)g;
                cmd_apply(cur.mask, cur.pattern);
            }
        }
        return;
    }

    int p = preset_hit(sx, sy);
    if (p >= 0) {
        if (p == PAT_EQ) {
            if (p != cur.pattern) {
                cur.pattern = p;
                cmd_apply(cur.mask, cur.pattern);
            }
            eq_edit = 1;
        } else if (p != cur.pattern) {
            eq_edit = 0;
            cur.pattern = p;
            cmd_apply(cur.mask, cur.pattern);
        }
    }
}

int main(void)
{
    psvDebugScreenInit();
    st_init();

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);

    SceTouchPanelInfo pi;
    if (sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT, &pi) >= 0) {
        tx0 = pi.minDispX; ty0 = pi.minDispY;
        tx1 = pi.maxDispX; ty1 = pi.maxDispY;
    }
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT,
                             SCE_TOUCH_SAMPLING_STATE_START);

    cmd_read(&cur);
    driver_install();
    drv_ok = driver_ok();

    while (1) {
        sceCtrlPeekBufferPositive2(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;

        memcpy(&prev_touch, &touch, sizeof(touch));
        sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
        if (touch.reportNum > 0 && prev_touch.reportNum == 0)
            touch_tap(touch.report[0].x, touch.report[0].y);

        render();
        sceDisplayWaitVblankStart();
    }

    psvDebugScreenFinish();
    return 0;
}
