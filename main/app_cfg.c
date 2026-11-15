/* Settings -> component configuration.
 *
 * T40a: minimal version (component defaults, backlight, engine persistence).
 * T40b replaces this with the full mapping of every setting (see TASKS.md).
 */
#include "app.h"
#include "set.h"

void app_cfg_navcore(nc_config_t *c) { nc_config_defaults(c); }
void app_cfg_ais(ais_config_t *c)    { ais_config_default(c); }

void app_cfg_engine(eng_config_t *c, eng_persist_t *saved)
{
    eng_config_default(c);
    *saved = (eng_persist_t){0};
}

void app_cfg_save_engine(const eng_persist_t *p) { (void)p; }
void app_cfg_alarm_enables(nd_time_ms_t now)     { (void)now; }

uint8_t app_cfg_backlight_pct(void)
{
    switch (set_get_i(SET_DISP_THEME)) {
    case SET_THEME_NIGHT: return (uint8_t)(set_get_f(SET_BRIGHT_NIGHT) * 100.0 + 0.5);
    case SET_THEME_DUSK:  return (uint8_t)(set_get_f(SET_BRIGHT_DUSK) * 100.0 + 0.5);
    default:              return (uint8_t)(set_get_f(SET_BRIGHT_DAY) * 100.0 + 0.5);
    }
}
