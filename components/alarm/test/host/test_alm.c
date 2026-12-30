#include "unity.h"
#include "alm.h"
#include <string.h>

/* ---- recording callbacks ---- */
static int          n_banner, n_boost, n_jump, n_buzz, n_ev;
static alm_banner_t last_banner;
static bool         last_boost;
static alm_page_t   last_page;
static alm_buzzer_t last_buzz;
static nd_event_t   evs[64];
static alm_callbacks_t cb;

static void on_banner(void *c, const alm_banner_t *b) { (void)c; n_banner++; last_banner = *b; }
static void on_boost(void *c, bool v) { (void)c; n_boost++; last_boost = v; }
static void on_jump(void *c, alm_page_t p) { (void)c; n_jump++; last_page = p; }
static void on_buzz(void *c, alm_buzzer_t p) { (void)c; n_buzz++; last_buzz = p; }
static void on_ev(const nd_event_t *e, void *c) { (void)c; if (n_ev < 64) evs[n_ev] = *e; n_ev++; }

void setUp(void)
{
    n_banner = n_boost = n_jump = n_buzz = n_ev = 0;
    memset(&last_banner, 0, sizeof last_banner);
    last_boost = false; last_page = ALM_PAGE_NONE; last_buzz = ALM_BUZZER_NONE;
    memset(&cb, 0, sizeof cb);
    cb.banner = on_banner; cb.backlight_boost = on_boost; cb.page_jump = on_jump;
    cb.buzzer_pattern = on_buzz; cb.event = on_ev;
    alm_init(&cb);
}
void tearDown(void) {}

#define H ALM_PRIO_HIGH
#define M ALM_PRIO_MEDIUM
#define L ALM_PRIO_LOW

void test_raise_ack_clear(void)
{
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "Shallow 1.9 m", 1000));
    TEST_ASSERT_EQUAL_INT(1, n_ev);
    TEST_ASSERT_EQUAL(ND_EV_ALARM_RAISED, evs[0].type);
    TEST_ASSERT_EQUAL_INT(ND_ALARM_SHALLOW_WATER, evs[0].a);
    TEST_ASSERT_EQUAL_INT(H, evs[0].b);
    TEST_ASSERT_TRUE(last_banner.valid);
    TEST_ASSERT_EQUAL_STRING("Shallow 1.9 m", last_banner.text);
    TEST_ASSERT_TRUE(last_boost);
    TEST_ASSERT_EQUAL_INT(ALM_PAGE_NAV, last_page);

    TEST_ASSERT_EQUAL(ND_OK, alm_ack(ND_ALARM_SHALLOW_WATER, 0, 2000));
    TEST_ASSERT_EQUAL(ND_EV_ALARM_ACKED, evs[1].type);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(1, c.total);          /* still shown while condition active */
    TEST_ASSERT_EQUAL_INT(0, c.unacked);
    TEST_ASSERT_FALSE(last_boost);              /* but unboosted */
    TEST_ASSERT_TRUE(last_banner.valid);
    TEST_ASSERT_TRUE(last_banner.acked);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());

    TEST_ASSERT_EQUAL(ND_OK, alm_clear(ND_ALARM_SHALLOW_WATER, 0, 3000));
    TEST_ASSERT_EQUAL(ND_EV_ALARM_CLEARED, evs[2].type);
    alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);
    TEST_ASSERT_FALSE(last_banner.valid);
    TEST_ASSERT_EQUAL_INT(3, n_ev);
}

