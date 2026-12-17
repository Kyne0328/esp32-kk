#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_CONFIG_PROTOCOL_VERSION 2

typedef struct {
    int8_t lx;
    int8_t ly;
    int8_t rx;
    int8_t ry;
    int16_t raw_dx;
    int16_t raw_dy;
    int16_t ema_x;
    int16_t ema_y;
    uint8_t ads_percent;
    bool saturated;
    bool passthrough;
} ble_config_telemetry_t;

/* Register the custom GATT service and start its advertising/telemetry task. Must be called
 * after ble_stack_init() and before ble_stack_start(). */
esp_err_t ble_config_start(void);

/* Called by the mapper. It is intentionally a cheap snapshot copy; BLE notifications are sent
 * from the config task at a much lower rate than the 1 kHz mapper. */
void ble_config_set_telemetry(const ble_config_telemetry_t *telemetry);

bool ble_config_is_connected(void);

#ifdef __cplusplus
}
#endif
