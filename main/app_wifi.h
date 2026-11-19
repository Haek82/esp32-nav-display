/* Wi-Fi station client glue (wave 6, W3). See app_wifi.c and components/netsta. */
#pragma once

/** Normal mode only (never in update mode): creates the netsta lock and, in CONFIG_ND_WIFI_TEST builds, the console. */
void app_wifi_start(void);
