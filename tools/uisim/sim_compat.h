/* Force-included in every non-LVGL source: newlib functions that MinGW lacks. */
#pragma once

#include <stddef.h>
#include <string.h>
#include <time.h>

/* Local time is always Finland (EET/EEST), the firmware's default TZ. */
struct tm *sim_localtime_r(const time_t *t, struct tm *out);
struct tm *sim_gmtime_r(const time_t *t, struct tm *out);
#undef localtime_r
#undef gmtime_r
#define localtime_r sim_localtime_r
#define gmtime_r    sim_gmtime_r

/* msvcrt's %Z is a long Windows zone name; the board prints EET / EEST. */
size_t sim_strftime(char *s, size_t n, const char *fmt, const struct tm *tm);
#define strftime sim_strftime

int sim_setenv(const char *name, const char *value, int overwrite);
#define setenv sim_setenv

size_t sim_strlcpy(char *dst, const char *src, size_t cap);
#define strlcpy sim_strlcpy
