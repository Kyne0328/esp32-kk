/* USB gamepad: GameSir Cyclone 2 wired XInput identity with its auxiliary HID interface. */

#include "usb_pad.h"
#include "xinput_report.h"
#include "gamepad_axis.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "tinyusb.h"
#include "device/usbd.h"
#include "device/usbd_pvt.h"

static const char *TAG = "usb_pad";

/* ------------------------------------------------------------------ descriptors */

/*
 * Default USB identity: GameSir Cyclone 2 wired XInput mode, captured from the
 * owner's 3537:1053 / bcdDevice 0x0352 controller. The device is a composite:
 *
 *   interface 0  FF/5D/01 XUSB, EP 0x82 IN (1 ms), EP 0x02 OUT (8 ms)
 *   interface 1  HID 1.10, EP 0x84 IN (1 ms), EP 0x04 OUT (5 ms)
 *
 * The configuration descriptor below is the captured 80-byte layout. The 214-byte
 * HID report descriptor is the public GameSir descriptor independently documented
 * for Cyclone 2 3537:1053; it exposes keyboard/consumer/mouse collections plus the
 * vendor 0xFFF0 channel with report IDs 0x0F, 0x10 and 0x12.
 */
#define XINPUT_EP_IN       0x82
#define XINPUT_EP_OUT      0x02
#define XINPUT_EP_SIZE     32
#define XINPUT_IN_REPORT_LEN XINPUT_WIRE_REPORT_LEN

#define CYCLONE_HID_EP_IN       0x84
#define CYCLONE_HID_EP_OUT      0x04
#define CYCLONE_HID_EP_SIZE     64
#define CYCLONE_HID_REPORT_SIZE 64
#define CYCLONE_HID_PAYLOAD_LEN 63
#define CYCLONE_REPORT_RESPONSE 0x10
#define CYCLONE_REPORT_STATE    0x12
#define CYCLONE_REPORT_COMMAND  0x0F
#define CYCLONE_STREAM_TIMEOUT_US 2000000LL

#if CFG_TUD_HID_EP_BUFSIZE < CYCLONE_HID_REPORT_SIZE
#error "Cyclone 2 auxiliary HID requires a 64-byte TinyUSB HID endpoint buffer"
#endif

static const tusb_desc_device_t s_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = 0x40,
    .idVendor = 0x3537,
    .idProduct = 0x1053,
    .bcdDevice = 0x0352,
    .iManufacturer = 0x00,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

#define XINPUT_CONFIG_TOTAL_LEN 80

static const uint8_t s_config_desc[] = {
    /* Configuration: 80 B, 2 interfaces, bus-powered, 500 mA. */
    0x09, TUSB_DESC_CONFIGURATION, 0x50, 0x00,
    0x02, 0x01, 0x00, 0x80, 0xFA,

    /* Interface 0: XUSB. */
    0x09, TUSB_DESC_INTERFACE,
    0x00, 0x00, 0x02, 0xFF, 0x5D, 0x01, 0x00,

    /* Cyclone 2 vendor descriptor 0x21, captured byte-for-byte. */
    0x10, 0x21, 0x10, 0x01, 0x01, 0x24, 0x82, 0x14,
    0x03, 0x00, 0x03, 0x13, 0x02, 0x00, 0x03, 0x00,

    /* XInput IN/OUT. */
    0x07, TUSB_DESC_ENDPOINT, XINPUT_EP_IN, TUSB_XFER_INTERRUPT,
    0x20, 0x00, CONFIG_APP_XINPUT_EP_INTERVAL_MS,
    0x07, TUSB_DESC_ENDPOINT, XINPUT_EP_OUT, TUSB_XFER_INTERRUPT,
    0x20, 0x00, 0x08,

    /* Interface 1: auxiliary HID. */
    0x09, TUSB_DESC_INTERFACE,
    0x01, 0x00, 0x02, TUSB_CLASS_HID, 0x00, 0x00, 0x00,

    /* HID 1.10, one 214-byte report descriptor. */
    0x09, HID_DESC_TYPE_HID,
    0x10, 0x01, 0x00, 0x01, HID_DESC_TYPE_REPORT, 0xD6, 0x00,

    /* Auxiliary HID IN/OUT. */
    0x07, TUSB_DESC_ENDPOINT, CYCLONE_HID_EP_IN, TUSB_XFER_INTERRUPT,
    0x40, 0x00, 0x01,
    0x07, TUSB_DESC_ENDPOINT, CYCLONE_HID_EP_OUT, TUSB_XFER_INTERRUPT,
    0x40, 0x00, 0x05,
};

