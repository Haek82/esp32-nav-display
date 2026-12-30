#pragma once
#include <stdio.h>
#include "esp_err.h"
extern int sim_verbose;
#define SIM_LOG(l, tag, ...) do { if (sim_verbose) { printf(l " (%s) ", tag); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define ESP_LOGE(tag, ...) do { printf("E (%s) ", tag); printf(__VA_ARGS__); printf("\n"); } while (0)
#define ESP_LOGW(tag, ...) SIM_LOG("W", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) SIM_LOG("I", tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) do { (void)(tag); } while (0)