void test_clear_then_ack(void)
{
    alm_raise(ND_ALARM_GNSS_LOST, 0, H, "GNSS lost", 1000);
    TEST_ASSERT_EQUAL(ND_OK, alm_clear(ND_ALARM_GNSS_LOST, 0, 2000));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_GNSS_LOST, 0, &i));   /* stays until acked */
    TEST_ASSERT_FALSE(i.active);
    TEST_ASSERT_FALSE(i.acked);
    TEST_ASSERT_TRUE(last_boost);                            /* still unacked */
    TEST_ASSERT_EQUAL(ND_OK, alm_ack(ND_ALARM_GNSS_LOST, 0, 3000));
    TEST_ASSERT_FALSE(alm_find(ND_ALARM_GNSS_LOST, 0, NULL));
    TEST_ASSERT_FALSE(last_boost);
    TEST_ASSERT_FALSE(last_banner.valid);
    TEST_ASSERT_EQUAL(ND_EV_ALARM_CLEARED, evs[1].type);
    TEST_ASSERT_EQUAL(ND_EV_ALARM_ACKED, evs[2].type);
}

void test_unknown_clear_ack(void)
{
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, alm_clear(ND_ALARM_GNSS_LOST, 0, 1));
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, alm_ack(ND_ALARM_GNSS_LOST, 0, 1));
    TEST_ASSERT_EQUAL_INT(0, n_ev);
    TEST_ASSERT_EQUAL(ND_ERR_ARG, alm_raise(ND_ALARM_NONE, 0, H, "x", 1));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, alm_raise(ND_ALARM_COUNT, 0, H, "x", 1));
}

void test_raise_while_acked_active_keeps_ack(void)
{
    alm_raise(ND_ALARM_AIS_DANGER, 123, H, "AIS 1", 1000);
    alm_ack(ND_ALARM_AIS_DANGER, 123, 2000);
    int ev = n_ev, jumps = n_jump;
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_AIS_DANGER, 123, H, "AIS 2", 60000));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_AIS_DANGER, 123, &i));
    TEST_ASSERT_TRUE(i.acked);
    TEST_ASSERT_EQUAL_STRING("AIS 2", i.text);   /* text refreshed */
    TEST_ASSERT_EQUAL_INT(ev, n_ev);             /* no new event */
    TEST_ASSERT_EQUAL_INT(jumps, n_jump);
    TEST_ASSERT_FALSE(last_boost);
}

void test_reraise_after_ack(void)
{
    alm_raise(ND_ALARM_AIS_DANGER, 123, H, "AIS", 1000);
    alm_ack(ND_ALARM_AIS_DANGER, 123, 2000);
    TEST_ASSERT_FALSE(last_boost);
    alm_user_activity(100000);
    TEST_ASSERT_EQUAL(ND_OK, alm_reraise(ND_ALARM_AIS_DANGER, 123, NULL, 200000));
    alm_info_t i;
    alm_find(ND_ALARM_AIS_DANGER, 123, &i);
    TEST_ASSERT_FALSE(i.acked);
    TEST_ASSERT_TRUE(last_boost);
    TEST_ASSERT_EQUAL(ALM_BUZZER_FAST_BEEPS, alm_buzzer_pattern());
    TEST_ASSERT_EQUAL_INT(2, n_jump);
    TEST_ASSERT_EQUAL(ND_EV_ALARM_RAISED, evs[n_ev - 1].type);
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, alm_reraise(ND_ALARM_AIS_DANGER, 999, NULL, 1));
}

void test_raise_after_clear_unacked_reactivates(void)
{
    alm_raise(ND_ALARM_GNSS_REJECTED, 0, H, "a", 1000);
    alm_clear(ND_ALARM_GNSS_REJECTED, 0, 2000);
    int jumps = n_jump;
    alm_raise(ND_ALARM_GNSS_REJECTED, 0, H, "b", 3000);
    alm_info_t i;
    alm_find(ND_ALARM_GNSS_REJECTED, 0, &i);
    TEST_ASSERT_TRUE(i.active);
    TEST_ASSERT_FALSE(i.acked);
    TEST_ASSERT_EQUAL_INT(jumps, n_jump);        /* already on screen: no second jump */
    TEST_ASSERT_EQUAL(ND_EV_ALARM_RAISED, evs[n_ev - 1].type);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(1, c.total);
}