static const uint8_t s_cyclone_hid_report_desc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x03, 0x05, 0x07, 0x19, 0xE0,
    0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01, 0x05, 0x07, 0x19, 0x00, 0x2A, 0xFF,
    0x00, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x0A, 0x81, 0x00,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03,
    0x91, 0x02, 0x95, 0x05, 0x91, 0x01, 0xC0, 0x06, 0x0C, 0x00, 0x09, 0x01,
    0xA1, 0x01, 0x85, 0x02, 0x19, 0x00, 0x2B, 0xFF, 0xFF, 0x00, 0x00, 0x15,
    0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x10, 0x95, 0x02, 0x81, 0x00,
    0xC0, 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x09, 0x09, 0x01, 0xA1,
    0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95,
    0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01, 0x05,
    0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75,
    0x10, 0x95, 0x02, 0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75,
    0x08, 0x95, 0x01, 0x81, 0x06, 0x95, 0x01, 0x81, 0x03, 0xC0, 0xC0, 0x06,
    0xF0, 0xFF, 0x09, 0x40, 0xA1, 0x01, 0x06, 0x00, 0xFF, 0x09, 0x00, 0x85,
    0x10, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x35, 0x00, 0x46, 0xFF, 0x00, 0x75,
    0x08, 0x95, 0x3F, 0x81, 0x02, 0x85, 0x12, 0x09, 0x21, 0x95, 0x3F, 0x81,
    0x02, 0x85, 0x0F, 0x09, 0x22, 0x95, 0x3F, 0x91, 0x02, 0xC0,
};

_Static_assert(sizeof(s_config_desc) == XINPUT_CONFIG_TOTAL_LEN,
               "Cyclone configuration descriptor must stay 80 bytes");
_Static_assert(sizeof(s_cyclone_hid_report_desc) == 214,
               "Cyclone HID report descriptor must stay 214 bytes");

/*
 * String index 1 intentionally exists only as an array placeholder: the captured
 * device descriptor has iManufacturer = 0, iProduct = 2 and iSerialNumber = 3.
 */
static const char *s_strings[] = {
    (const char[]){0x09, 0x04},
    "",
    "Xbox 360 Controller for Windows",
    "00006F64096B22E7",
};

/* --------------------------------------------------------------- report state */

/* s_report is the DMA/USB transfer buffer. s_last_report tracks only a report that TinyUSB
 * actually accepted for transmission; keeping them separate prevents a failed queue attempt
 * from being mistaken for a successfully delivered state on the next mapper tick. */
static uint8_t s_report[XINPUT_IN_REPORT_LEN];
static uint8_t s_last_report[XINPUT_IN_REPORT_LEN];
static bool s_last_report_valid; /* A newly enumerated host needs the first report, even if unchanged. */
static uint8_t s_out_buf[XINPUT_EP_SIZE];
static bool s_mounted;
static uint8_t s_rumble_left;
static uint8_t s_rumble_right;
static uint8_t s_led_pattern;

static int64_t s_cyclone_stream_until_us;
static uint8_t s_cyclone_response[CYCLONE_HID_PAYLOAD_LEN];
static bool s_cyclone_response_pending;
static uint8_t s_cyclone_profile_id = 1;
#if CONFIG_APP_USB_PASSTHROUGH
static bool s_descriptor_passthrough;
#endif

/* --------------------------------------------------- XInput class driver (TinyUSB) */

static void xinput_init(void)
{
    s_last_report_valid = false;
    memset(s_report, 0, sizeof(s_report));
    s_report[0] = 0x00;                   /* message type: control surface data */
    s_report[1] = XINPUT_IN_REPORT_LEN;   /* length, 0x14 */
    s_cyclone_stream_until_us = 0;
    s_cyclone_response_pending = false;
    s_cyclone_profile_id = 1;
}

