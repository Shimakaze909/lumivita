/* LumiVita: the LED controller's interface, rebuilt on GLES2.
 *
 * The original app drew text straight into the framebuffer with stb_truetype.
 * This one draws a ring, a mode list and a target list, and animates all of
 * it. What it does NOT do is touch the driver: lumivita.skprx is not built
 * here, not shipped here, and not modified. The only thing this app will ever
 * write is ux0:data/lumivita/cmd.bin, and that path is inert until the byte
 * layout is confirmed against the original source.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/audioout.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <vitaGL.h>

#define SCREEN_W 960
#define SCREEN_H 544

#define PI_F 3.14159265f

static float clampf(float v, float a, float b)
{
        return v < a ? a : (v > b ? b : v);
}

/* exponential approach, frame-rate independent enough for a fixed 60 Hz step */
static float approach(float cur, float target, float dt, float rate)
{
        return cur + (target - cur) * (1.0f - expf(-dt * rate));
}
static GLuint font_tex;

static const unsigned char glyph_bits[43][5] = {
	{ 0x3E, 0x51, 0x49, 0x45, 0x3E }, /* 0 */
	{ 0x00, 0x42, 0x7F, 0x40, 0x00 }, /* 1 */
	{ 0x42, 0x61, 0x51, 0x49, 0x46 }, /* 2 */
	{ 0x21, 0x41, 0x45, 0x4B, 0x31 }, /* 3 */
	{ 0x18, 0x14, 0x12, 0x7F, 0x10 }, /* 4 */
	{ 0x27, 0x45, 0x45, 0x45, 0x39 }, /* 5 */
	{ 0x3C, 0x4A, 0x49, 0x49, 0x30 }, /* 6 */
	{ 0x01, 0x71, 0x09, 0x05, 0x03 }, /* 7 */
	{ 0x36, 0x49, 0x49, 0x49, 0x36 }, /* 8 */
	{ 0x06, 0x49, 0x49, 0x29, 0x1E }, /* 9 */
	{ 0x7E, 0x11, 0x11, 0x11, 0x7E }, /* A */
	{ 0x7F, 0x49, 0x49, 0x49, 0x36 }, /* B */
	{ 0x3E, 0x41, 0x41, 0x41, 0x22 }, /* C */
	{ 0x7F, 0x41, 0x41, 0x22, 0x1C }, /* D */
	{ 0x7F, 0x49, 0x49, 0x49, 0x41 }, /* E */
	{ 0x7F, 0x09, 0x09, 0x09, 0x01 }, /* F */
	{ 0x3E, 0x41, 0x49, 0x49, 0x7A }, /* G */
	{ 0x7F, 0x08, 0x08, 0x08, 0x7F }, /* H */
	{ 0x00, 0x41, 0x7F, 0x41, 0x00 }, /* I */
	{ 0x20, 0x40, 0x41, 0x3F, 0x01 }, /* J */
	{ 0x7F, 0x08, 0x14, 0x22, 0x41 }, /* K */
	{ 0x7F, 0x40, 0x40, 0x40, 0x40 }, /* L */
	{ 0x7F, 0x02, 0x0C, 0x02, 0x7F }, /* M */
	{ 0x7F, 0x04, 0x08, 0x10, 0x7F }, /* N */
	{ 0x3E, 0x41, 0x41, 0x41, 0x3E }, /* O */
	{ 0x7F, 0x09, 0x09, 0x09, 0x06 }, /* P */
	{ 0x3E, 0x41, 0x51, 0x21, 0x5E }, /* Q */
	{ 0x7F, 0x09, 0x19, 0x29, 0x46 }, /* R */
	{ 0x46, 0x49, 0x49, 0x49, 0x31 }, /* S */
	{ 0x01, 0x01, 0x7F, 0x01, 0x01 }, /* T */
	{ 0x3F, 0x40, 0x40, 0x40, 0x3F }, /* U */
	{ 0x1F, 0x20, 0x40, 0x20, 0x1F }, /* V */
	{ 0x3F, 0x40, 0x38, 0x40, 0x3F }, /* W */
	{ 0x63, 0x14, 0x08, 0x14, 0x63 }, /* X */
	{ 0x07, 0x08, 0x70, 0x08, 0x07 }, /* Y */
	{ 0x61, 0x51, 0x49, 0x45, 0x43 }, /* Z */
	{ 0x00, 0x00, 0x00, 0x00, 0x00 }, /* space */
	{ 0x00, 0x36, 0x36, 0x00, 0x00 }, /* : */
	{ 0x00, 0x60, 0x60, 0x00, 0x00 }, /* . */
	{ 0x08, 0x08, 0x08, 0x08, 0x08 }, /* - */
	{ 0x20, 0x10, 0x08, 0x04, 0x02 }, /* / */
	{ 0x00, 0x00, 0x5F, 0x00, 0x00 }, /* ! */
	{ 0x08, 0x08, 0x3E, 0x08, 0x08 }  /* + */
};

static int glyph_index(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'Z')
		return 10 + (c - 'A');

	switch (c) {
	case ' ': return 36;
	case ':': return 37;
	case '.': return 38;
	case '-': return 39;
	case '/': return 40;
	case '!': return 41;
	case '+': return 42;
	}

	return -1;
}

