#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Shared internal stick range: the USB and Xbox BLE transports are 16-bit.
 * Center is exactly zero; the negative minimum is intentionally symmetric. */
#define GAMEPAD_AXIS_MAX 32767

static inline int16_t gamepad_axis_to_usb(int16_t axis, bool invert_y)
{
    return invert_y ? (int16_t)-axis : axis;
}

static inline uint16_t gamepad_axis_to_ble_u16(int16_t axis)
{
    /* Map signed [-32767,32767] to HID unsigned [0,65535], center 32768. */
    const int32_t shifted = (int32_t)axis + GAMEPAD_AXIS_MAX;
    return (uint16_t)(((int64_t)shifted * UINT16_MAX + GAMEPAD_AXIS_MAX) /
                      (2 * GAMEPAD_AXIS_MAX));
}

static inline int8_t gamepad_axis_to_legacy_i8(int16_t axis)
{
    /* Only the legacy generic BLE descriptor and existing telemetry remain 8-bit. */
    return (int8_t)(((int32_t)axis * INT8_MAX) / GAMEPAD_AXIS_MAX);
}