static bool xinput_deinit(void)
{
    return true;
}

static void xinput_reset(uint8_t rhport)
{
    (void)rhport;
    s_mounted = false;
    s_last_report_valid = false;
    s_rumble_left = 0;
    s_rumble_right = 0;
    s_led_pattern = 0;
    s_cyclone_stream_until_us = 0;
    s_cyclone_response_pending = false;
}

static uint16_t xinput_open(uint8_t rhport, tusb_desc_interface_t const *desc_intf,
                            uint16_t max_len)
{
    /* Claim only our own interface signature, so this driver cannot swallow someone else's. */
    if (desc_intf->bInterfaceClass != 0xFF || desc_intf->bInterfaceSubClass != 0x5D ||
        desc_intf->bInterfaceProtocol != 0x01) {
        return 0;
    }

    /*
     * Consume: interface (9) + Cyclone vendor 0x21 (16) + two endpoints (7 each). The vendor
     * descriptor sits between the interface and the endpoints, so it has to be skipped
     * explicitly - tu_desc_next() walks by bLength, which handles it.
     */
    uint16_t drv_len = sizeof(tusb_desc_interface_t) + 16 +
                       2 * sizeof(tusb_desc_endpoint_t);
    TU_VERIFY(max_len >= drv_len, 0);

    uint8_t const *p = (uint8_t const *)desc_intf;
    p = tu_desc_next(p);   /* past the interface descriptor */
    p = tu_desc_next(p);   /* past the vendor 0x21 descriptor */

    for (int i = 0; i < 2; i++) {
        tusb_desc_endpoint_t const *ep = (tusb_desc_endpoint_t const *)p;
        TU_ASSERT(ep->bDescriptorType == TUSB_DESC_ENDPOINT, 0);
        TU_ASSERT(usbd_edpt_open(rhport, ep), 0);
        p = tu_desc_next(p);
    }

    /* A bus reset or re-enumeration invalidates reports cached for the previous host session. */
    s_last_report_valid = false;
    s_mounted = true;

    /* Arm the OUT endpoint so the host can send rumble and LED packets immediately. */
    usbd_edpt_xfer(rhport, XINPUT_EP_OUT, s_out_buf, sizeof(s_out_buf), false);

    ESP_LOGI(TAG, "XInput interface open: IN 0x%02x, OUT 0x%02x", XINPUT_EP_IN,
             XINPUT_EP_OUT);
    return drv_len;
}

static bool xinput_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                   tusb_control_request_t const *request)
{
    (void)rhport;
    (void)request;

    /*
     * The 360 pad answers a vendor control IN request (bRequest 0x01, wValue 0x0100) with a
     * 20-byte blob; the Linux driver calls it "the magic message" and only third-party pads
     * need it. Windows has never been observed to require it, and answering with zeros is
     * indistinguishable from a pad that has nothing to say - so we accept the setup stage
     * and let the stack complete a zero-length reply rather than stalling, which some hosts
     * treat as an error worth retrying.
     */
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    return false; /* not handled -> the stack stalls it, which is what a real pad does for
                   * requests it does not implement */
}

static bool xinput_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result,
                           uint32_t xferred_bytes)
{
    if (ep_addr != XINPUT_EP_OUT || result != XFER_RESULT_SUCCESS) {
        return true;
    }

    /*
     * Host -> device packets share the type/length framing of the input report:
     *   0x00 0x08 ... : rumble, index 3 = left (big) motor, index 4 = right (small) motor
     *   0x01 0x03 x   : LED animation id in index 2
     */
    if (xferred_bytes >= 5 && s_out_buf[0] == 0x00 && s_out_buf[1] == 0x08) {
        if (s_rumble_left != s_out_buf[3] || s_rumble_right != s_out_buf[4]) {
            s_rumble_left = s_out_buf[3];
            s_rumble_right = s_out_buf[4];
            ESP_LOGI(TAG, "rumble from host: left=%u right=%u", s_rumble_left,
                     s_rumble_right);
        }
    } else if (xferred_bytes >= 3 && s_out_buf[0] == 0x01 && s_out_buf[1] == 0x03) {
        s_led_pattern = s_out_buf[2];
        ESP_LOGI(TAG, "LED pattern from host: %u", s_led_pattern);
    }

    /* Re-arm; the host keeps this endpoint polled. */
    usbd_edpt_xfer(rhport, XINPUT_EP_OUT, s_out_buf, sizeof(s_out_buf), false);
    return true;
}

