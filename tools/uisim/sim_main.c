/* uisim: renders the real UI to PNG files. See README.md. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include "app.h"
#include "freertos/task.h"
#include "set.h"
#include "sim.h"
#include "ui.h"

#define SETTLE_MS   1500    /* after start, before the first action */
#define WARMUP_S    180     /* fake seconds of nav loop before the UI starts (GNSS trusted, histories) */

typedef struct {
    enum { A_TAP, A_LONG, A_TAPT, A_DRAG, A_WAIT, A_SHOT, A_DUMP, A_CHECK } kind;
    int x, y, x2, y2, ms;
    const char *s;
} act_t;

static act_t s_act[256];
static int s_nact, s_i, s_phase, s_problems;
static int64_t s_until_us, s_next_1hz_us;

static void die(const char *msg, const char *what)
{
    fprintf(stderr, "uisim: %s%s%s\n", msg, what ? ": " : "", what ? what : "");
    exit(2);
}

/* ---- PNG (RGB, zlib "stored" blocks: no library needed) ------------------------------- */
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    if (!tab[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            tab[i] = c;
        }
    }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = tab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void chunk(FILE *f, const char *type, const uint8_t *d, size_t n)
{
    uint8_t *b = malloc(n + 8), h[4];
    memcpy(b, type, 4);
    memcpy(b + 4, d, n);
    be32(h, (uint32_t)n);
    fwrite(h, 1, 4, f);
    fwrite(b, 1, n + 4, f);
    be32(h, crc32_of(b, n + 4));
    fwrite(h, 1, 4, f);
    free(b);
}

static void save_png(const char *path)
{
    const uint8_t *fb = sim_front_buffer();
    if (!fb) die("nothing has been drawn yet", path);
    const size_t raw_n = (size_t)UI_H * (1 + UI_W * 3);
    uint8_t *raw = malloc(raw_n), *o = raw;
    for (int y = 0; y < UI_H; y++) {
        *o++ = 0;
        for (int x = 0; x < UI_W; x++) {
            const unsigned v = fb[(y * UI_W + x) * 2] | (fb[(y * UI_W + x) * 2 + 1] << 8);
            const unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
            *o++ = (r << 3) | (r >> 2);         /* same expansion as tools/serial_replay/shot.py */
            *o++ = (g << 2) | (g >> 4);
            *o++ = (b << 3) | (b >> 2);
        }
    }
    uint8_t *z = malloc(raw_n + raw_n / 65535 * 5 + 32), *p = z;
    *p++ = 0x78; *p++ = 0x01;
    uint32_t s1 = 1, s2 = 0;
    for (size_t off = 0; off < raw_n;) {
        const size_t n = raw_n - off > 65535 ? 65535 : raw_n - off;
        *p++ = off + n == raw_n;
        *p++ = n & 0xFF; *p++ = n >> 8; *p++ = ~n & 0xFF; *p++ = (~n >> 8) & 0xFF;
        memcpy(p, raw + off, n);
        p += n;
        off += n;
    }
    for (size_t i = 0; i < raw_n; i++) {
        s1 = (s1 + raw[i]) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    be32(p, (s2 << 16) | s1);
    p += 4;

    FILE *f = fopen(path, "wb");
    if (!f) die("cannot write", path);
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13] = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 2, 0, 0, 0 };
    be32(ihdr, UI_W);
    be32(ihdr + 4, UI_H);
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (size_t)(p - z));
    chunk(f, "IEND", ihdr, 0);
    fclose(f);
    free(z);
    free(raw);
    printf("shot %s\n", path);
}

/* ---- Script: driven from the UI task's vTaskDelay ------------------------------------- */
static void wait_ms(int ms) { s_until_us = sim_us + (int64_t)ms * 1000; }

