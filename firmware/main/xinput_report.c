#include "xinput_report.h"

#include <string.h>
#include "gamepad_axis.h"

static int16_t axis_to_xbox(int16_t v, bool invert)
{
    return gamepad_axis_to_usb(v, invert);
}

static void put_le16(uint8_t *dst, int16_t v)
{
    dst[0] = (uint8_t)((uint16_t)v & 0xFF);
    dst[1] = (uint8_t)(((uint16_t)v >> 8) & 0xFF);
}

void xinput_encode_report(const gamepad_state_t *state,
                          uint8_t r[XINPUT_WIRE_REPORT_LEN])
{
    memset(r, 0, XINPUT_WIRE_REPORT_LEN);
    r[0] = 0x00;
    r[1] = XINPUT_WIRE_REPORT_LEN;

    /*
     * Byte 2: D-pad (bits 0..3 = up, down, left, right), Start, Back, L3, R3.
     * Opposite D-pad directions cancel, so a pad never reports left+right at once - the
     * same rule the BLE hat switch uses.
     */
    uint8_t b2 = 0;
    const bool up = (state->dpad & GAMEPAD_DPAD_UP) && !(state->dpad & GAMEPAD_DPAD_DOWN);
    const bool down = (state->dpad & GAMEPAD_DPAD_DOWN) && !(state->dpad & GAMEPAD_DPAD_UP);
    const bool left = (state->dpad & GAMEPAD_DPAD_LEFT) && !(state->dpad & GAMEPAD_DPAD_RIGHT);
    const bool right = (state->dpad & GAMEPAD_DPAD_RIGHT) && !(state->dpad & GAMEPAD_DPAD_LEFT);
    if (up) {
        b2 |= 0x01;
    }
    if (down) {
        b2 |= 0x02;
    }
    if (left) {
        b2 |= 0x04;
    }
    if (right) {
        b2 |= 0x08;
    }

    /*
     * Button mapping. Kept identical in meaning to the BLE Xbox profile's s_xbox_ctrl table
     * so that switching transport does not change what a key does:
     *   1 left mouse  -> RT (analog)      7  E     -> X
     *   2 right mouse -> LT (analog)      8  Q     -> Y
     *   3 middle      -> R3               9  R     -> LB
     *   4 Space       -> A                10 F     -> RB
     *   5 LShift      -> L3               11 Tab   -> Back (View)
     *   6 LCtrl       -> B                12 Esc   -> Start (Menu)
     */
    const uint16_t btn = state->buttons;
    if (btn & (1u << 4)) {  /* 5: LShift  */
        b2 |= 0x40;         /* L3 */
    }
    if (btn & (1u << 2)) {  /* 3: middle mouse */
        b2 |= 0x80;         /* R3 */
    }
    if (btn & (1u << 11)) { /* 12: Esc */
        b2 |= 0x10;         /* Start */
    }
    if (btn & (1u << 10)) { /* 11: Tab */
        b2 |= 0x20;         /* Back */
    }
    r[2] = b2;

    uint8_t b3 = 0;
    if (btn & (1u << 8)) {  /* 9: R  */
        b3 |= 0x01;         /* LB */
    }
    if (btn & (1u << 9)) {  /* 10: F */
        b3 |= 0x02;         /* RB */
    }
    if (btn & (1u << 3)) {  /* 4: Space */
        b3 |= 0x10;         /* A */
    }
    if (btn & (1u << 5)) {  /* 6: LCtrl */
        b3 |= 0x20;         /* B */
    }
    if (btn & (1u << 6)) {  /* 7: E */
        b3 |= 0x40;         /* X */
    }
    if (btn & (1u << 7)) {  /* 8: Q */
        b3 |= 0x80;         /* Y */
    }
    r[3] = b3;

    /* Triggers are ANALOG, 0..255. A mouse click drives one to full deflection, which shows
     * up as an axis and not as a lit button in joy.cpl - worth knowing when testing. */
    r[4] = state->lt; /* analog LT; button 2 binding drives its target */
    r[5] = state->rt; /* analog RT; button 1 binding drives its target */

    put_le16(&r[6], axis_to_xbox(state->lx, false));
    put_le16(&r[8], axis_to_xbox(state->ly, true));
    put_le16(&r[10], axis_to_xbox(state->rx, false));
    put_le16(&r[12], axis_to_xbox(state->ry, true));

    /* Bytes 14..19 stay zero, as on the real pad. */

}