static const usbd_class_driver_t s_xinput_driver = {
#if CFG_TUSB_DEBUG >= 2
    .name = "XINPUT",
#endif
    .init = xinput_init,
    .deinit = xinput_deinit,
    .reset = xinput_reset,
    .open = xinput_open,
    .control_xfer_cb = xinput_control_xfer_cb,
    .xfer_cb = xinput_xfer_cb,
    .sof = NULL,
};


static uint8_t cyclone_axis_u8(int16_t value, bool invert)
{
    int32_t v = invert ? -(int32_t)value : (int32_t)value;
    if (v > GAMEPAD_AXIS_MAX) v = GAMEPAD_AXIS_MAX;
    if (v < -GAMEPAD_AXIS_MAX) v = -GAMEPAD_AXIS_MAX;
    return (uint8_t)(((int64_t)(v + GAMEPAD_AXIS_MAX) * 255 + GAMEPAD_AXIS_MAX) /
                     (2 * GAMEPAD_AXIS_MAX));
}

static uint8_t cyclone_hat(uint8_t dpad)
{
    const bool up = (dpad & GAMEPAD_DPAD_UP) != 0;
    const bool right = (dpad & GAMEPAD_DPAD_RIGHT) != 0;
    const bool down = (dpad & GAMEPAD_DPAD_DOWN) != 0;
    const bool left = (dpad & GAMEPAD_DPAD_LEFT) != 0;

    if (up && !down && right && !left) return 1;
    if (!up && down && right && !left) return 3;
    if (!up && down && !right && left) return 5;
    if (up && !down && !right && left) return 7;
    if (up && !down && !right && !left) return 0;
    if (!up && !down && right && !left) return 2;
    if (!up && down && !right && !left) return 4;
    if (!up && !down && !right && left) return 6;
    return 8; /* neutral / contradictory */
}

static void cyclone_buttons(const gamepad_state_t *state, uint8_t out[3])
{
    const uint16_t btn = state->buttons;
    out[0] = cyclone_hat(state->dpad);

    if (btn & (1u << 6)) out[0] |= 0x10; /* X */
    if (btn & (1u << 3)) out[0] |= 0x20; /* A */
    if (btn & (1u << 5)) out[0] |= 0x40; /* B */
    if (btn & (1u << 7)) out[0] |= 0x80; /* Y */

    out[1] = 0;
    if (btn & (1u << 8)) out[1] |= 0x01; /* LB */
    if (btn & (1u << 9)) out[1] |= 0x02; /* RB */
    if (state->lt) out[1] |= 0x04;
    if (state->rt) out[1] |= 0x08;
    if (btn & (1u << 10)) out[1] |= 0x10; /* View */
    if (btn & (1u << 11)) out[1] |= 0x20; /* Menu */
    if (btn & (1u << 4)) out[1] |= 0x40; /* LS */
    if (btn & (1u << 2)) out[1] |= 0x80; /* RS */

    out[2] = 0; /* Home/Share/L4/R4/M are not produced by the mapper. */
}

static void cyclone_queue_response(const uint8_t *data, size_t len)
{
    memset(s_cyclone_response, 0, sizeof(s_cyclone_response));
    if (len > sizeof(s_cyclone_response)) len = sizeof(s_cyclone_response);
    if (data && len) memcpy(s_cyclone_response, data, len);
    s_cyclone_response_pending = true;
}