void test_banner_highest_priority(void)
{
    alm_raise(ND_ALARM_DATA_MISSING, 5, L, "STW stale", 1000);
    TEST_ASSERT_EQUAL_STRING("STW stale", last_banner.text);
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "SOC 18%", 2000);
    TEST_ASSERT_EQUAL_STRING("SOC 18%", last_banner.text);
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "Shallow", 3000);
    TEST_ASSERT_EQUAL_STRING("Shallow", last_banner.text);
    TEST_ASSERT_EQUAL_INT(2, last_banner.more);
    /* ack the High: unacked Medium takes the banner */
    alm_ack_banner(4000);
    TEST_ASSERT_EQUAL_STRING("SOC 18%", last_banner.text);
    TEST_ASSERT_FALSE(last_banner.acked);
    alm_ack_banner(5000);
    TEST_ASSERT_EQUAL_STRING("STW stale", last_banner.text);
    alm_ack_banner(6000);
    /* all acked, still active: highest priority acked alarm remains */
    TEST_ASSERT_TRUE(last_banner.valid);
    TEST_ASSERT_EQUAL_STRING("Shallow", last_banner.text);
    TEST_ASSERT_TRUE(last_banner.acked);
}

void test_list_sorted_and_counts(void)
{
    alm_raise(ND_ALARM_DATA_MISSING, 1, L, "low", 1000);
    alm_raise(ND_ALARM_BATT_VOLT_LOW, 0, M, "med1", 2000);
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "high2", 4000);
    alm_raise(ND_ALARM_BATT_VOLT_HIGH, 0, M, "med0", 1500);
    alm_raise(ND_ALARM_GNSS_LOST, 0, H, "high1", 3000);
    alm_info_t l[8];
    TEST_ASSERT_EQUAL_UINT(5, alm_list(l, 8));
    TEST_ASSERT_EQUAL_STRING("high1", l[0].text);
    TEST_ASSERT_EQUAL_STRING("high2", l[1].text);
    TEST_ASSERT_EQUAL_STRING("med0", l[2].text);
    TEST_ASSERT_EQUAL_STRING("med1", l[3].text);
    TEST_ASSERT_EQUAL_STRING("low", l[4].text);
    TEST_ASSERT_EQUAL_UINT(2, alm_list(l, 2));
    alm_ack(ND_ALARM_GNSS_LOST, 0, 5000);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(5, c.total);
    TEST_ASSERT_EQUAL_INT(4, c.unacked);
    TEST_ASSERT_EQUAL_INT(2, c.high);
    TEST_ASSERT_EQUAL_INT(1, c.high_unacked);
    TEST_ASSERT_EQUAL_INT(2, c.medium);
    TEST_ASSERT_EQUAL_INT(1, c.low);
}

void test_page_jump_once_and_pages(void)
{
    alm_raise(ND_ALARM_AIS_SART, 970123456, H, "SART", 1000);
    TEST_ASSERT_EQUAL_INT(1, n_jump);
    TEST_ASSERT_EQUAL(ALM_PAGE_AIS, last_page);
    alm_raise(ND_ALARM_AIS_SART, 970123456, H, "SART again", 2000);   /* refresh: no second jump */
    TEST_ASSERT_EQUAL_INT(1, n_jump);
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "m", 3000);                /* medium: no jump */
    TEST_ASSERT_EQUAL_INT(1, n_jump);
    alm_raise(ND_ALARM_DR_NOT_POSSIBLE, 0, H, "DR", 4000);
    TEST_ASSERT_EQUAL(ALM_PAGE_NAV, last_page);
    alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 3, H, "Orca", 5000);       /* Orca High */
    TEST_ASSERT_EQUAL(ALM_PAGE_DASH, last_page);
    TEST_ASSERT_EQUAL_INT(3, n_jump);
}

void test_page_jump_suppressed_after_touch(void)
{
    alm_user_activity(10000);
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "s", 39999);   /* 29.999 s */
    TEST_ASSERT_EQUAL_INT(0, n_jump);
    TEST_ASSERT_TRUE(last_boost);                          /* boost not suppressed */
    alm_raise(ND_ALARM_GNSS_LOST, 0, H, "g", 40000);       /* exactly 30 s: allowed */
    TEST_ASSERT_EQUAL_INT(1, n_jump);
}