static void build_font_texture(void)
{
		/* a cell is 6x8 texels: the 5x7 glyph plus its gap. Widen it and scale 1.0
	 * samples 8 texels into 6 pixels, eating the right stroke of the alphabet. */
	enum { COLS = 16, ROWS = 6, PX = 6, W = COLS * PX, H = ROWS * 8 };
	unsigned char *pix = malloc(W * H * 4);

	memset(pix, 0, W * H * 4);

	for (int g = 0; g < 43; g++) {
		int ox = (g % COLS) * PX;
		int oy = (g / COLS) * 8;

		for (int col = 0; col < 5; col++) {
			for (int row = 0; row < 7; row++) {
				unsigned char *p;

				if (!(glyph_bits[g][col] & (1 << row)))
					continue;

				p = &pix[((oy + row) * W + ox + col) * 4];
				p[0] = p[1] = p[2] = p[3] = 255;
			}
		}
	}

	glGenTextures(1, &font_tex);
	glBindTexture(GL_TEXTURE_2D, font_tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
	free(pix);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void draw_text_col(float x, float y, float s, const char *str,
                          float r, float g, float b, float a)
{
	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();
	glOrtho(0, SCREEN_W, SCREEN_H, 0, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_LIGHTING);
	glDisable(GL_FOG);
	glDisable(GL_CULL_FACE);
	x = floorf(x + 0.5f);

	y = floorf(y + 0.5f);

	glEnable(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, font_tex);
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f(r, g, b, a);

	for (; *str; str++) {
		int idx = glyph_index(*str);
		float gw = 6.0f * s, gh = 8.0f * s;
		float u0, v0;

		if (idx < 0) {
			x += gw;
			continue;
		}

		u0 = (float)(idx % 16) / 16.0f;
		v0 = (float)(idx / 16) / 6.0f;

		glBegin(GL_QUADS);
		glTexCoord2f(u0, v0);            glVertex2f(x, y);
		glTexCoord2f(u0 + 1.0f / 16.0f, v0); glVertex2f(x + gw, y);
		glTexCoord2f(u0 + 1.0f / 16.0f, v0 + 1.0f / 6.0f); glVertex2f(x + gw, y + gh);
		glTexCoord2f(u0, v0 + 1.0f / 6.0f); glVertex2f(x, y + gh);
		glEnd();

		x += gw;
	}

        glDisable(GL_TEXTURE_2D);
	glMatrixMode(GL_PROJECTION);
	glPopMatrix();
	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();
}


/* --- typography --------------------------------------------------------- */

/* The real faces travel in the package as app0:ProductSans-*.ttf. They are
 * baked once at startup into two atlases: Regular at 24px for body text and
 * Medium at 48px for titles, then drawn scaled down from there, which stays
 * sharp because every glyph is only ever shrunk. The 5x7 bitmap face stays as
 * the fallback for the case where the package is missing its fonts. */

#define F_REG 0
#define F_MED 1
#define FACE_COUNT 2

typedef struct {
        stbtt_bakedchar cdata[96];
        GLuint tex;
        int w, h;
        float px;
        float asc;
} Face;

static Face faces[FACE_COUNT];
static int font_ready;

static unsigned char *read_whole(const char *path, int *len)
{
        static const char *roots[] = { "app0:", "", "demos/lumivita/" };
        unsigned char *buf = NULL;
        SceUID fd;
        int n;

        for (unsigned r = 0; r < 3 && !buf; r++) {
                char full[256];

                snprintf(full, sizeof(full), "%s%s", roots[r], path);

                fd = sceIoOpen(full, SCE_O_RDONLY, 0);
                if (fd >= 0) {
                        n = (int)sceIoLseek(fd, 0, SCE_SEEK_END);

                        sceIoLseek(fd, 0, SCE_SEEK_SET);
                        if (n > 0) {
                                buf = malloc((size_t)n);
                                if (buf && sceIoRead(fd, buf, (unsigned)n) != n) {
                                        free(buf);
                                        buf = NULL;
                                }
                        }
                        sceIoClose(fd);
                        if (buf) {
                                *len = n;
                                return buf;
                        }
                }

                {
                        FILE *fp = fopen(full, "rb");

                        if (!fp)
                                continue;
                        fseek(fp, 0, SEEK_END);
                        n = (int)ftell(fp);
                        fseek(fp, 0, SEEK_SET);
                        if (n > 0) {
                                buf = malloc((size_t)n);
                                if (buf && (int)fread(buf, 1, (size_t)n, fp) != n) {
                                        free(buf);
                                        buf = NULL;
                                }
                        }
                        fclose(fp);
                        if (buf) {
                                *len = n;
                                return buf;
                        }
                }
        }

        return NULL;
}

static int face_bake(Face *f, const unsigned char *ttf, float px, int aw, int ah)
{
        stbtt_fontinfo info;
        unsigned char *bitmap = malloc((size_t)aw * (size_t)ah);
        unsigned char *rgba = malloc((size_t)aw * (size_t)ah * 4);
        int ascent, descent, line_gap;
        float scale;
        int i;

        if (!bitmap || !rgba) {
                free(bitmap);
                free(rgba);
                return 0;
        }

        if (!stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)) ||
            stbtt_BakeFontBitmap(ttf, 0, px, bitmap, aw, ah, 32, 96, f->cdata) <= 0) {
                free(bitmap);
                free(rgba);
                return 0;
        }

        for (i = 0; i < aw * ah; i++) {
                rgba[i * 4 + 0] = 255;
                rgba[i * 4 + 1] = 255;
                rgba[i * 4 + 2] = 255;
                rgba[i * 4 + 3] = bitmap[i];
        }

        glGenTextures(1, &f->tex);
        glBindTexture(GL_TEXTURE_2D, f->tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, aw, ah, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        scale = stbtt_ScaleForPixelHeight(&info, px);
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
        f->asc = (float)ascent * scale;
        f->px = px;
        f->w = aw;
        f->h = ah;

        free(bitmap);
        free(rgba);
        return 1;
}

static void fonts_init(void)
{
        unsigned char *ttf;
        int len;

        ttf = read_whole("ProductSans-Regular.ttf", &len);
        if (!ttf)
                return;
        if (!face_bake(&faces[F_REG], ttf, 24.0f, 512, 256)) {
                free(ttf);
                return;
        }
        free(ttf);

        ttf = read_whole("ProductSans-Medium.ttf", &len);
        if (!ttf)
                return;
        if (!face_bake(&faces[F_MED], ttf, 48.0f, 512, 512)) {
                free(ttf);
                return;
        }
        free(ttf);

        font_ready = 1;
}

static float text_w(float size, int face, const char *str)
{
        const Face *f = &faces[face];
        float w = 0.0f;

        if (!font_ready)
                return (float)strlen(str) * 6.0f * (size / 8.0f);

        for (; *str; str++) {
                int c = (unsigned char)*str;

                if (c < 32 || c > 126)
                        c = 32;
                w += (float)f->cdata[c - 32].xadvance;
        }

        return w * (size / f->px);
}

static void text(float x, float y, float size, int face, const char *str,
                 float r, float g, float b, float a)
{
        const Face *f = &faces[face];
        float sc, base, bx, by;

        if (!font_ready) {
                draw_text_col(x, y, size / 8.0f, str, r, g, b, a);
                return;
        }

        sc = size / f->px;
        x = floorf(x + 0.5f);
        y = floorf(y + 0.5f);
        base = y + f->asc * sc;

        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, f->tex);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(r, g, b, a);

        bx = 0.0f;
        by = f->asc;

        glBegin(GL_QUADS);
        for (; *str; str++) {
                stbtt_aligned_quad q;
                int c = (unsigned char)*str;

                if (c < 32 || c > 126)
                        c = 32;

                stbtt_GetBakedQuad(f->cdata, f->w, f->h, c - 32, &bx, &by, &q, 0);

                glTexCoord2f(q.s0, q.t0); glVertex2f(x + q.x0 * sc, base + (q.y0 - f->asc) * sc);
                glTexCoord2f(q.s1, q.t0); glVertex2f(x + q.x1 * sc, base + (q.y0 - f->asc) * sc);
                glTexCoord2f(q.s1, q.t1); glVertex2f(x + q.x1 * sc, base + (q.y1 - f->asc) * sc);
                glTexCoord2f(q.s0, q.t1); glVertex2f(x + q.x0 * sc, base + (q.y1 - f->asc) * sc);
        }
        glEnd();

        glDisable(GL_TEXTURE_2D);
}

static void text_mid(float cx, float y, float size, int face, const char *str,
                     float r, float g, float b, float a)
{
        text(cx - text_w(size, face, str) * 0.5f, y, size, face, str, r, g, b, a);
}

/* --- state ------------------------------------------------------------- */


enum {
	MODE_STOCK, MODE_OFF, MODE_SOLID, MODE_BLINK, MODE_FAST, MODE_STROBE,
	MODE_HEART, MODE_DOUBLE, MODE_SOS, MODE_REACTIVE, MODE_BASS,
	MODE_COUNT
};
/* the charge LED cannot be driven from here, so the two targets that
 * relied on it are gone: what is left is the PS button, the cart slot and
 * both at once */
enum { TGT_PS, TGT_CART, TGT_BOTH, TGT_COUNT };
enum { BAND_COUNT = 6 };

/* the twelve the original menu carries, in its own order */
static const char *const mode_name[MODE_COUNT] = {
	"STOCK", "OFF", "SOLID", "BLINK", "FAST", "STROBE",
	"HEARTBEAT", "DOUBLE", "SOS", "REACTIVE", "BASS"
};
static const char *const mode_note[MODE_COUNT] = {
	"SYSTEM DEFAULT", "ALWAYS DARK", "ALWAYS LIT", "ONE SECOND CYCLE",
	"QUICK PULSE", "RAPID STROBE", "LUB-DUB", "TWO BLINKS",
	"MORSE SIGNAL", "RIDES THE VOLUME", "BASS ONLY"
};
static const char *const tgt_name[TGT_COUNT] = { "PS", "CART", "BOTH" };
static const char *const tgt_note[TGT_COUNT] = {
	"BLUE PS BUTTON", "CART SLOT LIGHT", "PS BUTTON + CART SLOT"
};
static int mode = MODE_SOLID;
static int target = TGT_PS;

enum { VIEW_LED, VIEW_THEME };

static int view = VIEW_LED;
enum { DRV_NONE, DRV_INSTALLED, DRV_LOADED, DRV_ACTIVE };

static int drv_state;
static const char *drv_line = "DRIVER NOT INSTALLED";

static float t_now;
static float fade_in;
static float pulse;          /* decays after a change, lifts the gauge */
static float scroll;         /* continuous card index; the carousel rides it */

/* --- touch -------------------------------------------------------------- */

typedef struct {
	int   down;
	int   moved;
	float x, y;         /* current, in screen pixels */
	float start_x, start_y;
	float drag_x;
	int   col;          /* equaliser column the touch began on, or -1 */
} Touch;

static Touch touch;


/* --- driver probe -------------------------------------------------------- */

/* Three separate facts, because any one of them can be true on its own: the
 * plugin file can be there without a config.txt line, and a config.txt line
 * does nothing until the console is rebooted. Everything here is read-only -
 * this app never writes the driver, its config or its data directory. */

static int file_exists(const char *path)
{
        SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);

        if (fd < 0)
                return 0;

        sceIoClose(fd);
        return 1;
}

static int config_lists_plugin(const char *path)
{
        char buf[4096];
        int n, found = 0;
        SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);

        if (fd < 0)
                return 0;

        n = sceIoRead(fd, buf, sizeof(buf) - 1);
        sceIoClose(fd);

        if (n <= 0)
                return 0;

        buf[n] = '\0';

        for (char *line = buf; line && *line; ) {
                char *eol = strchr(line, '\n');
                char *p = line;

                if (eol)
                        *eol = '\0';
                while (*p == ' ' || *p == '\t')
                        p++;
                if (*p != '#' && strstr(p, "lumivita.skprx"))
                        found = 1;
                line = eol ? eol + 1 : NULL;
        }

        return found;
}

/* the plugin is a taiHEN kernel module, so a userland scan may not see it;
 * a miss here means "not visible from here", not "not running" */
static int module_visible(const char *name)
{
        SceUID ids[256];
        SceSize count = 0;

        if (sceKernelGetModuleList(0xFF, ids, &count) < 0)
                return 0;

        if (count > 256)
                count = 256;

        for (SceSize i = 0; i < count; i++) {
                SceKernelModuleInfo info;

                memset(&info, 0, sizeof(info));
                info.size = sizeof(info);

                if (sceKernelGetModuleInfo(ids[i], &info) == 0 &&
                    strncmp(info.module_name, name, sizeof(info.module_name)) == 0)
                        return 1;
        }

        return 0;
}