static void cyclone_handle_command(const uint8_t *payload, size_t len)
{
    if (!payload || len == 0) return;

    switch (payload[0]) {
    case 0xF2: /* heartbeat: enables report 0x12 for ~2 s on the captured wired unit */
        s_cyclone_stream_until_us = esp_timer_get_time() + CYCLONE_STREAM_TIMEOUT_US;
        break;

    case 0x20: /* documented GameSir rumble command: 20 66 55 LL RR */
        if (len >= 5 && payload[1] == 0x66 && payload[2] == 0x55) {
            s_rumble_left = payload[3];
            s_rumble_right = payload[4];
        }
        break;

    case 0x07: { /* Set Profile -> 0x10/0x06 ACK */
        if (len >= 2 && payload[1] >= 1 && payload[1] <= 4) {
            s_cyclone_profile_id = payload[1];
        }
        const uint8_t ack[] = {0x06};
        cyclone_queue_response(ack, sizeof(ack));
        break;
    }

    case 0x0B: { /* Get Profile -> 0x10/0x0C <profile> */
        const uint8_t reply[] = {0x0C, s_cyclone_profile_id};
        cyclone_queue_response(reply, sizeof(reply));
        break;
    }

    case 0x03: { /* Write Register -> documented generic ACK. */
        const uint8_t ack[] = {0x06};
        cyclone_queue_response(ack, sizeof(ack));
        break;
    }

    default:
        /* Register contents and firmware-specific commands are intentionally not invented. */
        break;
    }
}

static void cyclone_build_state_report(const gamepad_state_t *state,
                                       uint8_t payload[CYCLONE_HID_PAYLOAD_LEN])
{
    memset(payload, 0, CYCLONE_HID_PAYLOAD_LEN);

    payload[0] = cyclone_axis_u8(state->lx, false);
    payload[1] = cyclone_axis_u8(state->ly, true);
    payload[2] = cyclone_axis_u8(state->rx, false);
    payload[3] = cyclone_axis_u8(state->ry, true);
    cyclone_buttons(state, &payload[4]);
    payload[7] = state->lt;
    payload[8] = state->rt;

    /* Public Cyclone research identifies this as a 16-bit timestamp in 5.33 us units. */
    const uint16_t sensor_tick =
        (uint16_t)(((uint64_t)esp_timer_get_time() * 3u) / 16u);
    payload[9] = (uint8_t)(sensor_tick & 0xFF);
    payload[10] = (uint8_t)(sensor_tick >> 8);

    /*
     * Bytes 12..23 are IMU values on the real controller. The bridge has no IMU,
     * so they remain neutral rather than fabricating sensor noise.
     *
     * Bytes 53..61 are the raw/unconfigured controls. The bridge has no second
     * remap/deadzone layer, therefore its raw values are the same controls.
     */
    payload[53] = payload[0];
    payload[54] = payload[1];
    payload[55] = payload[2];
    payload[56] = payload[3];
    payload[57] = payload[4];
    payload[58] = payload[5];
    payload[59] = payload[6];
    payload[60] = state->lt;
    payload[61] = state->rt;
}

static void cyclone_hid_service(const gamepad_state_t *state)
{
#if CONFIG_APP_USB_PASSTHROUGH
    if (s_descriptor_passthrough) return;
#endif
    if (!tud_mounted() || !tud_hid_n_ready(0)) return;

    if (s_cyclone_response_pending) {
        if (tud_hid_n_report(0, CYCLONE_REPORT_RESPONSE,
                             s_cyclone_response, sizeof(s_cyclone_response))) {
            s_cyclone_response_pending = false;
        }
        return;
    }

    if (esp_timer_get_time() > s_cyclone_stream_until_us) return;

    uint8_t payload[CYCLONE_HID_PAYLOAD_LEN];
    cyclone_build_state_report(state, payload);
    (void)tud_hid_n_report(0, CYCLONE_REPORT_STATE, payload, sizeof(payload));
}

#if CONFIG_APP_USB_PASSTHROUGH
static const uint8_t *passthrough_report_descriptor(void);
#endif

/* TinyUSB HID callbacks serve Cyclone interface 1 in gamepad mode and passthrough HID otherwise. */
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
#if CONFIG_APP_USB_PASSTHROUGH
    if (s_descriptor_passthrough) return passthrough_report_descriptor();