void test_page_jump_no_touch_at_time_zero(void)
{
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "s", 5);       /* never touched */
    TEST_ASSERT_EQUAL_INT(1, n_jump);
}

void test_boost_on_off_multiple(void)
{
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "a", 1000);
    alm_raise(ND_ALARM_GNSS_LOST, 0, H, "b", 1100);
    TEST_ASSERT_EQUAL_INT(1, n_boost);                     /* change callbacks only */
    alm_ack(ND_ALARM_SHALLOW_WATER, 0, 2000);
    TEST_ASSERT_TRUE(alm_backlight_boost());
    alm_ack(ND_ALARM_GNSS_LOST, 0, 2100);
    TEST_ASSERT_FALSE(alm_backlight_boost());
    TEST_ASSERT_EQUAL_INT(2, n_boost);
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "m", 3000);     /* medium never boosts */
    TEST_ASSERT_FALSE(alm_backlight_boost());
}

void test_clear_unacked_high_keeps_boost(void)
{
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "a", 1000);
    alm_clear(ND_ALARM_SHALLOW_WATER, 0, 2000);
    TEST_ASSERT_TRUE(alm_backlight_boost());
}

void test_buzzer_patterns(void)
{
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "m", 1000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_CHIMES3, last_buzz);
    alm_tick(1000 + ALM_CHIME_MS - 1);
    TEST_ASSERT_EQUAL(ALM_BUZZER_CHIMES3, alm_buzzer_pattern());
    alm_tick(1000 + ALM_CHIME_MS);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_raise(ND_ALARM_DATA_MISSING, 1, L, "l", 10000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "h", 11000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_FAST_BEEPS, alm_buzzer_pattern());
    alm_ack(ND_ALARM_SHALLOW_WATER, 0, 12000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_ack(ND_ALARM_BATT_SOC_LOW, 0, 15000);
    /* ack of the medium cancels its chime */
    alm_raise(ND_ALARM_BATT_VOLT_LOW, 0, M, "m2", 20000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_CHIMES3, alm_buzzer_pattern());
    alm_ack(ND_ALARM_BATT_VOLT_LOW, 0, 20500);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
}

void test_night_mute_only_medium_low(void)
{
    alm_set_night_mute(true, 0);
    TEST_ASSERT_TRUE(alm_night_mute());
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "m", 1000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_raise(ND_ALARM_DATA_MISSING, 1, L, "l", 1100);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "h", 1200);
    TEST_ASSERT_EQUAL(ALM_BUZZER_FAST_BEEPS, alm_buzzer_pattern());   /* High not muted */
    TEST_ASSERT_TRUE(alm_backlight_boost());
    TEST_ASSERT_EQUAL_INT(1, n_jump);                                  /* nor page jump */
    TEST_ASSERT_TRUE(last_banner.valid);                               /* nor banners */
}

void test_night_mute_toggle_during_chime(void)
{
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "m", 1000);
    TEST_ASSERT_EQUAL(ALM_BUZZER_CHIMES3, alm_buzzer_pattern());
    alm_set_night_mute(true, 1500);
    TEST_ASSERT_EQUAL(ALM_BUZZER_NONE, alm_buzzer_pattern());
    alm_set_night_mute(false, 1600);
    TEST_ASSERT_EQUAL(ALM_BUZZER_CHIMES3, alm_buzzer_pattern());
}

void test_sart_cannot_be_disabled(void)
{
    TEST_ASSERT_EQUAL(ND_ERR_STATE, alm_set_enabled(ND_ALARM_AIS_SART, false, 0));
    TEST_ASSERT_TRUE(alm_is_enabled(ND_ALARM_AIS_SART));
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_AIS_SART, 970000001, H, "SART", 1));
    TEST_ASSERT_EQUAL(ND_OK, alm_set_enabled(ND_ALARM_AIS_SART, true, 0));
}

