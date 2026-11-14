#include "brd.h"

#include "driver/gpio.h"

esp_err_t brd_buzzer_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BRD_PIN_BUZZER,
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t e = gpio_config(&cfg);
    if (e == ESP_OK) {
        e = gpio_set_level(BRD_PIN_BUZZER, 0);
    }
    return e;
}

void brd_buzzer_set(bool on)
{
    gpio_set_level(BRD_PIN_BUZZER, on ? 1 : 0);
}