#endif
    return s_cyclone_hid_report_desc;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    (void)report_id;
    (void)type;
    (void)buffer;
    (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    (void)type;
#if CONFIG_APP_USB_PASSTHROUGH
    if (s_descriptor_passthrough) return; /* passthrough keyboard LED state is intentionally ignored */
#endif
    if (!buffer || !bufsize) return;

    const uint8_t *payload = buffer;
    size_t payload_len = bufsize;
    if (report_id == 0 && buffer[0] == CYCLONE_REPORT_COMMAND) {
        report_id = buffer[0];
        payload++;
        payload_len--;
    }
    if (report_id == CYCLONE_REPORT_COMMAND) {
        cyclone_handle_command(payload, payload_len);
    }
}

/*
 * TinyUSB calls this weak hook while initialising and adds whatever we return to its driver
 * list. This is the documented way to add a class the stack does not know, without forking
 * it (tinyusb README, "usbd_app_driver_get_cb").
 */
usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = 1;
    return &s_xinput_driver;
}

/* ---------------------------------------------------------------------- public */

bool usb_pad_is_ready(void)
{
    return s_mounted && tud_mounted();
}

void usb_pad_get_rumble(uint8_t *left, uint8_t *right)
{
    if (left) {
        *left = s_rumble_left;
    }
    if (right) {
        *right = s_rumble_right;
    }
}

/* The mapper already produces full-resolution axes. Apply the Y-axis sign flip
 * exactly once at the USB boundary; do not quantize and re-expand the values. */
bool usb_pad_send(const gamepad_state_t *state)
{
    if (!usb_pad_is_ready()) {
        return false;
    }

    uint8_t r[XINPUT_IN_REPORT_LEN];
    xinput_encode_report(state, r);
    cyclone_hid_service(state);

    if (s_last_report_valid && memcmp(r, s_last_report, sizeof(r)) == 0) {
        return true; /* nothing changed since the last successfully queued report */
    }
    if (usbd_edpt_busy(0, XINPUT_EP_IN)) {
        return false; /* previous report still in flight; the next tick will carry this one */
    }

    memcpy(s_report, r, sizeof(r));
    if (!usbd_edpt_xfer(0, XINPUT_EP_IN, s_report, sizeof(s_report), false)) {
        return false;
    }
    memcpy(s_last_report, r, sizeof(r));
    s_last_report_valid = true;
    return true;
}

/* ----------------------------------------------------------------------- start */

#if CONFIG_APP_USB_PASSTHROUGH

/* ------------------------------------------------ passthrough identity (HID) */

/*
 * The second identity: a plain HID keyboard and mouse, so the real devices reach the PC
 * unchanged. See usb_pad.h for why this cannot be the same USB device as the pad.
 *
 * VID 0x303A is Espressif's, and 0x4004 is what esp_tinyusb itself computes for a HID-only
 * device (0x4000 with the HID class bit set). Picking a value from that scheme rather than
 * inventing one avoids squatting on somebody else's product ID.
 */
#define PT_EP_IN            0x81 /* separate identity; endpoint numbering is independent */
#define PT_REPORT_ID_KBD    1
#define PT_REPORT_ID_MOUSE  2

static const uint8_t s_passthrough_hid_report_desc[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(PT_REPORT_ID_KBD)),
    TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(PT_REPORT_ID_MOUSE)),
};

static const uint8_t *passthrough_report_descriptor(void)
{
    return s_passthrough_hid_report_desc;
}

static const tusb_desc_device_t s_hid_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    /* Class is declared per interface, not per device, so the host reads the HID interface. */
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,
    .idProduct = 0x4004,
    .bcdDevice = 0x0100,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

/*
 * Endpoint interval 1 ms, matching the Cyclone profile's fast IN cadence. Here nothing
 * forces us to copy another device byte for byte, and the FreeRTOS tick is 1 kHz, so 1 ms is
 * expressible and useful: a mouse passed through to the desktop benefits from it directly,
 * whereas a stick position is a filtered value that does not.
 */
#define PT_CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

static const uint8_t s_hid_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, PT_CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, sizeof(s_passthrough_hid_report_desc), PT_EP_IN,
                       CFG_TUD_HID_EP_BUFSIZE, 1),
};