void test_disable_clears_cleanly_and_blocks_raise(void)
{
    alm_raise(ND_ALARM_AIS_DANGER, 1, H, "a", 1000);
    alm_raise(ND_ALARM_AIS_DANGER, 2, H, "b", 1100);
    alm_raise(ND_ALARM_AIS_SART, 970000001, H, "sart", 1200);
    int ev = n_ev;
    TEST_ASSERT_EQUAL(ND_OK, alm_set_enabled(ND_ALARM_AIS_DANGER, false, 5000));
    TEST_ASSERT_EQUAL_INT(ev + 2, n_ev);
    TEST_ASSERT_EQUAL(ND_EV_ALARM_CLEARED, evs[n_ev - 1].type);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(1, c.total);
    TEST_ASSERT_TRUE(alm_backlight_boost());          /* SART remains */
    TEST_ASSERT_EQUAL(ND_ERR_STATE, alm_raise(ND_ALARM_AIS_DANGER, 3, H, "c", 6000));
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, alm_clear(ND_ALARM_AIS_DANGER, 1, 7000));
    alm_set_enabled(ND_ALARM_AIS_DANGER, true, 8000);
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_AIS_DANGER, 3, H, "c", 9000));
}

void test_default_enable_flags(void)
{
    TEST_ASSERT_TRUE(alm_is_enabled(ND_ALARM_GNSS_SUSPECT));
    TEST_ASSERT_FALSE(alm_is_enabled(ND_ALARM_DEEP_WATER));
    TEST_ASSERT_EQUAL(ND_ERR_STATE, alm_raise(ND_ALARM_DEEP_WATER, 0, M, "deep", 1));
    TEST_ASSERT_EQUAL(ALM_PRIO_HIGH, alm_default_prio(ND_ALARM_SHALLOW_WATER));
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, alm_default_prio(ND_ALARM_SERVICE_DUE));
}

void test_multiple_ais_instances(void)
{
    alm_raise(ND_ALARM_AIS_DANGER, 111111111, H, "A", 1000);
    alm_raise(ND_ALARM_AIS_DANGER, 222222222, H, "B", 2000);
    alm_raise(ND_ALARM_AIS_DANGER, 333333333, H, "C", 3000);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(3, c.total);
    alm_ack(ND_ALARM_AIS_DANGER, 222222222, 4000);
    TEST_ASSERT_TRUE(alm_backlight_boost());
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_AIS_DANGER, 222222222, &i));
    TEST_ASSERT_TRUE(i.acked);
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_AIS_DANGER, 111111111, &i));
    TEST_ASSERT_FALSE(i.acked);
    alm_clear(ND_ALARM_AIS_DANGER, 111111111, 5000);
    alm_ack(ND_ALARM_AIS_DANGER, 111111111, 5100);
    alm_ack(ND_ALARM_AIS_DANGER, 333333333, 5200);
    TEST_ASSERT_FALSE(alm_backlight_boost());
    alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(2, c.total);
    TEST_ASSERT_EQUAL_UINT32(111111111u, evs[0].u);   /* event carries the MMSI */
    /* 970... SART together with danger of other ship */
    alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 7, L, "GST 43", 6000);
    alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 8, L, "Wind", 6001);
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_N2K_DEVICE_MISSING, 7, NULL));
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_N2K_DEVICE_MISSING, 8, NULL));
}

void test_priority_changes_heading_lost(void)
{
    alm_raise(ND_ALARM_HEADING_LOST, 0, M, "Heading lost", 1000);
    TEST_ASSERT_EQUAL_INT(0, n_jump);
    alm_ack(ND_ALARM_HEADING_LOST, 0, 1500);
    alm_raise(ND_ALARM_HEADING_LOST, 0, H, "Heading lost (EP)", 2000);   /* now in EP: escalation */
    alm_info_t i;
    alm_find(ND_ALARM_HEADING_LOST, 0, &i);
    TEST_ASSERT_EQUAL(H, i.prio);
    TEST_ASSERT_FALSE(i.acked);
    TEST_ASSERT_TRUE(alm_backlight_boost());
    TEST_ASSERT_EQUAL_INT(1, n_jump);
    alm_raise(ND_ALARM_HEADING_LOST, 0, M, "Heading lost", 3000);        /* back to medium: demote */
    alm_find(ND_ALARM_HEADING_LOST, 0, &i);
    TEST_ASSERT_EQUAL(M, i.prio);
    TEST_ASSERT_FALSE(alm_backlight_boost());
}

