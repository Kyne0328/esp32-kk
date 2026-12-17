#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../firmware/main/xinput_report.h"
#include "../firmware/main/gamepad_axis.h"

static void test_neutral(void)
{
    gamepad_state_t s = {0};
    uint8_t report[XINPUT_WIRE_REPORT_LEN];
    xinput_encode_report(&s, report);
    assert(report[0] == 0 && report[1] == XINPUT_WIRE_REPORT_LEN);
    for (unsigned i = 2; i < sizeof(report); i++) assert(report[i] == 0);
}

static void test_axes_buttons_triggers(void)
{
    gamepad_state_t s = {
        .lx = 32767, .ly = -32767, .rx = -300, .ry = 400,
        .buttons = (1u << 3) | (1u << 5), /* A + B */
        .dpad = GAMEPAD_DPAD_UP | GAMEPAD_DPAD_RIGHT,
        .lt = 128, .rt = 64,
    };
    uint8_t r[XINPUT_WIRE_REPORT_LEN];
    xinput_encode_report(&s, r);
    assert(r[2] == 0x09 && r[3] == 0x30);
    assert(r[4] == 128 && r[5] == 64);
    assert(r[6] == 0xff && r[7] == 0x7f);
    assert(r[8] == 0xff && r[9] == 0x7f);
    assert(r[10] == 0xd4 && r[11] == 0xfe);
    assert(r[12] == 0x70 && r[13] == 0xfe);
    for (unsigned i = 14; i < sizeof(r); i++) assert(r[i] == 0);

    s.dpad = GAMEPAD_DPAD_UP | GAMEPAD_DPAD_DOWN |
             GAMEPAD_DPAD_LEFT | GAMEPAD_DPAD_RIGHT;
    xinput_encode_report(&s, r);
    assert((r[2] & 0x0f) == 0);
}

static void test_axis_transport_scaling(void)
{
    assert(gamepad_axis_to_ble_u16(-32767) == 0);
    assert(gamepad_axis_to_ble_u16(0) == 32768);
    assert(gamepad_axis_to_ble_u16(32767) == UINT16_MAX);
    assert(gamepad_axis_to_legacy_i8(-32767) == -127);
    assert(gamepad_axis_to_legacy_i8(0) == 0);
    assert(gamepad_axis_to_legacy_i8(32767) == 127);
    assert(gamepad_axis_to_usb(-32767, true) == 32767);
}

static void test_button_layout(void)
{
    const uint8_t byte2[12] = {0, 0, 0x80, 0, 0x40, 0, 0, 0, 0, 0, 0x20, 0x10};
    const uint8_t byte3[12] = {0, 0, 0, 0x10, 0, 0x20, 0x40, 0x80, 1, 2, 0, 0};
    for (int i = 0; i < 12; ++i) {
        gamepad_state_t s = {.buttons = (uint16_t)(1u << i)};
        uint8_t r[XINPUT_WIRE_REPORT_LEN];
        xinput_encode_report(&s, r);
        assert(r[2] == byte2[i]);
        assert(r[3] == byte3[i]);
    }
}

int main(void)
{
    test_neutral();
    test_axes_buttons_triggers();
    test_axis_transport_scaling();
    test_button_layout();
    puts("XInput report codec tests passed");
    return 0;
}