static const char *s_hid_strings[] = {
    (const char[]){0x09, 0x04}, /* 0x0409 English (US) */
    "esp32-hid-gamepad-bridge",
    "Bridge passthrough",
    "08FEC93",
};

/* -------------------------------------------------------- mode switching */

static volatile bool s_want_passthrough;
static bool s_passthrough;

/* Mouse motion that did not fit into a report yet. Carried over rather than dropped, so a
 * fast flick is not truncated by the one-report-in-flight limit. */
static int32_t s_pt_dx, s_pt_dy, s_pt_wheel;
static uint8_t s_pt_buttons;
static uint8_t s_pt_last_sent_buttons;
static uint8_t s_pt_mods;
static uint8_t s_pt_keys[HID_KEYS_MAX];
static bool s_pt_kbd_dirty;

void usb_pad_request_mode(bool passthrough)
{
    s_want_passthrough = passthrough;
}

#endif /* CONFIG_APP_USB_PASSTHROUGH - descriptors, callbacks and the mode request */

/* ------------------------------------------------------------------ installation */

/*
 * The ONLY place that installs the USB device stack, used both at startup and by the identity
 * switch. Deliberately one function: two copies of this configuration would be two descriptions
 * of one thing, which is the exact shape of the bug in AGENTS.md 4.38 - the mapper that was
 * compiled by one condition and started by another.
 */
static esp_err_t install_identity(bool passthrough)
{
#if CONFIG_APP_USB_PASSTHROUGH
    s_descriptor_passthrough = passthrough;
#else
    (void)passthrough;
#endif
    const tinyusb_config_t cfg = {
#if CONFIG_APP_USB_PASSTHROUGH
        .device_descriptor = passthrough ? &s_hid_device_desc : &s_device_desc,
        .string_descriptor = passthrough ? s_hid_strings : s_strings,
        .string_descriptor_count =
            passthrough ? (int)(sizeof(s_hid_strings) / sizeof(s_hid_strings[0]))
                        : (int)(sizeof(s_strings) / sizeof(s_strings[0])),
        .configuration_descriptor = passthrough ? s_hid_config_desc : s_config_desc,
#else
        .device_descriptor = &s_device_desc,
        .string_descriptor = s_strings,
        .string_descriptor_count = (int)(sizeof(s_strings) / sizeof(s_strings[0])),
        .configuration_descriptor = s_config_desc,
#endif
        .external_phy = false,
        .self_powered = false,
    };
    return tinyusb_driver_install(&cfg);
}

#if CONFIG_APP_USB_PASSTHROUGH

bool usb_pad_service_mode(void)
{
    if (s_want_passthrough == s_passthrough) {
        return s_passthrough;
    }

    const bool target = s_want_passthrough;
    ESP_LOGI(TAG, "switching USB identity to %s", target ? "passthrough (HID)" : "gamepad (XInput)");

    /*
     * No neutral report is sent before tearing the pad down, and that is deliberate: a
     * disconnect makes XInput report the controller as gone, so there is no last-known state
     * for a game to act on. A report queued microseconds before the teardown would most likely
     * not reach the host anyway, and pretending otherwise would be misleading.
     */
    esp_err_t err = tinyusb_driver_uninstall();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_uninstall failed: %s - staying in the current mode",
                 esp_err_to_name(err));
        s_want_passthrough = s_passthrough; /* do not retry every tick */
        return s_passthrough;
    }

    s_mounted = false;
    s_last_report_valid = false;
    err = install_identity(target);
    if (err != ESP_OK) {
        /*
         * Both identities must not be down: that would leave the PC with no device at all and
         * no way to ask for one, because the hotkey arrives over the link into this very chip.
         * Fall back to the pad, which is the identity verified on hardware.
         */
        ESP_LOGE(TAG, "install of the %s identity failed: %s - falling back to the pad",
                 target ? "passthrough" : "gamepad", esp_err_to_name(err));
        if (install_identity(false) == ESP_OK) {
            s_passthrough = false;
            s_want_passthrough = false;
        }
        return s_passthrough;
    }

    s_passthrough = target;
    memset(s_pt_keys, 0, sizeof(s_pt_keys));
    s_pt_mods = 0;
    s_pt_buttons = 0;
    s_pt_last_sent_buttons = 0;
    s_pt_dx = s_pt_dy = s_pt_wheel = 0;
    s_pt_kbd_dirty = false;
    return s_passthrough;
}

