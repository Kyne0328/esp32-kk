#pragma once

#include <stdint.h>
#include "gamepad_state.h"

#define XINPUT_WIRE_REPORT_LEN 20

/* Pure encoder: hardware-independent and covered by native golden-vector tests. */
void xinput_encode_report(const gamepad_state_t *state,
                          uint8_t report[XINPUT_WIRE_REPORT_LEN]);
