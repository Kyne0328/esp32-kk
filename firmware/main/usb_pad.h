/*
 * USB gamepad: presents the owner's captured GameSir Cyclone 2 wired XInput identity.
 *
 * Default physical identity:
 *   VID:PID      3537:1053
 *   bcdDevice    0x0352
 *   product      "Xbox 360 Controller for Windows"
 *   interface 0  FF/5D/01 XUSB (xusb22)
 *   interface 1  HID 1.10 with the Cyclone auxiliary/vendor report descriptor
 *
 * Windows enumerates the parent as a composite USB device, binds xusb22 to interface 0,
 * and exposes the usual XInput child while interface 1 remains available to HID software.
 * The descriptor bytes and endpoint intervals are checked against the captured controller
 * by scripts/check_xinput_descriptor.py.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "gamepad_state.h"
#include "input_state.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Installs the USB device stack and registers the XInput class driver. Call once. */
esp_err_t usb_pad_start(void);

/* Whether the host has configured us and the IN endpoint is usable. */
bool usb_pad_is_ready(void);

/*
 * Converts the mapper's state into a 20-byte XInput report and queues it on EP 0x82.
 * Returns true when the report was accepted (or was identical to the last one, which is
 * deliberately not resent). Mirrors ble_gamepad_send()'s contract.
 */
bool usb_pad_send(const gamepad_state_t *state);

/*
 * Last rumble values received from the host, 0..255. The host writing rumble is the
 * decisive proof that the XInput driver bound rather than a generic one - the same test
 * that settled the BLE profile (AGENTS.md 4.32).
 */
void usb_pad_get_rumble(uint8_t *left, uint8_t *right);

#if CONFIG_APP_USB_PASSTHROUGH

/*
 * PASSTHROUGH MODE. The chip carries two USB identities and only one can be on the bus at a
 * time, so switching means disconnecting and re-enumerating as the other one:
 *
 *   gamepad      VID 0x3537 PID 0x1053   Cyclone 2 composite XUSB + auxiliary HID
 *   passthrough  VID 0x303A PID 0x4004   plain HID keyboard + mouse
 *
 * The Cyclone identity is already composite. Passthrough remains a separate identity because
 * it intentionally exposes the physical keyboard/mouse directly instead of the Cyclone's
 * auxiliary HID protocol; switching still disconnects XInput while passthrough is active.
 */

/* Asks for a mode. Safe from any task: it only records the request. */
void usb_pad_request_mode(bool passthrough);

/*
 * Applies a pending request and returns the mode now in force. MUST be called from the same
 * task that calls the send functions below - that is what keeps re-enumeration and report
 * submission in one task, so neither needs a lock. Call once per tick.
 */
bool usb_pad_service_mode(void);

/*
 * Passthrough mode: turns raw input state into HID keyboard and mouse reports. Only one report
 * fits in flight per tick, so keyboard and mouse take turns and unsent mouse motion is carried
 * over rather than dropped.
 */
bool usb_pad_send_passthrough(const hid_input_state_t *state);

#endif /* CONFIG_APP_USB_PASSTHROUGH */

#ifdef __cplusplus
}
#endif