/* ------------------------------------------------------ passthrough reports */

static int8_t clamp8(int32_t v)
{
    if (v > 127) {
        return 127;
    }
    if (v < -127) {
        return -127;
    }
    return (int8_t)v;
}

bool usb_pad_send_passthrough(const hid_input_state_t *state)
{
    /* Accumulate first, so nothing is lost while the endpoint is busy. */
    s_pt_dx += state->mouse_dx;
    s_pt_dy += state->mouse_dy;
    s_pt_wheel += state->mouse_wheel;
    if (state->mouse_buttons != s_pt_buttons) {
        s_pt_buttons = state->mouse_buttons;
    }
    if (state->modifiers != s_pt_mods ||
        memcmp(state->keys, s_pt_keys, sizeof(s_pt_keys)) != 0) {
        s_pt_mods = state->modifiers;
        memcpy(s_pt_keys, state->keys, sizeof(s_pt_keys));
        s_pt_kbd_dirty = true;
    }

    if (!tud_mounted()) {
        /* Host state is lost on disconnect; resend held keys after re-enumeration. */
        s_pt_kbd_dirty = true;
        s_pt_last_sent_buttons = 0;
        return false;
    }
    if (!tud_hid_ready()) {
        return false;
    }

    /*
     * One report may be in flight at a time, so the two classes take turns: the keyboard goes
     * first because a keypress is an event that must not wait, while mouse motion is
     * cumulative and loses nothing by being a tick late.
     */
    if (s_pt_kbd_dirty) {
        if (!tud_hid_keyboard_report(PT_REPORT_ID_KBD, s_pt_mods, s_pt_keys)) {
            return false;
        }
        s_pt_kbd_dirty = false;
        return true;
    }

    if (s_pt_dx || s_pt_dy || s_pt_wheel ||
        s_pt_buttons != s_pt_last_sent_buttons) {
        const int8_t dx = clamp8(s_pt_dx);
        const int8_t dy = clamp8(s_pt_dy);
        const int8_t wheel = clamp8(s_pt_wheel);
        if (!tud_hid_mouse_report(PT_REPORT_ID_MOUSE, s_pt_buttons, dx, dy, wheel, 0)) {
            return false;
        }
        s_pt_last_sent_buttons = s_pt_buttons;
        /* Subtract only what was actually queued; a clamped remainder rides the next tick. */
        s_pt_dx -= dx;
        s_pt_dy -= dy;
        s_pt_wheel -= wheel;
    }
    return true;
}

#endif /* CONFIG_APP_USB_PASSTHROUGH */

/* ----------------------------------------------------------------------- start */

esp_err_t usb_pad_start(void)
{
    esp_err_t err = install_identity(false);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "USB Cyclone 2 profile up: VID 0x3537 PID 0x1053 rev 0x0352");
    ESP_LOGI(TAG, "  config descriptor %u B, report %u B on EP 0x%02x every %d ms (%d Hz)",
             (unsigned)sizeof(s_config_desc), XINPUT_IN_REPORT_LEN, XINPUT_EP_IN,
             CONFIG_APP_XINPUT_EP_INTERVAL_MS, 1000 / CONFIG_APP_XINPUT_EP_INTERVAL_MS);
#if CONFIG_APP_XINPUT_EP_INTERVAL_MS != 1
    ESP_LOGW(TAG, "  Cyclone 2 capture uses a 1 ms XInput IN interval; this build is configured for %d ms",
             CONFIG_APP_XINPUT_EP_INTERVAL_MS);
#endif
#if CONFIG_APP_USB_PASSTHROUGH
    ESP_LOGI(TAG, "  passthrough identity available: VID 0x303A PID 0x4004 (HID kbd+mouse), "
                  "hotkey Ctrl+Alt+0x%02x on the input chip",
             CONFIG_APP_PASSTHROUGH_KEYCODE);
#endif
    return ESP_OK;
}