void test_table_full(void)
{
    for (uint32_t k = 0; k < ALM_MAX_ACTIVE; k++)
        TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_N2K_DEVICE_MISSING, k, L, "d", 1000 + k));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(32, c.total);
    TEST_ASSERT_EQUAL(ND_ERR_FULL, alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 99, L, "x", 5000));
    TEST_ASSERT_EQUAL(ND_ERR_FULL, alm_raise(ND_ALARM_DATA_MISSING, 1, L, "x", 5000));
    TEST_ASSERT_EQUAL_UINT32(2, alm_dropped_count());
    /* existing instance can still be refreshed */
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 5, L, "d5", 5000));
    /* a High alarm displaces a Low one (newest Low) */
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "deep trouble", 6000));
    alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(32, c.total);
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_SHALLOW_WATER, 0, NULL));
    TEST_ASSERT_FALSE(alm_find(ND_ALARM_N2K_DEVICE_MISSING, 31, NULL));
    TEST_ASSERT_EQUAL(ND_EV_ALARM_CLEARED, evs[n_ev - 2].type);
    /* freeing a slot lets a Low in again */
    alm_ack(ND_ALARM_N2K_DEVICE_MISSING, 0, 7000);
    alm_clear(ND_ALARM_N2K_DEVICE_MISSING, 0, 7100);
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_N2K_DEVICE_MISSING, 99, L, "x", 8000));
    /* all-High table: a High is refused */
    alm_init(&cb);
    for (uint32_t k = 0; k < ALM_MAX_ACTIVE; k++) alm_raise(ND_ALARM_AIS_DANGER, k, H, "h", 1);
    TEST_ASSERT_EQUAL(ND_ERR_FULL, alm_raise(ND_ALARM_AIS_DANGER, 500, H, "h", 2));
}

void test_text_truncated_and_null(void)
{
    char big[200];
    memset(big, 'x', sizeof big - 1); big[sizeof big - 1] = 0;
    alm_raise(ND_ALARM_GNSS_SUSPECT, 0, M, big, 1);
    alm_info_t i;
    alm_find(ND_ALARM_GNSS_SUSPECT, 0, &i);
    TEST_ASSERT_EQUAL_UINT(ALM_TEXT_MAX - 1, strlen(i.text));
    alm_raise(ND_ALARM_GNSS_SUSPECT, 1, M, NULL, 1);
    alm_find(ND_ALARM_GNSS_SUSPECT, 1, &i);
    TEST_ASSERT_EQUAL_STRING("", i.text);
}

void test_ack_all(void)
{
    alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "a", 1);
    alm_raise(ND_ALARM_BATT_SOC_LOW, 0, M, "b", 2);
    alm_raise(ND_ALARM_GNSS_LOST, 0, H, "c", 3);
    alm_clear(ND_ALARM_GNSS_LOST, 0, 4);
    TEST_ASSERT_EQUAL_INT(3, alm_ack_all(5));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(2, c.total);          /* cleared one removed */
    TEST_ASSERT_EQUAL_INT(0, c.unacked);
    TEST_ASSERT_FALSE(alm_backlight_boost());
    TEST_ASSERT_EQUAL_INT(0, alm_ack_all(6));
    alm_init(&cb);
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, alm_ack_banner(7));
}