static void script_step(void)
{
    while (sim_us >= s_until_us) {
        if (s_i >= s_nact) {
            fflush(stdout);
            exit(s_problems < 0 ? 1 : 0);
        }
        act_t *a = &s_act[s_i];
        switch (a->kind) {
        case A_TAPT:
        case A_TAP:
        case A_LONG:
            if (s_phase == 0) {
                if (a->kind == A_TAPT) {
                    lv_obj_t *o = sim_find_text(a->s);
                    if (!o) die("no visible label with text", a->s);
                    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
                    lv_obj_update_layout(o);
                    lv_area_t c;
                    lv_obj_get_coords(o, &c);
                    a->x = (c.x1 + c.x2) / 2;
                    a->y = (c.y1 + c.y2) / 2;
                }
                sim_touch(true, a->x, a->y);
                wait_ms(a->kind == A_LONG ? 900 : 120);
                s_phase = 1;
            } else {
                sim_touch(false, a->x, a->y);
                wait_ms(600);
                s_phase = 0;
                s_i++;
            }
            break;
        case A_DRAG:            /* 20 steps of 30 ms, hold, release */
            if (s_phase <= 20) {
                sim_touch(true, a->x + (a->x2 - a->x) * s_phase / 20, a->y + (a->y2 - a->y) * s_phase / 20);
                wait_ms(s_phase == 20 ? 400 : 30);
                s_phase++;
            } else {
                sim_touch(false, a->x2, a->y2);
                wait_ms(1200);
                s_phase = 0;
                s_i++;
            }
            break;
        case A_WAIT:
            wait_ms(a->ms);
            s_i++;
            break;
        case A_SHOT:
            save_png(a->s);
            s_i++;
            break;
        case A_DUMP:
            sim_dump(a->s);
            s_i++;
            break;
        case A_CHECK:
            sim_check();
            s_i++;
            break;
        }
    }
}

void vTaskDelay(TickType_t ticks)
{
    sim_advance_ms(ticks);
    if (sim_us >= s_next_1hz_us) {
        s_next_1hz_us += 1000000;
        sim_app_step_1hz();
    }
    script_step();
}

/* Label texts given on the command line contain non-ASCII (middle dot, degree): take them as UTF-8,
 * not in the ANSI code page that main()'s argv uses. */
static char **utf8_args(int *argc, char **argv)
{
    wchar_t **w = CommandLineToArgvW(GetCommandLineW(), argc);
    if (!w) return argv;
    char **out = calloc((size_t)*argc + 1, sizeof *out);
    for (int i = 0; i < *argc; i++) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
        out[i] = malloc((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, w[i], -1, out[i], n, NULL, NULL);
    }
    LocalFree(w);
    return out;
}

/* ---- Command line ---------------------------------------------------------------------- */
static const char *const PAGES[UI_PAGE_COUNT] = { "dash", "nav", "wind", "ais", "energy", "graphs", "weather", "settings" };
static const char *const THEMES[] = { "day", "dusk", "night" };

static int lookup(const char *s, const char *const *tab, int n, const char *what)
{
    for (int i = 0; i < n; i++) {
        if (!strcmp(s, tab[i])) return i;
    }
    die(what, s);
    return 0;
}

static act_t *add(int kind)
{
    if (s_nact >= (int)(sizeof s_act / sizeof s_act[0])) die("too many actions", NULL);
    s_act[s_nact].kind = kind;
    return &s_act[s_nact++];
}

static void usage(void)
{
    puts("uisim [options] [actions]\n"
         "  --page dash|nav|wind|ais|energy|graphs|weather|settings   (default dash)\n"
         "  --section NAME     settings section, e.g. \"Display & units\" (implies --page settings)\n"
         "  --theme day|dusk|night\n"
         "  --utc SECONDS      Unix time at start (default 2027-06-08 09:00 UTC)\n"
         "  --no-ruuvi         no RuuviTags\n"
         "  --alarms           demo alarms (dangerous AIS target, falling pressure): banner shown\n"
         "  --no-utc           no GNSS time (history axes show ages)\n"
         "  --silent S         the \"Outside\" RuuviTag stops sending S seconds after start\n"
         "  --verbose          firmware log lines\n"
         "actions, in order:\n"
         "  tap X,Y | long X,Y | drag X1,Y1:X2,Y2 | tapt \"label text\" | wait MS | shot FILE.png | dump [FILE.txt] | check\n"
         "  (no actions: check, then shot <page>.png)");
    exit(0);
}