static long file_size(const char *path)
{
        SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
        long n;

        if (fd < 0)
                return -1;

        n = (long)sceIoLseek(fd, 0, SCE_SEEK_END);
        sceIoClose(fd);

        return n;
}

static long dbg_seen = -2;
static int drv_log_live;

/* the plugin appends to ux0:data/lumivita/dbg.txt every time it drives the
 * LEDs, so a log that grows after we send a command is proof the whole loop
 * works - something a module scan cannot tell us */
static void watch_driver(void)
{
        static int tick;
        long n;

        if (++tick % 30)
                return;

        n = file_size("ux0:data/lumivita/dbg.txt");
        if (n < 0)
                n = file_size("ur0:data/lumivita/dbg.txt");

        if (dbg_seen == -2) {
                dbg_seen = n;
                return;
        }

        if (n > dbg_seen && dbg_seen >= 0) {
                drv_log_live = 1;
                drv_state = DRV_ACTIVE;
                drv_line = "DRIVER ACTIVE - LOG GROWING";
        }

        dbg_seen = n;
}

static void detect_driver(void)
{
        int enable = file_exists("ux0:data/lumivita/enable") ||
                     file_exists("ur0:data/lumivita/enable");
        int plugin = file_exists("ux0:tai/lumivita.skprx");
        int cfg = config_lists_plugin("ux0:tai/config.txt") ||
                  config_lists_plugin("ur0:tai/config.txt");
        int mod = module_visible("lumivita");

        if (drv_log_live) {
                drv_state = DRV_ACTIVE;
                drv_line = "DRIVER ACTIVE - LOG GROWING";
        } else if (plugin && cfg && !enable) {
                drv_state = DRV_INSTALLED;
                drv_line = "ENABLE FILE MISSING - DRIVER IDLE";
        } else if (mod) {
                drv_state = DRV_LOADED;
                drv_line = enable ? "DRIVER LOADED" : "LOADED - ENABLE FILE MISSING";
        } else if (plugin && cfg) {
                drv_state = DRV_INSTALLED;
                drv_line = "INSTALLED - NOT VISIBLE FROM USERLAND";
        } else if (plugin) {
                drv_state = DRV_INSTALLED;
                drv_line = "PLUGIN PRESENT, NOT IN CONFIG.TXT";
        } else if (cfg) {
                drv_state = DRV_INSTALLED;
                drv_line = "CONFIG LISTS IT, PLUGIN MISSING";
        } else {
                drv_state = DRV_NONE;
                drv_line = "DRIVER NOT INSTALLED";
        }
}


/* --- command file -------------------------------------------------------- */

/* The plugin's own reader, recovered from the module itself: it opens
 * ux0:data/lumivita/cmd.bin (ur0: if that is missing), reads 20 bytes and
 * refuses anything that is not magic "LUMI", version 1, mode <= 11 and
 * target <= 15. The record is
 *
 *   0  "LUMI"    magic
 *   4  u32 1     version
 *   8  u8        target mask: 1 orange, 2 ps, 4 cart
 *   9  u8        mode index, the original menu order
 *   10 u8        unused
 *   11 u8        unused
 *   12 u8 x 6    band level 0..100, 100 = no cut (the plugin clamps here)
 *   18 u8 x 2    unused
 *
 * So the app speaks the protocol the installed driver already listens on: it
 * writes one 20 byte file and touches nothing else - not the plugin, not
 * config.txt, not the tai directory. */

#define CMD_LEN 20

static unsigned char cmd_shadow[CMD_LEN];
static int cmd_written;
static int cmd_backoff;
static int cmd_status;   /* 0 idle, 1 written, 2 failed */
static int cmd_dir_tried;

/* -1 = use the table. Any other value is written raw, so the target byte can
 * be swept from the pad while the plugin is watched: hold L and tap left or
 * right, and whatever lights up tells us what that value means. */
static int raw_target = -1;
static int raw_mode = -1;

static int target_mask(void)
{
        /* bit2 gates the output, bit0 is the PS button, bit1 the cart slot - which
	 * is why the plain 0x02 and 0x04 records lit nothing at all */
	static const unsigned char mask[TGT_COUNT] = { 5, 6, 7 };

        return mask[target];
}

