# TARGET ONLY (no host_sources.cmake): Wi-Fi station client for short, duty-cycled HTTPS
# fetches over the boat's router (wave 6, W3; SPEC 17 F-WX-2). Not used in update mode.
idf_component_register(
    SRCS "src/netsta.c"
    INCLUDE_DIRS "include"
    REQUIRES common
    PRIV_REQUIRES settings esp_wifi esp_netif esp_event esp_http_client esp-tls mbedtls heap esp_timer
)