int main(int argc, char **argv)
{
    int page = UI_PAGE_DASH, theme = 0;
    const char *section = NULL;
    act_t user[256];
    SetConsoleOutputCP(CP_UTF8);
    argv = utf8_args(&argc, argv);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
#define NEED() do { if (!v) die("missing value after", a); i++; } while (0)
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) usage();
        else if (!strcmp(a, "--page")) { NEED(); page = lookup(v, PAGES, UI_PAGE_COUNT, "unknown page"); }
        else if (!strcmp(a, "--section")) { NEED(); section = v; page = UI_PAGE_SETTINGS; }
        else if (!strcmp(a, "--theme")) { NEED(); theme = lookup(v, THEMES, 3, "unknown theme"); }
        else if (!strcmp(a, "--utc")) { NEED(); sim_utc0 = (nd_utc_ms_t)strtoll(v, NULL, 10) * 1000; }
        else if (!strcmp(a, "--no-ruuvi")) sim_demo_ruuvi = false;
        else if (!strcmp(a, "--alarms")) sim_demo_alarms = true;
        else if (!strcmp(a, "--no-utc")) sim_no_utc = true;
        else if (!strcmp(a, "--silent")) { NEED(); sim_silent_s = atoi(v); }
        else if (!strcmp(a, "--verbose")) sim_verbose = 1;
        else if (!strcmp(a, "tap") || !strcmp(a, "long")) {
            NEED();
            act_t *t = add(a[0] == 't' ? A_TAP : A_LONG);
            if (sscanf(v, "%d,%d", &t->x, &t->y) != 2) die("expected X,Y", v);
        }
        else if (!strcmp(a, "drag")) {
            NEED();
            act_t *t = add(A_DRAG);
            if (sscanf(v, "%d,%d:%d,%d", &t->x, &t->y, &t->x2, &t->y2) != 4) die("expected X1,Y1:X2,Y2", v);
        }
        else if (!strcmp(a, "tapt")) { NEED(); add(A_TAPT)->s = v; }
        else if (!strcmp(a, "wait")) { NEED(); add(A_WAIT)->ms = atoi(v); }
        else if (!strcmp(a, "shot")) { NEED(); add(A_SHOT)->s = v; }
        else if (!strcmp(a, "check")) add(A_CHECK);
        else if (!strcmp(a, "dump")) {
            act_t *t = add(A_DUMP);
            t->s = NULL;
            if (v && strstr(v, ".txt")) { t->s = v; i++; }
        }
        else die("unknown argument (see --help)", a);
    }

    static char def_png[32];
    const int nuser = s_nact;
    memcpy(user, s_act, sizeof(act_t) * (size_t)nuser);
    s_nact = 0;
    add(A_WAIT)->ms = SETTLE_MS;
    if (section) add(A_TAPT)->s = section;
    if (!nuser) {
        add(A_CHECK);
        snprintf(def_png, sizeof def_png, "%s.png", PAGES[page]);
        add(A_SHOT)->s = def_png;
    }
    for (int i = 0; i < nuser; i++) {
        *add(user[i].kind) = user[i];
    }

    sim_app_init();
    set_put_i(SET_UI_PAGE, page);
    set_put_i(SET_DISP_THEME, theme);
    sim_demo_init();
    for (int s = 0; s < WARMUP_S; s++) {
        sim_advance_ms(1000);
        sim_app_step_1hz();
    }
    s_next_1hz_us = sim_us + 1000000;
    wait_ms(0);
    app_ui_start();             /* runs ui_task(); it never returns, script_step() exits */
    return 1;
}