static void cmd_push(void)
{
        static int push_age;
        unsigned char buf[CMD_LEN];
        SceUID fd;

        push_age++;

        if (drv_state == DRV_NONE)
                return;

        if (!cmd_dir_tried) {
                cmd_dir_tried = 1;
                sceIoMkdir("ux0:data/lumivita", 0777);
                sceIoMkdir("ur0:data/lumivita", 0777);
        }

        if (cmd_backoff > 0) {
                cmd_backoff--;
                return;
        }

        memset(buf, 0, sizeof(buf));
        buf[0] = 'L';
        buf[1] = 'U';
        buf[2] = 'M';
        buf[3] = 'I';
        buf[4] = 1;
        buf[8] = (unsigned char)(raw_target >= 0 ? raw_target : target_mask());
        buf[9] = (unsigned char)(raw_mode >= 0 ? raw_mode : mode);
        /* the six band bytes stay in the record but are always flat now */
        for (int i = 0; i < BAND_COUNT; i++)
                buf[12 + i] = 100;

        if (cmd_written && memcmp(buf, cmd_shadow, CMD_LEN) == 0)
                return;

        /* a band drag changes the record every frame and the card cannot take
         * that; target and mode still go out immediately */
        if (cmd_written && buf[8] == cmd_shadow[8] && buf[9] == cmd_shadow[9] &&
            push_age < 6)
                return;

        push_age = 0;

        fd = sceIoOpen("ux0:data/lumivita/cmd.bin",
                       SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        if (fd < 0)
                fd = sceIoOpen("ur0:data/lumivita/cmd.bin",
                               SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        if (fd < 0) {
                cmd_status = 2;
                cmd_backoff = 120;
                return;
        }

        cmd_status = sceIoWrite(fd, buf, CMD_LEN) == CMD_LEN ? 1 : 2;
        sceIoClose(fd);

        /* the plugin falls back to ur0:, so leave the same record there too;
         * it reads ux0: first, so the two can never disagree */
        fd = sceIoOpen("ur0:data/lumivita/cmd.bin",
                       SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        if (fd >= 0) {
                sceIoWrite(fd, buf, CMD_LEN);
                sceIoClose(fd);
        }

        memcpy(cmd_shadow, buf, CMD_LEN);
        cmd_written = 1;
}

/* --- geometry ----------------------------------------------------------- */


#define CARD_W    200.0f
#define CARD_H     96.0f
#define CARD_GAP   18.0f
#define CARD_STEP (CARD_W + CARD_GAP)
#define CARD_Y    372.0f

#define PILL_W     96.0f
#define PILL_H     34.0f
#define PILL_GAP    6.0f
#define PILL_Y     30.0f

#define GAUGE_CY  186.0f
#define GAUGE_R    82.0f

#define TAB_X     395.0f
#define TAB_W      82.0f
#define TAB_H      34.0f
#define TAB_GAP     6.0f
#define TAB_Y      26.0f

static float pill_x(int i)
{
	float total = PILL_W * (float)TGT_COUNT + PILL_GAP * (float)(TGT_COUNT - 1);

	return (SCREEN_W - 32.0f) - total + (float)i * (PILL_W + PILL_GAP);
}

/* --- palette ----------------------------------------------------------- */

/* Material 3 dark tonal roles. The LED target picks the role: the PS button
 * is primary, everything that includes the orange charge LED is tertiary. */
typedef struct { float r, g, b; } Rgb;

static Rgb SURFACE        = { 0.078f, 0.071f, 0.094f };
static Rgb SURF_CONTAINER = { 0.129f, 0.122f, 0.149f };
static Rgb SURF_HIGH      = { 0.169f, 0.161f, 0.192f };
static const Rgb ON_SURFACE     = { 0.902f, 0.878f, 0.914f };
static const Rgb ON_VARIANT     = { 0.788f, 0.761f, 0.804f };
static Rgb PRIMARY        = { 0.816f, 0.737f, 1.000f };
static Rgb PRIM_CONT      = { 0.310f, 0.216f, 0.545f };
static Rgb TERT_CONT      = { 0.553f, 0.259f, 0.318f };
static const Rgb OUTLINE        = { 0.357f, 0.333f, 0.388f };
static const Rgb ERROR          = { 0.949f, 0.722f, 0.710f };

static float ACCENT[3] = { 0.816f, 0.737f, 1.000f };  /* primary */
static float WARM[3]   = { 0.937f, 0.722f, 0.784f };  /* tertiary */
static const float PAPER[3]  = { 0.902f, 0.878f, 0.914f };  /* on-surface */

/* A theme only swaps tonal roles; the layout never moves, so every screen has
 * to look right in all of them. */
enum { THEME_COUNT = 6 };

typedef struct {
        const char *name;
        Rgb accent, warm, surface, container, high;
} Theme;

static const Theme themes[THEME_COUNT] = {
        { "VIOLET", { 0.816f, 0.737f, 1.000f }, { 0.937f, 0.722f, 0.784f },
          { 0.078f, 0.071f, 0.094f }, { 0.129f, 0.122f, 0.149f }, { 0.169f, 0.161f, 0.192f } },
        { "MINT",   { 0.553f, 0.949f, 0.780f }, { 0.502f, 0.878f, 0.949f },
          { 0.051f, 0.086f, 0.078f }, { 0.098f, 0.141f, 0.129f }, { 0.129f, 0.180f, 0.165f } },
        { "AMBER",  { 1.000f, 0.800f, 0.451f }, { 1.000f, 0.600f, 0.420f },
          { 0.094f, 0.075f, 0.055f }, { 0.153f, 0.125f, 0.094f }, { 0.196f, 0.161f, 0.122f } },
        { "ICE",    { 0.553f, 0.800f, 1.000f }, { 0.780f, 0.900f, 1.000f },
          { 0.055f, 0.071f, 0.094f }, { 0.102f, 0.125f, 0.157f }, { 0.137f, 0.165f, 0.204f } },
        { "ROSE",   { 1.000f, 0.620f, 0.720f }, { 1.000f, 0.800f, 0.553f },
          { 0.098f, 0.059f, 0.075f }, { 0.157f, 0.102f, 0.125f }, { 0.200f, 0.133f, 0.161f } },
        { "MONO",   { 0.902f, 0.902f, 0.922f }, { 0.722f, 0.722f, 0.757f },
          { 0.070f, 0.070f, 0.074f }, { 0.118f, 0.118f, 0.125f }, { 0.157f, 0.157f, 0.165f } }
};

static int theme_index;

static void theme_apply(int i)
{
        const Theme *t = &themes[i];

        theme_index = i;

        ACCENT[0] = t->accent.r;
        ACCENT[1] = t->accent.g;
        ACCENT[2] = t->accent.b;
        WARM[0] = t->warm.r;
        WARM[1] = t->warm.g;
        WARM[2] = t->warm.b;

        PRIMARY = t->accent;
        SURFACE = t->surface;
        SURF_CONTAINER = t->container;
        SURF_HIGH = t->high;

        PRIM_CONT.r = t->accent.r * 0.38f;
        PRIM_CONT.g = t->accent.g * 0.38f;
        PRIM_CONT.b = t->accent.b * 0.38f;
        TERT_CONT.r = t->warm.r * 0.38f;
        TERT_CONT.g = t->warm.g * 0.38f;
        TERT_CONT.b = t->warm.b * 0.38f;
}

static void theme_save(void)
{
        SceUID fd;
        unsigned char b = (unsigned char)theme_index;

        sceIoMkdir("ux0:data/lumivita", 0777);
        fd = sceIoOpen("ux0:data/lumivita/theme.bin",
                       SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        if (fd < 0)
                return;

        sceIoWrite(fd, &b, 1);
        sceIoClose(fd);
}

static void theme_load(void)
{
        unsigned char b = 0;
        SceUID fd;

        fd = sceIoOpen("ux0:data/lumivita/theme.bin", SCE_O_RDONLY, 0);
        if (fd < 0)
                fd = sceIoOpen("ur0:data/lumivita/theme.bin", SCE_O_RDONLY, 0);
        if (fd < 0)
                return;

        if (sceIoRead(fd, &b, 1) == 1 && b < THEME_COUNT)
                theme_apply(b);

        sceIoClose(fd);
}


/* --- led envelope ------------------------------------------------------ */

/* how hard the LED is driven at time t, for the selected mode. This is the
 * same envelope the driver uses, so the ring is a preview of the LED, not a
 * decoration that happens to move. */

/* --- the demonstration melody ------------------------------------------ */

/* Sixteen steps of 150 ms at 48 kHz is exactly 115200 samples, so the loop
 * closes on itself with no seam. A minor pentatonic: the reactive modes need
 * something to react to, and waiting in silence was the wrong demo. */
#define AUDIO_RATE 48000
#define AUDIO_GRAIN 8192
#define STEP_SAMPLES 9600
#define LOOP_SAMPLES (STEP_SAMPLES * 16)

static const float note_hz[5] = {
        220.00f, 261.63f, 293.66f, 329.63f, 392.00f
};
static const signed char melody_step[16] = {
        0, 2, 3, 2, 0, 2, 3, 0, 4, 3, 2, 3, 0, 2, 0, 0
};

static int audio_port = -1;
static SceUID audio_thid = -1;
static char audio_note[64];
static int audio_dead;
static int audio_prio_used;
static volatile int audio_errors;
static volatile unsigned audio_lat, audio_lat_max;
static volatile int audio_run;
static volatile float audio_level;

static float note_env(float t)
{
        const float len = (float)STEP_SAMPLES / (float)AUDIO_RATE;
        float a = t / 0.006f;
        float r = (len - t) / 0.010f;

        if (a > 1.0f)
                a = 1.0f;
        if (r > 1.0f)
                r = 1.0f;
        if (r < 0.0f)
                r = 0.0f;

        return a * r * expf(-t * 4.2f);
}

static float synth_sample(unsigned int s)
{
        const unsigned int bom_samples = STEP_SAMPLES * 8;
        const float bom_len = (float)bom_samples / (float)AUDIO_RATE;
        int step = (int)(s / STEP_SAMPLES);
        float t = (float)(s % STEP_SAMPLES) / (float)AUDIO_RATE;
        float f = note_hz[melody_step[step]];
        float e = note_env(t);
        float v = e * (sinf(6.2831853f * f * t) + 0.20f * sinf(12.5663706f * f * t));

        /* one low note every two beats: a slow pulse under the tune, released
         * before the loop ends so the seam stays silent */
        {
                float bt = (float)(s % bom_samples) / (float)AUDIO_RATE;
                float be = expf(-bt * 2.2f);

                if (bt < 0.010f)
                        be *= bt / 0.010f;
                if (bt > bom_len - 0.060f)
                        be *= (bom_len - bt) / 0.060f;

                v += 0.95f * be * (sinf(6.2831853f * 55.0f * bt) +
                                   0.18f * sinf(12.5663706f * 55.0f * bt));
        }

        return v * 0.16f;
}

static short loop_pcm[LOOP_SAMPLES];

static void audio_build(void)
{
        for (unsigned int i = 0; i < LOOP_SAMPLES; i++)
                loop_pcm[i] = (short)(synth_sample(i) * 32767.0f);
}

/* The loop is rendered once up front: a 42 ms buffer and no arithmetic in the
 * thread means the render loop cannot starve it into a stutter. */
static int audio_thread(SceSize args, void *argp)
{
        static short buf[AUDIO_GRAIN * 2];
        unsigned int pos = 0;
        uint64_t next = sceKernelGetProcessTimeWide();

        (void)args;
        (void)argp;

        while (audio_run) {
                float peak = 0.0f;

                for (int i = 0; i < AUDIO_GRAIN; i++) {
                        float x = (float)loop_pcm[pos] * (1.0f / 32768.0f);
                        short v = (short)(x * 0.95f * 32767.0f);

                        buf[i * 2] = v;
                        buf[i * 2 + 1] = v;

                        if (fabsf(x) > peak)
                                peak = fabsf(x);

                        if (++pos == LOOP_SAMPLES)
                                pos = 0;
                }

                uint64_t t0 = sceKernelGetProcessTimeWide();
                int r;

                audio_level = clampf(peak * 3.2f, 0.0f, 1.0f);
                r = sceAudioOutOutput(audio_port, buf);

                if (r < 0)
                        audio_errors++;

                {
                        unsigned int us = (unsigned int)(sceKernelGetProcessTimeWide() - t0);

                        audio_lat = us / 1000u;
                        if (audio_lat > audio_lat_max)
                                audio_lat_max = audio_lat;
                }

                /* pace to the buffer duration instead of trusting the output
                 * call to block: if it returns at once we would overwrite the
                 * buffer while it is still playing, which sounds like chop */
                next += (uint64_t)AUDIO_GRAIN * 1000000ull / (uint64_t)AUDIO_RATE;

                {
                        uint64_t now = sceKernelGetProcessTimeWide();

                        if (next > now)
                                sceKernelDelayThread((unsigned int)(next - now));
                        else
                                next = now;
                }
        }

        memset(buf, 0, sizeof(buf));
        sceAudioOutOutput(audio_port, buf);

        return 0;
}

static void audio_start(void)
{
        /* the console only accepts a slice of the priority range for user
         * threads and the edge of that slice differs by firmware, so walk up
         * from the highest until one is accepted */
        static const int prio[6] = { 0x10000080, 0x10000090, 0x100000A0,
                                     0x100000C0, 0x100000E0, 0x10000100 };
        int vol[2] = { 0x3000, 0x3000 };

        if (audio_run || audio_dead)
                return;

        if (audio_port < 0) {
                audio_build();
                /* the BGM path is the one built for continuous music and
                 * tolerates a busy renderer better than MAIN */
                audio_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM,
                                                 AUDIO_GRAIN, AUDIO_RATE,
                                                 SCE_AUDIO_OUT_MODE_STEREO);
                if (audio_port < 0)
                        audio_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN,
                                                         AUDIO_GRAIN, AUDIO_RATE,
                                                         SCE_AUDIO_OUT_MODE_STEREO);
                if (audio_port < 0) {
                        snprintf(audio_note, sizeof(audio_note), "SYNTH PORT FAILED");
                        audio_dead = 1;
                        return;
                }
        }

        sceAudioOutSetVolume(audio_port, SCE_AUDIO_VOLUME_FLAG_L_CH |
                             SCE_AUDIO_VOLUME_FLAG_R_CH, vol);

        /* not every firmware accepts the same priority range for user threads */
        for (int i = 0; i < 6 && audio_thid < 0; i++) {
                audio_thid = sceKernelCreateThread("lumivita_synth", audio_thread,
                                                   prio[i], 0x4000, 0, 0, NULL);
                if (audio_thid >= 0)
                        audio_prio_used = prio[i];
        }

        if (audio_thid < 0) {
                snprintf(audio_note, sizeof(audio_note), "SYNTH THREAD FAILED");
                audio_dead = 1;
                return;
        }

        audio_run = 1;
        sceKernelStartThread(audio_thid, 0, NULL);
        snprintf(audio_note, sizeof(audio_note), "SYNTH @%08X PORT %d",
                 audio_prio_used, audio_port);
}

static void audio_stop(void)
{
        if (!audio_run)
                return;

        audio_run = 0;
        audio_note[0] = 0;

        if (audio_thid >= 0) {
                sceKernelWaitThreadEnd(audio_thid, NULL, NULL);
                sceKernelDeleteThread(audio_thid);
                audio_thid = -1;
        }

        if (audio_port >= 0) {
                sceAudioOutReleasePort(audio_port);
                audio_port = -1;
        }
}

static void audio_sync(void)
{
        if (mode == MODE_REACTIVE || mode == MODE_BASS)
                audio_start();
        else
                audio_stop();
}

/* with the melody playing this is the real envelope, so the ring and the LED
 * agree; without it, three detuned sines stand in for a spectrograph */
static float audio_env(float t)
{
        float v;

        if (audio_run)
                return clampf(audio_level * 1.15f, 0.04f, 1.0f);

        v = 0.46f + 0.26f * sinf(t * 6.9f)
                + 0.15f * sinf(t * 13.7f + 1.9f)
                + 0.09f * sinf(t * 24.3f + 0.7f);

        return clampf(v, 0.04f, 1.0f);
}

static float led_level(float t)
{
        switch (mode) {
        case MODE_STOCK:
                return 0.55f;
        case MODE_OFF:
                return 0.0f;
        case MODE_SOLID:
                return 0.88f + 0.02f * sinf(t * 1.3f);
        case MODE_BLINK: {
                float p = fmodf(t, 1.0f);

                return p < 0.5f ? 0.85f : 0.05f;
        }
        case MODE_FAST: {
                float p = fmodf(t * 4.0f, 1.0f);

                return p < 0.5f ? 1.0f : 0.06f;
        }
        case MODE_STROBE: {
                float p = fmodf(t * 12.0f, 1.0f);

                return p < 0.12f ? 1.0f : 0.03f;
        }
        case MODE_HEART: {
                float p = fmodf(t * 1.05f, 1.0f);
                float a = p < 0.13f ? expf(-p * 26.0f) : 0.0f;
                float b = (p > 0.21f && p < 0.34f) ? expf(-(p - 0.21f) * 26.0f) : 0.0f;

                return 0.16f + 0.84f * clampf(a + 0.72f * b, 0.0f, 1.0f);
        }
        case MODE_DOUBLE: {
                float p = fmodf(t * 0.75f, 1.0f);
                float a = p < 0.10f ? expf(-p * 18.0f) : 0.0f;
                float b = (p > 0.22f && p < 0.32f) ? expf(-(p - 0.22f) * 18.0f) : 0.0f;

                return 0.08f + 0.92f * clampf(a + b, 0.0f, 1.0f);
        }
        case MODE_SOS: {
                /* dot dot dot, dash dash dash, dot dot dot */
                static const unsigned char seq[9][2] = {
                        { 1, 1 }, { 1, 1 }, { 1, 3 }, { 3, 1 }, { 3, 1 },
                        { 3, 3 }, { 1, 1 }, { 1, 1 }, { 1, 7 }
                };
                float unit = 0.11f;
                float p = fmodf(t, 34.0f * unit) / unit;
                float at = 0.0f;

                for (int i = 0; i < 9; i++) {
                        if (p < at + (float)seq[i][0])
                                return 1.0f;
                        at += (float)seq[i][0] + (float)seq[i][1];
                }

                return 0.03f;
        }
        case MODE_REACTIVE:
                return 0.10f + 0.90f * audio_env(t);
        case MODE_BASS:
                return 0.12f + 0.88f * powf(audio_env(t * 0.55f), 0.8f);
        }

        return 0.5f;
}

/* --- drawing ----------------------------------------------------------- */

static void quad(float x, float y, float w, float h)
{
        glVertex2f(x, y);
        glVertex2f(x + w, y);
        glVertex2f(x + w, y + h);
        glVertex2f(x, y + h);
}

static void glow(float cx, float cy, float r, float cr, float cg, float cb, float a)
{
        const int seg = 84;

        glBegin(GL_TRIANGLE_FAN);
        glColor4f(cr * a, cg * a, cb * a, a);
        glVertex2f(cx, cy);
        glColor4f(0.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i <= seg; i++) {
                float th = (float)i / (float)seg * 2.0f * PI_F;
                glVertex2f(cx + cosf(th) * r, cy + sinf(th) * r);
        }
        glEnd();
}

static void begin_2d(void)
{
        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glLoadIdentity();
        glOrtho(0, SCREEN_W, SCREEN_H, 0, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glLoadIdentity();

        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
}

static void end_2d(void)
{
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        glMatrixMode(GL_MODELVIEW);
        glPopMatrix();
}

/* the dot field from the LiveArea background, so the app and the card look
 * like the same object */
/* --- pixel furniture ---------------------------------------------------- */

/* a rounded rectangle from three bands and four corner fans: a single fan
 * around the perimeter self-intersects and cuts wedges out of the corners */
static void rrect(float x, float y, float w, float h, float r, Rgb c, float a)
{
        const int seg = 8;
        float maxr = (w < h ? w : h) * 0.5f;

        if (r > maxr)
                r = maxr;

        glColor4f(c.r, c.g, c.b, a);

        if (r < 0.5f) {
                glBegin(GL_QUADS);
                quad(x, y, w, h);
                glEnd();
                return;
        }

        glBegin(GL_QUADS);
        quad(x + r, y, w - 2.0f * r, h);
        quad(x, y + r, r, h - 2.0f * r);
        quad(x + w - r, y + r, r, h - 2.0f * r);
        glEnd();

        glBegin(GL_TRIANGLE_FAN);
        for (int corner = 0; corner < 4; corner++) {
                float cx = (corner == 0 || corner == 3) ? x + r : x + w - r;
                float cy = (corner < 2) ? y + r : y + h - r;
                float base = (float)corner * PI_F * 0.5f + PI_F;

                glVertex2f(cx, cy);
                for (int k = 0; k <= seg; k++) {
                        float th = base + (float)k / (float)seg * PI_F * 0.5f;

                        glVertex2f(cx + cosf(th) * r, cy + sinf(th) * r);
                }
        }
        glEnd();
}

/* a flat surface with one soft tonal wash down from the top, which is how M3
 * tints a large background without a picture on it */
static void backdrop(float a)
{
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glBegin(GL_QUADS);
        glColor4f(SURFACE.r, SURFACE.g, SURFACE.b, a);
        quad(0.0f, 0.0f, SCREEN_W, SCREEN_H);
        glEnd();

        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glBegin(GL_QUADS);
        for (int i = 0; i < 24; i++) {
                float f = 1.0f - (float)i / 23.0f;

                glColor4f(PRIM_CONT.r * 0.30f * f, PRIM_CONT.g * 0.30f * f,
                          PRIM_CONT.b * 0.30f * f, 0.10f * f * a);
                quad(0.0f, (float)i * 24.0f, SCREEN_W, 24.0f);
        }
        glEnd();
}

/* a Material 3 surface. Chosen ones fill with the tonal container and take an
 * accent outline; the rest sit on surface-container with a hairline. */
static void panel(float x, float y, float w, float h, float a, int accent_on,
                  float ar, float ag, float ab)
{
        Rgb accent = { ar, ag, ab };
        Rgb fill;
        float r = h * 0.5f;

        if (r > 26.0f)
                r = 26.0f;

        fill = accent_on ? (ar > 0.9f ? TERT_CONT : PRIM_CONT) : SURF_CONTAINER;

        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        if (accent_on)
                rrect(x, y, w, h, r, accent, a * 0.95f);

        rrect(x + (accent_on ? 2.0f : 0.0f), y + (accent_on ? 2.0f : 0.0f),
              w - (accent_on ? 4.0f : 0.0f), h - (accent_on ? 4.0f : 0.0f),
              r - (accent_on ? 2.0f : 0.0f), fill, a * 0.98f);

        if (!accent_on) {
                Rgb edge = OUTLINE;

                glColor4f(edge.r, edge.g, edge.b, a * 0.55f);
                glBegin(GL_QUADS);
                quad(x + r, y + h - 1.0f, w - 2.0f * r, 1.0f);
                quad(x + r, y, w - 2.0f * r, 1.0f);
                quad(x, y + r, 1.0f, h - 2.0f * r);
                quad(x + w - 1.0f, y + r, 1.0f, h - 2.0f * r);
                glEnd();
        }
}

/* the LED, as a gauge: segments fill clockwise from the top as the level rises */
static void led_gauge(float cx, float cy, float r, float lvl, float a,
                      float cr, float cg, float cb)
{
        const int n = 32;
        const float step = 2.0f * PI_F / (float)n;
        const float gap = 0.22f * step;

        glBlendFunc(GL_SRC_ALPHA, GL_ONE);

        glow(cx, cy, r * 1.5f, cr, cg, cb, (0.03f + 0.09f * lvl) * a);
        glow(cx, cy, r * 0.95f, cr, cg, cb, (0.02f + 0.10f * lvl) * a);

        glBegin(GL_QUADS);
        for (int i = 0; i < n; i++) {
                float th0 = -PI_F * 0.5f + (float)i * step + gap * 0.5f;
                float th1 = th0 + step - gap;
                float lit;

                if (mode == MODE_REACTIVE || mode == MODE_BASS)
                        lit = led_level(t_now - 0.012f * (float)i);
                else
                        lit = floorf(lvl * 7.0f + 0.5f) / 7.0f;

                {
                        float b = 0.14f + 0.86f * lit;
                        float ri = r - 7.0f, ro = r + 7.0f;

                        glColor4f(cr * b * a, cg * b * a, cb * b * a, a);
                        glVertex2f(cx + cosf(th0) * ri, cy + sinf(th0) * ri);
                        glVertex2f(cx + cosf(th1) * ri, cy + sinf(th1) * ri);
                        glVertex2f(cx + cosf(th1) * ro, cy + sinf(th1) * ro);
                        glVertex2f(cx + cosf(th0) * ro, cy + sinf(th0) * ro);
                }
        }
        glEnd();

        /* the core, quantised so it steps rather than glides */
        {
                float q = floorf(lvl * 7.0f + 0.5f) / 7.0f;
                glow(cx, cy, r * (0.30f + 0.34f * q), cr, cg, cb, (0.05f + 0.22f * q) * a);
        }
}

/* --- icons -------------------------------------------------------------- */

/* Vector icons on a 24 unit grid, drawn from discs, rings, arcs and thick
 * lines with round caps, then scaled by the matrix. The old 8x8 masks had to
 * be blown up 3x and read as stairs next to Product Sans; these keep the
 * Material stroke weight (2.2 of 24) at any size. */

#define IC_STROKE 2.2f

static void ic_disc(float cx, float cy, float r)
{
        glBegin(GL_TRIANGLE_FAN);
        glVertex2f(cx, cy);
        for (int i = 0; i <= 20; i++) {
                float t = (float)i / 20.0f * 2.0f * PI_F;

                glVertex2f(cx + cosf(t) * r, cy + sinf(t) * r);
        }
        glEnd();
}

static void ic_ring(float cx, float cy, float r, float w)
{
        float ri = r - w * 0.5f, ro = r + w * 0.5f;

        glBegin(GL_TRIANGLE_STRIP);
        for (int i = 0; i <= 40; i++) {
                float t = (float)i / 40.0f * 2.0f * PI_F;

                glVertex2f(cx + cosf(t) * ro, cy + sinf(t) * ro);
                glVertex2f(cx + cosf(t) * ri, cy + sinf(t) * ri);
        }
        glEnd();
}

/* an open arc with round ends: a0 and a1 in radians, screen space, so angle
 * PI/2 points down */
static void ic_arc(float cx, float cy, float r, float a0, float a1, float w)
{
        float ri = r - w * 0.5f, ro = r + w * 0.5f;
        const int n = 24;

        glBegin(GL_TRIANGLE_STRIP);
        for (int i = 0; i <= n; i++) {
                float t = a0 + (a1 - a0) * (float)i / (float)n;

                glVertex2f(cx + cosf(t) * ro, cy + sinf(t) * ro);
                glVertex2f(cx + cosf(t) * ri, cy + sinf(t) * ri);
        }
        glEnd();

        ic_disc(cx + cosf(a0) * r, cy + sinf(a0) * r, w * 0.5f);
        ic_disc(cx + cosf(a1) * r, cy + sinf(a1) * r, w * 0.5f);
}

static void ic_bar(float x0, float y0, float x1, float y1, float w)
{
        float dx = x1 - x0, dy = y1 - y0;
        float len = sqrtf(dx * dx + dy * dy);
        float nx, ny;

        if (len < 0.001f)
                return;

        nx = -dy / len * w * 0.5f;
        ny = dx / len * w * 0.5f;

        glBegin(GL_QUADS);
        glVertex2f(x0 + nx, y0 + ny);
        glVertex2f(x1 + nx, y1 + ny);
        glVertex2f(x1 - nx, y1 - ny);
        glVertex2f(x0 - nx, y0 - ny);
        glEnd();

        ic_disc(x0, y0, w * 0.5f);
        ic_disc(x1, y1, w * 0.5f);
}

static void ic_poly(const float *pts, int n, float w)
{
        for (int i = 0; i + 1 < n; i++)
                ic_bar(pts[i * 2], pts[i * 2 + 1], pts[i * 2 + 2], pts[i * 2 + 3], w);
}

static void draw_icon(int m, float cx, float cy, float size,
                      float r, float g, float b, float a)
{
        static const float bolt[] = { 13.5f, 2.0f, 6.5f, 13.5f, 11.5f, 13.5f,
                                      10.5f, 22.0f, 17.5f, 10.5f, 12.5f, 10.5f };
        static const float fast[] = { 7.5f, 5.5f, 13.0f, 12.0f, 7.5f, 18.5f,
                                      14.0f, 5.5f, 19.5f, 12.0f, 14.0f, 18.5f };
        static const float pulse[] = { 2.5f, 13.0f, 6.5f, 13.0f, 9.0f, 6.5f,
                                       12.0f, 18.5f, 14.5f, 11.0f, 17.5f, 13.0f,
                                       21.5f, 13.0f };
        float s = size / 24.0f;

        glPushMatrix();
        glTranslatef(cx - 12.0f * s, cy - 12.0f * s, 0.0f);
        glScalef(s, s, 1.0f);

        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(r, g, b, a);

        switch (m) {
        case MODE_STOCK:
                ic_ring(12.0f, 12.0f, 8.2f, IC_STROKE);
                ic_disc(12.0f, 12.0f, 2.4f);
                break;

        case MODE_OFF:
                ic_arc(12.0f, 12.0f, 8.0f, PI_F * 0.32f, PI_F * 1.68f, IC_STROKE);
                ic_bar(12.0f, 3.2f, 12.0f, 11.6f, IC_STROKE);
                break;

        case MODE_SOLID:
                ic_disc(12.0f, 12.0f, 8.2f);
                break;

        case MODE_BLINK:
                ic_ring(12.0f, 12.0f, 8.2f, IC_STROKE);
                glBegin(GL_TRIANGLE_FAN);
                glVertex2f(12.0f, 12.0f);
                for (int i = 0; i <= 16; i++) {
                        float t = -PI_F * 0.5f + PI_F * (float)i / 16.0f;

                        glVertex2f(12.0f + cosf(t) * 6.4f, 12.0f + sinf(t) * 6.4f);
                }
                glEnd();
                break;

        case MODE_FAST:
                ic_poly(fast, 6, IC_STROKE);
                break;

        case MODE_STROBE:
                glBegin(GL_TRIANGLE_FAN);
                glVertex2f(12.0f, 12.0f);
                for (int i = 0; i < 6; i++)
                        glVertex2f(bolt[i * 2], bolt[i * 2 + 1]);
                glVertex2f(bolt[0], bolt[1]);
                glEnd();
                break;

        case MODE_HEART:
                ic_poly(pulse, 7, IC_STROKE);
                break;

        case MODE_DOUBLE:
                ic_disc(7.6f, 12.0f, 4.4f);
                ic_disc(16.4f, 12.0f, 4.4f);
                break;

        case MODE_SOS:
                ic_disc(5.6f, 12.0f, 2.5f);
                ic_disc(12.0f, 12.0f, 2.5f);
                ic_disc(18.4f, 12.0f, 2.5f);
                break;

        case MODE_REACTIVE:
                ic_bar(4.6f, 9.0f, 4.6f, 15.0f, 3.2f);
                ic_bar(9.5f, 6.0f, 9.5f, 18.0f, 3.2f);
                ic_bar(14.5f, 3.5f, 14.5f, 20.5f, 3.2f);
                ic_bar(19.4f, 7.5f, 19.4f, 16.5f, 3.2f);
                break;

        case MODE_BASS:
                {
                        float pts[32];

                        for (int i = 0; i < 16; i++) {
                                float x = 2.5f + (float)i * (19.0f / 15.0f);
                                float y = 12.0f - sinf((float)i / 15.0f * 2.0f * PI_F * 1.25f) * 6.0f;

                                pts[i * 2] = x;
                                pts[i * 2 + 1] = y;
                        }
                        ic_poly(pts, 16, IC_STROKE);
                }
                break;

        }

        glPopMatrix();
}

/* --- frame -------------------------------------------------------------- */

/* every control is a Material 3 surface; the chosen one is the filled variant */
static void chip(float x, float y, float w, float h, int on, float a,
                 float cr, float cg, float cb)
{
        panel(x, y, w, h, a, on, cr, cg, cb);
}

static void draw_header(float a, float cr, float cg, float cb)
{
        static const char *const tab_label[2] = { "LED", "THEME" };
        const char *sub = view == VIEW_THEME ? "INTERFACE THEME"
                                            : "PS BUTTON LED CONTROLLER";

        text(32.0f, 12.0f, 44.0f, F_MED, "LUMIVITA", PAPER[0], PAPER[1], PAPER[2], a);
        text(34.0f, 56.0f, 16.0f, F_REG, sub, ON_VARIANT.r, ON_VARIANT.g,
             ON_VARIANT.b, a * 0.9f);

        for (int i = 0; i < 2; i++) {
                float tx = TAB_X + (float)i * (TAB_W + TAB_GAP);
                int on = (i == view);

                chip(tx, TAB_Y, TAB_W, TAB_H, on, a, cr, cg, cb);
                text_mid(tx + TAB_W * 0.5f, TAB_Y + 9.0f, 16.0f, F_REG, tab_label[i],
                         on ? 0.94f : 0.52f, on ? 0.97f : 0.60f, on ? 1.00f : 0.72f,
                         a * (on ? 1.0f : 0.85f));
        }
}

static void draw_led_view(float a, float cr, float cg, float cb)
{
        float lvl = led_level(t_now);

        for (int i = 0; i < TGT_COUNT; i++) {
                int on = (i == target);
                float px = pill_x(i);

                chip(px, PILL_Y, PILL_W, PILL_H, on, a, cr, cg, cb);

                text_mid(px + PILL_W * 0.5f, PILL_Y + 9.0f, 16.0f, F_REG, tgt_name[i],
                         on ? 0.980f : 0.840f, on ? 0.960f : 0.820f, on ? 1.000f : 0.870f,
                         a * (on ? 1.0f : 0.85f));
        }

        led_gauge(480.0f, GAUGE_CY, GAUGE_R, lvl, a, cr, cg, cb);
        text_mid(480.0f, 276.0f, 40.0f, F_MED, mode_name[mode],
                 PAPER[0], PAPER[1], PAPER[2], a * 0.95f);
        text_mid(480.0f, 316.0f, 16.0f, F_REG, mode_note[mode],
                 ON_VARIANT.r, ON_VARIANT.g, ON_VARIANT.b, a * 0.9f);

        text(34.0f, 316.0f, 16.0f, F_REG, tgt_note[target],
             0.640f, 0.620f, 0.660f, a * 0.9f);

        /* the carousel. every card is placed from the scroll, so a drag moves
         * the row instead of flinging a highlight around */
        for (int pass = 0; pass < 2; pass++) {
                for (int i = 0; i < MODE_COUNT; i++) {
                        int on = (i == mode);
                        float d, x, k, lift, y;

                        if ((pass == 0) != on)
                                continue;

                        d = (float)i - scroll;
                        x = 480.0f + d * CARD_STEP - CARD_W * 0.5f;

                        if (x > SCREEN_W + 40.0f || x + CARD_W < -40.0f)
                                continue;

                        k = clampf(1.0f - fabsf(d), 0.0f, 1.0f);
                        lift = 10.0f * k;
                        y = CARD_Y - lift;

                        panel(x, y, CARD_W, CARD_H + lift, a * (0.40f + 0.60f * k),
                              on, cr, cg, cb);

                        draw_icon(i, x + CARD_W * 0.5f, y + 30.0f, 30.0f,
                                  on ? ON_SURFACE.r : 0.62f + 0.14f * k,
                                  on ? ON_SURFACE.g : 0.60f + 0.14f * k,
                                  on ? ON_SURFACE.b : 0.64f + 0.14f * k,
                                  a * (0.45f + 0.55f * k));

                        text_mid(x + CARD_W * 0.5f, y + CARD_H + lift - 36.0f, 18.0f, F_REG,
                                 mode_name[i],
                                 on ? ON_SURFACE.r : 0.600f + 0.12f * k,
                                 on ? ON_SURFACE.g : 0.580f + 0.12f * k,
                                 on ? ON_SURFACE.b : 0.620f + 0.12f * k,
                                 a * (0.45f + 0.55f * k));
                }
        }
}

/* the equaliser: six bands, each a vertical slider. the knob sits where the
 * gain is and the bar fills from 0 dB, so a cut reads as a cut rather than as
 * a short bar. */
#define TH_CARD_W 210.0f
#define TH_CARD_H  84.0f
#define TH_GAP     16.0f
#define TH_X0     149.0f
#define TH_Y0     140.0f

static void th_card_pos(int i, float *x, float *y)
{
        *x = TH_X0 + (float)(i % 3) * (TH_CARD_W + TH_GAP);
        *y = TH_Y0 + (float)(i / 3) * (TH_CARD_H + TH_GAP);
}

static void draw_theme_view(float a, float cr, float cg, float cb)
{
        text_mid(480.0f, 104.0f, 16.0f, F_REG, "TAP A THEME",
                 ON_VARIANT.r, ON_VARIANT.g, ON_VARIANT.b, a * 0.85f);

        for (int i = 0; i < THEME_COUNT; i++) {
                float x, y;
                const Theme *t = &themes[i];
                int on = (i == theme_index);

                th_card_pos(i, &x, &y);

                chip(x, y, TH_CARD_W, TH_CARD_H, on, a, cr, cg, cb);

                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glBegin(GL_QUADS);
                glColor4f(t->accent.r, t->accent.g, t->accent.b, a);
                quad(x + 18.0f, y + 16.0f, 52.0f, 26.0f);
                glColor4f(t->warm.r, t->warm.g, t->warm.b, a);
                quad(x + 76.0f, y + 16.0f, 52.0f, 26.0f);
                glEnd();

                text(x + 18.0f, y + 54.0f, 17.0f, F_MED, t->name,
                     on ? 0.980f : 0.840f, on ? 0.960f : 0.820f,
                     on ? 1.000f : 0.870f, a * (on ? 1.0f : 0.85f));
        }
}

static void draw_frame(float dt)
{
        float a = fade_in;
        float cr = ACCENT[0], cg = ACCENT[1], cb = ACCENT[2];

        if (target != TGT_PS) {
                cr = WARM[0];
                cg = WARM[1];
                cb = WARM[2];
        }

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        begin_2d();
        backdrop(a);

        draw_header(a, cr, cg, cb);

        if (view == VIEW_THEME)
                draw_theme_view(a, cr, cg, cb);
        else
                draw_led_view(a, cr, cg, cb);

        if (raw_mode >= 0) {
                char raw[32];

                snprintf(raw, sizeof(raw), "RAW MODE 0x%02X", raw_mode);
                text(300.0f, 452.0f, 15.0f, F_REG, raw,
                     TERT_CONT.r + 0.35f, TERT_CONT.g + 0.35f, TERT_CONT.b + 0.35f, a * 0.95f);
        }

        if (raw_target >= 0) {
                char raw[32];

                snprintf(raw, sizeof(raw), "RAW TARGET 0x%02X", raw_target);
                text(300.0f, 470.0f, 15.0f, F_REG, raw,
                     TERT_CONT.r + 0.35f, TERT_CONT.g + 0.35f, TERT_CONT.b + 0.35f, a * 0.95f);
        }

        if (drv_state != DRV_NONE) {
                const char *st = cmd_status == 1 ? "LED COMMAND WRITTEN"
                               : cmd_status == 2 ? "LED COMMAND FAILED"
                                                 : "LED COMMAND PENDING";

                text(34.0f, 470.0f, 15.0f, F_REG, st,
                     cmd_status == 1 ? PRIMARY.r : cmd_status == 2 ? ERROR.r : 0.560f,
                     cmd_status == 1 ? PRIMARY.g : cmd_status == 2 ? ERROR.g : 0.540f,
                     cmd_status == 1 ? PRIMARY.b : cmd_status == 2 ? ERROR.b : 0.590f,
                     a * 0.9f);
        }

        text(34.0f, 486.0f, 16.0f, F_REG, drv_line,
             drv_state >= DRV_LOADED ? PRIMARY.r : ERROR.r,
             drv_state >= DRV_LOADED ? PRIMARY.g : ERROR.g,
             drv_state >= DRV_LOADED ? PRIMARY.b : ERROR.b,
             a * 0.9f);

        if (audio_run && audio_errors) {
                char err[64];

                snprintf(err, sizeof(err), "SYNTH @%08X LAT %u MAX %u ERR %d",
                         audio_prio_used, audio_lat, audio_lat_max, audio_errors);
                text(34.0f, 502.0f, 15.0f, F_REG, err,
                     ERROR.r, ERROR.g, ERROR.b, a * 0.9f);
        } else if (audio_note[0]) {
                text(34.0f, 502.0f, 15.0f, F_REG, audio_note,
                     audio_run ? PRIMARY.r : ERROR.r,
                     audio_run ? PRIMARY.g : ERROR.g,
                     audio_run ? PRIMARY.b : ERROR.b,
                     a * 0.9f);
        }

        text(560.0f, 486.0f, 16.0f, F_REG, "TAP  DRAG  START QUIT",
             0.560f, 0.540f, 0.590f, a * 0.85f);

        end_2d();

        fade_in = approach(fade_in, 1.0f, dt, 6.0f);
        pulse = approach(pulse, 0.0f, dt, 5.0f);
}

/* --- input ------------------------------------------------------------- */

/* The command file is the only thing this app may write, and the layout is
 * not confirmed yet, so the write is compiled out until it is. Nothing here
 * touches the driver, config.txt or the tai directory. */
/* X is not a confirmation - the centred card is already live. It forces the
 * record out again, which is what you want after the plugin starts or the
 * console has been asleep. */
static void apply(void)
{
        pulse = 1.0f;
        cmd_written = 0;
}

static void tap(float x, float y)
{
        /* the tab row and the pill row overlap vertically, so a miss here has
         * to fall through instead of swallowing the tap */
        if (y >= TAB_Y && y <= TAB_Y + TAB_H) {
                for (int i = 0; i < 2; i++) {
                        float tx = TAB_X + (float)i * (TAB_W + TAB_GAP);

                        if (x >= tx && x <= tx + TAB_W) {
                                view = i;
                                pulse = 0.4f;
                                return;
                        }
                }
        }

        if (view == VIEW_THEME) {
                for (int i = 0; i < THEME_COUNT; i++) {
                        float cx, cy;

                        th_card_pos(i, &cx, &cy);

                        if (x >= cx && x <= cx + TH_CARD_W &&
                            y >= cy && y <= cy + TH_CARD_H) {
                                theme_apply(i);
                                theme_save();
                                pulse = 0.5f;
                                return;
                        }
                }
                return;
        }

        if (view == VIEW_LED &&
            y >= CARD_Y - 16.0f && y <= CARD_Y + CARD_H + 12.0f) {
                int i = (int)floorf(scroll + (x - 480.0f) / CARD_STEP + 0.5f);

                mode = i < 0 ? 0 : (i >= MODE_COUNT ? MODE_COUNT - 1 : i);
                pulse = 0.6f;
                return;
        }

        if (y >= PILL_Y && y <= PILL_Y + PILL_H) {
                for (int i = 0; i < TGT_COUNT; i++) {
                        float px = pill_x(i);

                        if (x >= px && x <= px + PILL_W) {
                                target = i;
                                pulse = 0.5f;
                                return;
                        }
                }
                return;
        }

        apply();
}

static void poll(void)
{
        SceCtrlData pad;
        SceTouchData td;
        static unsigned prev;

        sceCtrlPeekBufferPositive(0, &pad, 1);

        if ((pad.buttons & SCE_CTRL_UP) && !(prev & SCE_CTRL_UP)) {
                if (view == VIEW_LED)
                        mode = (mode + MODE_COUNT - 1) % MODE_COUNT;
                pulse = 0.6f;
        }
        if ((pad.buttons & SCE_CTRL_DOWN) && !(prev & SCE_CTRL_DOWN)) {
                if (view == VIEW_LED)
                        mode = (mode + 1) % MODE_COUNT;
                pulse = 0.6f;
        }
        if ((pad.buttons & SCE_CTRL_LEFT) && !(prev & SCE_CTRL_LEFT)) {
                if (view == VIEW_THEME) {
                        theme_apply((theme_index + THEME_COUNT - 1) % THEME_COUNT);
                        theme_save();
                } else {
                        target = (target + TGT_COUNT - 1) % TGT_COUNT;
                }
        }
        if ((pad.buttons & SCE_CTRL_RIGHT) && !(prev & SCE_CTRL_RIGHT)) {
                if (view == VIEW_THEME) {
                        theme_apply((theme_index + 1) % THEME_COUNT);
                        theme_save();
                } else {
                        target = (target + 1) % TGT_COUNT;
                }
        }
        if (pad.buttons & SCE_CTRL_LTRIGGER) {
                if ((pad.buttons & SCE_CTRL_RIGHT) && !(prev & SCE_CTRL_RIGHT)) {
                        if (raw_target < 0)
                                raw_target = target_mask();
                        raw_target = raw_target >= 15 ? 15 : raw_target + 1;
                        pulse = 0.6f;
                }
                if ((pad.buttons & SCE_CTRL_LEFT) && !(prev & SCE_CTRL_LEFT)) {
                        if (raw_target < 0)
                                raw_target = target_mask();
                        raw_target = raw_target <= 0 ? 0 : raw_target - 1;
                        pulse = 0.6f;
                }
        }
        if (pad.buttons & SCE_CTRL_RTRIGGER) {
                if ((pad.buttons & SCE_CTRL_RIGHT) && !(prev & SCE_CTRL_RIGHT)) {
                        if (raw_mode < 0)
                                raw_mode = mode;
                        raw_mode = raw_mode >= MODE_COUNT - 1 ? MODE_COUNT - 1 : raw_mode + 1;
                        pulse = 0.6f;
                }
                if ((pad.buttons & SCE_CTRL_LEFT) && !(prev & SCE_CTRL_LEFT)) {
                        if (raw_mode < 0)
                                raw_mode = mode;
                        raw_mode = raw_mode <= 0 ? 0 : raw_mode - 1;
                        pulse = 0.6f;
                }
        }
        if ((pad.buttons & SCE_CTRL_SQUARE) && !(prev & SCE_CTRL_SQUARE))
                view = (view == VIEW_THEME) ? VIEW_LED : VIEW_THEME;
        if ((pad.buttons & SCE_CTRL_CROSS) && !(prev & SCE_CTRL_CROSS))
                apply();
        if ((pad.buttons & SCE_CTRL_START) && !(prev & SCE_CTRL_START))
                sceKernelExitProcess(0);

        prev = pad.buttons;

        /* the panel reports in 1920x1088; the screen is half that */
        sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1);

        if (td.reportNum > 0) {
                float tx = (float)td.report[0].x * 0.5f;
                float ty = (float)td.report[0].y * 0.5f;

                if (!touch.down) {
                        touch.down = 1;
                        touch.moved = 0;
                        touch.start_x = tx;
                        touch.start_y = ty;
                        touch.x = tx;
                        touch.y = ty;
                } else {
                        float dx = tx - touch.x;

                        if (fabsf(tx - touch.start_x) > 10.0f ||
                            fabsf(ty - touch.start_y) > 10.0f)
                                touch.moved = 1;

                        if (view == VIEW_LED &&
                                   touch.start_y >= CARD_Y - 16.0f &&
                                   touch.start_y <= CARD_Y + CARD_H + 12.0f) {
                                /* drag the row itself; the same gesture on the
                                 * gauge or the pills is ignored rather than
                                 * stealing the swipe */
                                scroll = clampf(scroll - dx / CARD_STEP,
                                                0.0f, (float)(MODE_COUNT - 1));
                        }

                        touch.x = tx;
                        touch.y = ty;
                }

                if (touch.moved && view == VIEW_LED) {
                        int i = (int)floorf(scroll + 0.5f);

                        mode = i < 0 ? 0 : (i >= MODE_COUNT ? MODE_COUNT - 1 : i);
                }
        } else if (touch.down) {
                touch.down = 0;

                if (!touch.moved)
                        tap(touch.x, touch.y);
        }

        audio_sync();
        watch_driver();
        cmd_push();
}

int main(void)
{
        vglInit(0x800000);
        glViewport(0, 0, SCREEN_W, SCREEN_H);
        glClearColor(0.016f, 0.020f, 0.027f, 1.0f);

        build_font_texture();
        fonts_init();

        sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
        sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

        detect_driver();
        theme_load();

        scroll = (float)mode;

        for (;;) {
                float dt = 1.0f / 60.0f;

                t_now += dt;

                poll();

                if (!touch.down && view == VIEW_LED)
                        scroll = approach(scroll, (float)mode, dt, 12.0f);

                draw_frame(dt);
                vglSwapBuffers(GL_TRUE);
        }

        return 0;
}
