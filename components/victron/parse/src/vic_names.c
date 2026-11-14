/**
 * @file vic_names.c
 * @brief Name tables for Victron device states, charger errors, off reasons.
 *
 * Numeric values from keshavdv/victron-ble victron_ble/devices/base.py
 * (OperationMode, ChargerError, OffReason), which cite VE.Direct docs.
 */
#include "vic_parse.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t code;
    const char *name;
} code_name_t;

static const code_name_t STATES[] = {
    {0, "Off"}, {1, "Low power"}, {2, "Fault"}, {3, "Bulk"}, {4, "Absorption"},
    {5, "Float"}, {6, "Storage"}, {7, "Equalize"}, {9, "Inverting"},
    {11, "Power supply"}, {245, "Starting up"}, {246, "Repeated absorption"},
    {247, "Recondition"}, {248, "Battery safe"}, {249, "Active"},
    {252, "External control"},
};

static const code_name_t ERRORS[] = {
    {0, "No error"},
    {1, "Battery temperature too high"},
    {2, "Battery voltage too high"},
    {3, "Remote temperature sensor failure"},
    {4, "Remote temperature sensor failure"},
    {5, "Remote temperature sensor failure"},
    {6, "Remote battery sense lost"},
    {7, "Remote battery sense lost"},
    {8, "Remote battery sense lost"},
    {11, "High ripple"},
    {14, "Battery temperature too low"},
    {17, "Charger temperature too high"},
    {18, "Charger over-current"},
    {20, "Bulk time limit exceeded"},
    {21, "Current sensor issue"},
    {22, "Internal temperature sensor failure"},
    {23, "Internal temperature sensor failure"},
    {24, "Fan failure"},
    {26, "Terminals overheated"},
    {27, "Short circuit"},
    {28, "Converter issue"},
    {29, "Over-charge protection"},
    {33, "Input voltage too high"},
    {34, "Input over-current"},
    {35, "Input over-power"},
    {38, "Input shutdown (voltage)"},
    {39, "Input shutdown (current)"},
    {40, "Input shutdown (failure)"},
    {65, "Communication lost"},
    {66, "Synchronisation issue"},
    {67, "BMS connection lost"},
    {114, "CPU temperature too high"},
    {116, "Calibration data lost"},
    {117, "Incompatible firmware"},
    {119, "Settings data invalid"},
    {121, "Tester fail"},
    {200, "Internal DC voltage error"},
    {201, "Internal DC voltage error"},
    {202, "Self-test failed"},
    {203, "Internal supply voltage error"},
    {205, "Internal supply voltage error"},
    {212, "Internal supply voltage error"},
    {215, "Internal supply voltage error"},
};

static const char *lookup(const code_name_t *t, size_t n, uint8_t code)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].code == code) {
            return t[i].name;
        }
    }
    return NULL;
}

bool vic_state_is_charging(uint8_t state)
{
    switch (state) {
    case VIC_STATE_BULK:
    case VIC_STATE_ABSORPTION:
    case VIC_STATE_FLOAT:
    case VIC_STATE_STORAGE:
    case VIC_STATE_EQUALIZE:
    case VIC_STATE_REPEATED_ABSORPTION:
    case VIC_STATE_RECONDITION:
        return true;
    default:
        return false;
    }
}

const char *vic_state_name(uint8_t state)
{
    const char *n = lookup(STATES, sizeof STATES / sizeof STATES[0], state);
    return n ? n : "Unknown";
}

const char *vic_charger_error_name(uint8_t code)
{
    const char *n = lookup(ERRORS, sizeof ERRORS / sizeof ERRORS[0], code);
    return n ? n : "Unknown error";
}

static const struct {
    uint32_t bit;
    const char *name;
} OFF_BITS[] = {
    {VIC_OFF_NO_INPUT_POWER, "No input power"},
    {VIC_OFF_SWITCH, "Switched off (power switch)"},
    {VIC_OFF_DEVICE_MODE, "Switched off (device mode register)"},
    {VIC_OFF_REMOTE_INPUT, "Remote input"},
    {VIC_OFF_PROTECTION, "Protection active"},
    {VIC_OFF_PAYGO, "Pay-as-you-go out of credit"},
    {VIC_OFF_BMS, "BMS"},
    {VIC_OFF_ENGINE_SHUTDOWN, "Engine shutdown detection"},
    {VIC_OFF_ANALYSING_INPUT, "Analysing input voltage"},
};

const char *vic_off_reason_bit_name(uint32_t bit)
{
    for (size_t i = 0; i < sizeof OFF_BITS / sizeof OFF_BITS[0]; i++) {
        if (OFF_BITS[i].bit == bit) {
            return OFF_BITS[i].name;
        }
    }
    return NULL;
}

void vic_off_reason_describe(uint32_t mask, char *buf, size_t size)
{
    size_t used = 0;
    if (!buf || size == 0) {
        return;
    }
    buf[0] = '\0';
    if (mask == 0) {
        snprintf(buf, size, "None");
        return;
    }
    for (unsigned b = 0; b < 32; b++) {
        uint32_t bit = 1u << b;
        const char *n;
        int w;
        if (!(mask & bit)) {
            continue;
        }
        n = vic_off_reason_bit_name(bit);
        if (n) {
            w = snprintf(buf + used, size - used, "%s%s", used ? ", " : "", n);
        } else {
            w = snprintf(buf + used, size - used, "%s0x%X", used ? ", " : "", (unsigned)bit);
        }
        if (w < 0 || (size_t)w >= size - used) {
            return; /* truncated, still NUL-terminated by snprintf */
        }
        used += (size_t)w;
    }
}