void test_double_clear_and_ack_idempotent(void)
{
    alm_raise(ND_ALARM_BATT_VOLT_HIGH, 0, M, "v", 1);
    alm_clear(ND_ALARM_BATT_VOLT_HIGH, 0, 2);
    alm_clear(ND_ALARM_BATT_VOLT_HIGH, 0, 3);
    TEST_ASSERT_EQUAL_INT(2, n_ev);             /* one RAISED, one CLEARED */
    alm_ack(ND_ALARM_BATT_VOLT_HIGH, 0, 4);
    TEST_ASSERT_EQUAL_INT(3, n_ev);
}

void test_null_callbacks(void)
{
    alm_init(NULL);
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_SHALLOW_WATER, 0, H, "a", 1));
    TEST_ASSERT_TRUE(alm_backlight_boost());
    alm_banner_t b; alm_get_banner(&b);
    TEST_ASSERT_TRUE(b.valid);
}

void test_ruuvi_and_pressure_ids(void)
{
    /* SPEC F-RUU-6: new ids come after the old ones, default on, with the table priorities */
    TEST_ASSERT_EQUAL_INT(ND_ALARM_AIS_UNRELIABLE + 1, ND_ALARM_TAG_TEMP_LOW);
    TEST_ASSERT_EQUAL_INT(ND_ALARM_PRESSURE_FALLING + 1, ND_ALARM_COUNT);
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, alm_default_prio(ND_ALARM_TAG_TEMP_LOW));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, alm_default_prio(ND_ALARM_TAG_TEMP_HIGH));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, alm_default_prio(ND_ALARM_TAG_HUMID_HIGH));
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, alm_default_prio(ND_ALARM_TAG_SILENT));
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, alm_default_prio(ND_ALARM_TAG_BATT_LOW));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, alm_default_prio(ND_ALARM_PRESSURE_FALLING));
    TEST_ASSERT_TRUE(alm_is_enabled(ND_ALARM_TAG_SILENT));
    TEST_ASSERT_TRUE(alm_is_enabled(ND_ALARM_PRESSURE_FALLING));
    TEST_ASSERT_EQUAL_STRING("tag_batt_low", alm_id_name(ND_ALARM_TAG_BATT_LOW));
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_TAG_TEMP_LOW, 3, ALM_PRIO_MEDIUM, "Fridge 7.9 C: below 8.0 C", 1000));
    TEST_ASSERT_EQUAL(ND_OK, alm_raise(ND_ALARM_TAG_TEMP_LOW, 5, ALM_PRIO_MEDIUM, "Cabin", 1000));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(2, c.total);     /* one key per tag slot */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_raise_ack_clear);
    RUN_TEST(test_clear_then_ack);
    RUN_TEST(test_unknown_clear_ack);
    RUN_TEST(test_raise_while_acked_active_keeps_ack);
    RUN_TEST(test_reraise_after_ack);
    RUN_TEST(test_raise_after_clear_unacked_reactivates);
    RUN_TEST(test_banner_highest_priority);
    RUN_TEST(test_list_sorted_and_counts);
    RUN_TEST(test_page_jump_once_and_pages);
    RUN_TEST(test_page_jump_suppressed_after_touch);
    RUN_TEST(test_page_jump_no_touch_at_time_zero);
    RUN_TEST(test_boost_on_off_multiple);
    RUN_TEST(test_clear_unacked_high_keeps_boost);
    RUN_TEST(test_buzzer_patterns);
    RUN_TEST(test_night_mute_only_medium_low);
    RUN_TEST(test_night_mute_toggle_during_chime);
    RUN_TEST(test_sart_cannot_be_disabled);
    RUN_TEST(test_disable_clears_cleanly_and_blocks_raise);
    RUN_TEST(test_default_enable_flags);
    RUN_TEST(test_multiple_ais_instances);
    RUN_TEST(test_priority_changes_heading_lost);
    RUN_TEST(test_table_full);
    RUN_TEST(test_text_truncated_and_null);
    RUN_TEST(test_ack_all);
    RUN_TEST(test_double_clear_and_ack_idempotent);
    RUN_TEST(test_null_callbacks);
    RUN_TEST(test_ruuvi_and_pressure_ids);
    return UNITY_END();
}
