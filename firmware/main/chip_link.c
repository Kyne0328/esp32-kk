/* Inter-chip UART link - see chip_link.h for what this is and why it is a UART. */

#include "chip_link.h"
#include "link_motion_backlog.h"
#include "link_health.h"

#include <inttypes.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_APP_LINK_RECEIVER || CONFIG_APP_LINK_SENDER
#if CONFIG_APP_ENABLE_HID_HOST
#include "ble_hid_host.h"
#else
#include "input_state.h"
#endif
#endif

#if !CONFIG_APP_LINK_DISABLED

static const char *TAG = "link";

/*
 * Framing. The receiver has to survive garbage on the wire: the H2's ROM bootloader prints
 * on UART0 at every reset, and on this board that pin goes straight to the S3. So a frame
 * is self-delimiting - two sync bytes, then a CRC over everything that follows them.
 */
#define LINK_SYNC0 0xA5
#define LINK_SYNC1 0x5A

#define LINK_TYPE_MOUSE     0x01 /* buttons u8, dx i16, dy i16, wheel i8         */
#define LINK_TYPE_KEEPALIVE 0x02 /* presence bitmask u8: bit0 mouse, bit1 keyboard */
#define LINK_TYPE_KEYBOARD  0x03 /* modifiers u8, keycodes u8 x6                 */
#define LINK_TYPE_MODE      0x04 /* 0 = gamepad, 1 = passthrough                 */

#define LINK_PRESENT_MOUSE    0x01
#define LINK_PRESENT_KEYBOARD 0x02

#define LINK_PAYLOAD_MAX 8
/* sync(2), type, sequence, length, payload, CRC */
#define LINK_FRAME_MAX   (2 + 1 + 1 + 1 + LINK_PAYLOAD_MAX + 1)

#define LINK_KEEPALIVE_MS 250

/* CRC-8, polynomial 0x07 (ATM/ITU). Small, table-free, and plenty for 10-byte frames on a
 * 10 cm PCB trace - we need to reject boot chatter, not correct bit errors. */
static uint8_t crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0x00;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static esp_err_t link_uart_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = CONFIG_APP_LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    /*
     * A TX ring buffer is requested so that uart_write_bytes() copies and returns instead
     * of spinning until the FIFO drains. The sender task must never sit in the driver: it
     * is fed from the BLE event path.
     */
    esp_err_t err = uart_driver_install(CONFIG_APP_LINK_UART_PORT, 512, 512, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }
    err = uart_param_config(CONFIG_APP_LINK_UART_PORT, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_param_config failed: %s", esp_err_to_name(err));
        return err;
    }
    err = uart_set_pin(CONFIG_APP_LINK_UART_PORT, CONFIG_APP_LINK_TX_GPIO,
                       CONFIG_APP_LINK_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_set_pin(tx=%d rx=%d) failed: %s", CONFIG_APP_LINK_TX_GPIO,
                 CONFIG_APP_LINK_RX_GPIO, esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "UART%d up: tx=GPIO%d rx=GPIO%d %d baud", CONFIG_APP_LINK_UART_PORT,
             CONFIG_APP_LINK_TX_GPIO, CONFIG_APP_LINK_RX_GPIO, CONFIG_APP_LINK_BAUD);
    return ESP_OK;
}

#endif /* !CONFIG_APP_LINK_DISABLED */

/* ------------------------------------------------------------------------ sender */

#if CONFIG_APP_LINK_SENDER

typedef struct {
    uint8_t type; /* LINK_TYPE_MOUSE or LINK_TYPE_KEYBOARD */
    union {
        struct {
            uint8_t buttons;
            int16_t dx;
            int16_t dy;
            int8_t wheel;
        } mouse;
        struct {
            uint8_t modifiers;
            uint8_t keys[6];
        } kbd;
    };
} link_evt_t;

static QueueHandle_t s_tx_queue;
static uint32_t s_sent_frames;
static uint32_t s_dropped;
static uint32_t s_queue_spills;
static link_motion_backlog_t s_mouse_backlog;
static portMUX_TYPE s_mouse_backlog_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_mouse_backlog_pending;
static volatile uint8_t s_presence;
static uint8_t s_tx_seq;
static uint8_t s_latest_mouse_buttons;
static uint8_t s_latest_keyboard_mods;
static uint8_t s_latest_keyboard_keys[6];
static bool s_have_keyboard_state;

void chip_link_set_presence(bool mouse, bool keyboard)
{
    s_presence = (uint8_t)((mouse ? LINK_PRESENT_MOUSE : 0) |
                           (keyboard ? LINK_PRESENT_KEYBOARD : 0));
}

#if CONFIG_APP_USB_PASSTHROUGH
static volatile uint8_t s_mode; /* 0 = gamepad, 1 = passthrough */

void chip_link_set_mode(bool passthrough)
{
    s_mode = passthrough ? 1 : 0;
    /*
     * Sent immediately so the switch feels instant, and then repeated with every keepalive by
     * the sender task. The repetition is what makes it robust: the mode is ABSOLUTE state, so
     * a frame lost to line noise or to a reset of the other chip corrects itself within
     * 250 ms instead of leaving the two chips disagreeing about which identity is on the bus.
     */
    if (s_tx_queue) {
        link_evt_t evt = {.type = LINK_TYPE_MODE};
        evt.kbd.modifiers = s_mode; /* reuse the byte; the frame carries one payload octet */
        if (xQueueSend(s_tx_queue, &evt, 0) != pdTRUE) {
            s_dropped++;
        }
    }
}

bool chip_link_mode_is_passthrough(void)
{
    return s_mode != 0;
}
#endif /* CONFIG_APP_USB_PASSTHROUGH */

static int16_t clamp16(int32_t v)
{
    if (v > INT16_MAX) {
        return INT16_MAX;
    }
    if (v < INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)v;
}

void chip_link_send_keyboard(uint8_t modifiers, const uint8_t keys[6])
{
    s_latest_keyboard_mods = modifiers;
    memcpy(s_latest_keyboard_keys, keys, sizeof(s_latest_keyboard_keys));
    s_have_keyboard_state = true;
    if (!s_tx_queue) {
        return;
    }
    link_evt_t evt = {.type = LINK_TYPE_KEYBOARD};
    evt.kbd.modifiers = modifiers;
    memcpy(evt.kbd.keys, keys, sizeof(evt.kbd.keys));
    if (xQueueSend(s_tx_queue, &evt, 0) != pdTRUE) {
        s_dropped++;
    }
}

void chip_link_send_mouse(uint8_t buttons, int32_t dx, int32_t dy, int32_t wheel)
{
    s_latest_mouse_buttons = buttons;
    if (!s_tx_queue) {
        return;
    }
    link_evt_t evt = {.type = LINK_TYPE_MOUSE};
    evt.mouse.buttons = buttons;
    evt.mouse.dx = clamp16(dx);
    evt.mouse.dy = clamp16(dy);
    evt.mouse.wheel = (int8_t)(wheel > 127 ? 127 : (wheel < -128 ? -128 : wheel));
    /* Do not block callbacks or discard relative movement on queue saturation. */
    bool queued = false;
    if (!s_mouse_backlog_pending) {
        queued = xQueueSend(s_tx_queue, &evt, 0) == pdTRUE;
        if (!queued) {
            s_queue_spills++;
        }
    }
    const int32_t remaining_x = queued ? dx - evt.mouse.dx : dx;
    const int32_t remaining_y = queued ? dy - evt.mouse.dy : dy;
    const int32_t remaining_w = queued ? wheel - evt.mouse.wheel : wheel;
    if (remaining_x || remaining_y || remaining_w) {
        taskENTER_CRITICAL(&s_mouse_backlog_mux);
        link_motion_backlog_add(&s_mouse_backlog, remaining_x, remaining_y, remaining_w);
        s_mouse_backlog_pending = true;
        taskEXIT_CRITICAL(&s_mouse_backlog_mux);
    }
}

static bool frame_send(uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t buf[LINK_FRAME_MAX];
    const uint8_t seq = s_tx_seq++;
    buf[0] = LINK_SYNC0;
    buf[1] = LINK_SYNC1;
    buf[2] = type;
    buf[3] = seq;
    buf[4] = len;
    if (len) {
        memcpy(&buf[5], payload, len);
    }
    buf[5 + len] = crc8(&buf[2], (size_t)len + 3);
    const int expected = (int)len + 6;
    const int written = uart_write_bytes(CONFIG_APP_LINK_UART_PORT, (const char *)buf, expected);
    if (written == expected) {
        s_sent_frames++;
    } else {
        s_dropped++;
        ESP_LOGW(TAG, "short UART write: %d/%d", written, expected);
    }
    return written == expected;
}

static void flush_mouse_backlog(void)
{
    link_motion_packet_t delta;
    taskENTER_CRITICAL(&s_mouse_backlog_mux);
    const bool have_data = link_motion_backlog_take(&s_mouse_backlog, &delta);
    s_mouse_backlog_pending = link_motion_backlog_has_data(&s_mouse_backlog);
    taskEXIT_CRITICAL(&s_mouse_backlog_mux);
    if (!have_data) {
        return;
    }

    const uint8_t payload[6] = {
        s_latest_mouse_buttons,
        (uint8_t)(delta.dx & 0xff), (uint8_t)((delta.dx >> 8) & 0xff),
        (uint8_t)(delta.dy & 0xff), (uint8_t)((delta.dy >> 8) & 0xff),
        (uint8_t)delta.wheel,
    };
    if (!frame_send(LINK_TYPE_MOUSE, payload, sizeof(payload))) {
        taskENTER_CRITICAL(&s_mouse_backlog_mux);
        link_motion_backlog_add(&s_mouse_backlog, delta.dx, delta.dy, delta.wheel);
        s_mouse_backlog_pending = true;
        taskEXIT_CRITICAL(&s_mouse_backlog_mux);
    }
}

static void sender_task(void *arg)
{
    (void)arg;
    int64_t last_keepalive_us = 0;
    int64_t last_stat_us = esp_timer_get_time();
    uint32_t stat_frames = 0;

    for (;;) {
        link_evt_t evt;
        /* Wake either on an event or on the keepalive deadline, whichever comes first. */
        if (xQueueReceive(s_tx_queue, &evt,
                          s_mouse_backlog_pending ? pdMS_TO_TICKS(1)
                                                  : pdMS_TO_TICKS(LINK_KEEPALIVE_MS)) == pdTRUE) {
            if (evt.type == LINK_TYPE_MOUSE) {
                uint8_t p[6];
                p[0] = evt.mouse.buttons;
                p[1] = (uint8_t)(evt.mouse.dx & 0xff);
                p[2] = (uint8_t)((evt.mouse.dx >> 8) & 0xff);
                p[3] = (uint8_t)(evt.mouse.dy & 0xff);
                p[4] = (uint8_t)((evt.mouse.dy >> 8) & 0xff);
                p[5] = (uint8_t)evt.mouse.wheel;
                frame_send(LINK_TYPE_MOUSE, p, sizeof(p));
            } else if (evt.type == LINK_TYPE_KEYBOARD) {
                uint8_t p[7];
                p[0] = evt.kbd.modifiers;
                memcpy(&p[1], evt.kbd.keys, sizeof(evt.kbd.keys));
                frame_send(LINK_TYPE_KEYBOARD, p, sizeof(p));
#if CONFIG_APP_USB_PASSTHROUGH
            } else if (evt.type == LINK_TYPE_MODE) {
                const uint8_t p = evt.kbd.modifiers;
                frame_send(LINK_TYPE_MODE, &p, 1);
#endif
            }
        }

        /* Queued reports predate spilled movement. Drain them first to avoid
         * reversing the order of a fast mouse flick under queue pressure. */
        if (uxQueueMessagesWaiting(s_tx_queue) == 0) {
            flush_mouse_backlog();
        }

        int64_t now = esp_timer_get_time();
        if (now - last_keepalive_us >= LINK_KEEPALIVE_MS * 1000) {
            last_keepalive_us = now;
            /*
             * Tells the host chip that we are alive even while nothing moves, and carries
             * which classes we serve.
             *
             * On the BLE split the mouse presence is still derived from the device table, so
             * that branch behaves exactly as before this file learned about keyboards.
             */
            uint8_t present = s_presence;
#if CONFIG_APP_ENABLE_HID_HOST
            present = (uint8_t)(ble_hid_host_device_count() > 0 ? LINK_PRESENT_MOUSE : 0);
#endif
            frame_send(LINK_TYPE_KEEPALIVE, &present, 1);

            /* Absolute held state is refreshed periodically. Relative mouse movement is NOT
             * replayed, but a dropped final key/button release now self-heals within one
             * keepalive interval instead of remaining stuck indefinitely. */
            if ((present & LINK_PRESENT_KEYBOARD) && s_have_keyboard_state) {
                uint8_t kp[7];
                kp[0] = s_latest_keyboard_mods;
                memcpy(&kp[1], s_latest_keyboard_keys, sizeof(s_latest_keyboard_keys));
                frame_send(LINK_TYPE_KEYBOARD, kp, sizeof(kp));
            }
            if (present & LINK_PRESENT_MOUSE) {
                uint8_t mp[6] = {0};
                mp[0] = s_latest_mouse_buttons;
                frame_send(LINK_TYPE_MOUSE, mp, sizeof(mp));
            }
#if CONFIG_APP_USB_PASSTHROUGH
            /* Absolute state, resent with every keepalive - see chip_link_set_mode(). */
            {
                const uint8_t m = s_mode;
                frame_send(LINK_TYPE_MODE, &m, 1);
            }
#endif
        }

        if (now - last_stat_us >= 10 * 1000 * 1000) {
            if (s_sent_frames != stat_frames) {
                uint32_t clipped;
                taskENTER_CRITICAL(&s_mouse_backlog_mux);
                clipped = s_mouse_backlog.clipped_events;
                taskEXIT_CRITICAL(&s_mouse_backlog_mux);
                ESP_LOGI(TAG, "sent %" PRIu32 " frames (failed %" PRIu32
                              ", queue spills %" PRIu32 ", motion clips %" PRIu32 ")",
                         s_sent_frames, s_dropped, s_queue_spills, clipped);
                stat_frames = s_sent_frames;
            }
            last_stat_us = now;
        }
    }
}

#endif /* CONFIG_APP_LINK_SENDER */

/* ---------------------------------------------------------------------- receiver */

#if CONFIG_APP_LINK_RECEIVER

static volatile uint32_t s_last_frame_tick;
static uint32_t s_rx_frames;
#if !CONFIG_APP_LINK_PROBE_RX
static uint32_t s_crc_errors; /* only the real receive path counts these */
static uint32_t s_seq_gap_events;
static bool s_have_rx_seq;
static uint8_t s_expected_rx_seq;
#endif
static uint8_t s_peer_present;

/*
 * Where a received report goes depends on which bridge this is:
 *   - BLE split: into ble_hid_host's accumulator, next to its local keyboard.
 *   - USB split: into the shared accumulator, which is the only producer there.
 * Wrapped in macros so the frame handler below reads the same in both.
 */
#if CONFIG_APP_ENABLE_HID_HOST
#define LINK_ACCUM_MOUSE(b, dx, dy, w) ble_hid_host_inject_mouse((b), (dx), (dy), (w))
#define LINK_MOUSE_PRESENT(on)         ble_hid_host_set_remote_mouse((on))
#define LINK_SET_KEYBOARD(m, k)        ((void)0) /* keyboard is local on that chip */
#define LINK_KEYBOARD_PRESENT(on)      ((void)(on))
#else
#define LINK_ACCUM_MOUSE(b, dx, dy, w) input_state_accum_mouse((b), (dx), (dy), (w))
#define LINK_MOUSE_PRESENT(on)         input_state_set_mouse_present((on))
#define LINK_SET_KEYBOARD(m, k)        input_state_set_keyboard((m), (k))
#define LINK_KEYBOARD_PRESENT(on)      input_state_set_keyboard_present((on))
#endif

/*
 * The mode frame only means anything on a chip that owns a USB pad, because switching identity
 * is what it asks for. Everywhere else it is accepted and discarded, so an input chip built with
 * passthrough enabled can talk to a pad chip built without it.
 */
#if CONFIG_APP_USB_PASSTHROUGH && CONFIG_APP_USB_PAD
#include "usb_pad.h"
#define LINK_SET_MODE(pt) usb_pad_request_mode((pt))
#else
#define LINK_SET_MODE(pt) ((void)(pt))
#endif

bool chip_link_peer_alive(void)
{
    const uint32_t last = s_last_frame_tick;
    const uint32_t now = (uint32_t)xTaskGetTickCount();
    const uint32_t timeout = (uint32_t)pdMS_TO_TICKS(CONFIG_APP_LINK_PEER_TIMEOUT_MS);
    return link_peer_recent(last, now, timeout);
}

static void mark_valid_frame(uint8_t seq)
{
#if !CONFIG_APP_LINK_PROBE_RX
    if (s_have_rx_seq && seq != s_expected_rx_seq) {
        s_seq_gap_events++;
    }
    s_have_rx_seq = true;
    s_expected_rx_seq = (uint8_t)(seq + 1);
#else
    (void)seq;
#endif
    s_last_frame_tick = (uint32_t)xTaskGetTickCount();
    s_rx_frames++;
}

static void handle_frame(uint8_t seq, uint8_t type, const uint8_t *p, uint8_t len)
{
    switch (type) {
    case LINK_TYPE_MOUSE:
        if (len != 6) {
            return;
        }
        mark_valid_frame(seq);
        {
            int16_t dx = (int16_t)((uint16_t)p[1] | ((uint16_t)p[2] << 8));
            int16_t dy = (int16_t)((uint16_t)p[3] | ((uint16_t)p[4] << 8));
            int8_t wheel = (int8_t)p[5];
            LINK_ACCUM_MOUSE(p[0], dx, dy, wheel);
        }
        break;

    case LINK_TYPE_KEYBOARD:
        if (len != 7) {
            return;
        }
        mark_valid_frame(seq);
        LINK_SET_KEYBOARD(p[0], &p[1]);
        break;

    case LINK_TYPE_MODE:
        if (len != 1) {
            return;
        }
        mark_valid_frame(seq);
        LINK_SET_MODE(p[0] != 0);
        break;

    case LINK_TYPE_KEEPALIVE:
        if (len != 1) {
            return;
        }
        mark_valid_frame(seq);
        if (p[0] != s_peer_present) {
            const uint8_t was = s_peer_present;
            s_peer_present = p[0];
            ESP_LOGI(TAG, "peer serves:%s%s",
                     (s_peer_present & LINK_PRESENT_MOUSE) ? " mouse" : "",
                     (s_peer_present & LINK_PRESENT_KEYBOARD) ? " keyboard" : "");
            /* A class that went away sends no more reports, so drop what it was holding -
             * otherwise a button or key held at that instant stays held forever. */
            if ((was & LINK_PRESENT_MOUSE) && !(s_peer_present & LINK_PRESENT_MOUSE)) {
                LINK_MOUSE_PRESENT(false);
            }
            if ((was & LINK_PRESENT_KEYBOARD) && !(s_peer_present & LINK_PRESENT_KEYBOARD)) {
                LINK_KEYBOARD_PRESENT(false);
            }
        }
        break;

    default:
        break;
    }
}

static void receiver_task(void *arg)
{
    (void)arg;
#if CONFIG_APP_LINK_PROBE_RX
    /*
     * Pin sweep. The wiring between the two SoCs on this board is not documented in the
     * places we looked (the ESP-IDF ot_br example hardcodes GPIO4/5, but its README shows
     * that as DevKit-to-DevKit wiring), so instead of guessing we listen.
     *
     * GPIO19/20 are the S3's USB pins and carry our console; 26..37 are flash and PSRAM.
     * Neither appears below. Everything here is configured as an input only.
     */
    static const int candidates[] = {4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
                                     16, 17, 18, 21, 38, 39, 40, 41, 42, 43, 44, 45,
                                     46, 47, 48, 1,  2,  3};
    ESP_LOGW(TAG, "RX PIN SWEEP: %d candidates, ~1 s each - the peer keepalives every %d ms",
             (int)(sizeof(candidates) / sizeof(candidates[0])), LINK_KEEPALIVE_MS);

    for (;;) {
        int best_pin = -1;
        uint32_t best_bytes = 0;
        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
            const int pin = candidates[i];
            if (uart_set_pin(CONFIG_APP_LINK_UART_PORT, CONFIG_APP_LINK_TX_GPIO, pin,
                             UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
                continue;
            }
            uart_flush_input(CONFIG_APP_LINK_UART_PORT);

            uint32_t bytes = 0, frames = 0, syncs = 0;
            int64_t until = esp_timer_get_time() + 1000 * 1000;
            uint8_t prev = 0;
            while (esp_timer_get_time() < until) {
                uint8_t b;
                if (uart_read_bytes(CONFIG_APP_LINK_UART_PORT, &b, 1, pdMS_TO_TICKS(20)) == 1) {
                    bytes++;
                    if (prev == LINK_SYNC0 && b == LINK_SYNC1) {
                        syncs++;
                        /* Read the rest of the frame and check the CRC, so that a random
                         * 0xA5 0x5A in noise cannot be mistaken for our peer. */
                        uint8_t hdr[3]; /* type, sequence, length */
                        if (uart_read_bytes(CONFIG_APP_LINK_UART_PORT, hdr, 3,
                                            pdMS_TO_TICKS(20)) == 3 &&
                            hdr[2] <= LINK_PAYLOAD_MAX) {
                            uint8_t body[LINK_PAYLOAD_MAX + 1];
                            int need = hdr[2] + 1;
                            if (uart_read_bytes(CONFIG_APP_LINK_UART_PORT, body, need,
                                                pdMS_TO_TICKS(20)) == need) {
                                uint8_t chk[LINK_PAYLOAD_MAX + 3];
                                chk[0] = hdr[0];
                                chk[1] = hdr[1];
                                chk[2] = hdr[2];
                                memcpy(&chk[3], body, hdr[2]);
                                if (crc8(chk, (size_t)hdr[2] + 3) == body[hdr[2]]) {
                                    frames++;
                                }
                            }
                        }
                    }
                    prev = b;
                }
            }

            if (bytes) {
                ESP_LOGW(TAG, "  GPIO%-2d: %" PRIu32 " bytes, %" PRIu32 " syncs, %" PRIu32
                              " VALID FRAMES%s",
                         pin, bytes, syncs, frames, frames ? "   <<< THIS IS THE PIN" : "");
            }
            if (bytes > best_bytes) {
                best_bytes = bytes;
                best_pin = pin;
            }
        }
        if (best_pin < 0) {
            ESP_LOGE(TAG, "sweep found nothing - is the peer sending, and is TX=GPIO%d right?",
                     CONFIG_APP_LINK_TX_GPIO);
        } else {
            ESP_LOGW(TAG, "sweep done, most traffic on GPIO%d (%" PRIu32 " bytes)", best_pin,
                     best_bytes);
        }
    }
#else
    /* Byte-wise state machine. Deliberately not uart_read_bytes() into a big buffer with
     * memchr for the sync word: at 66 frames/s the cost is irrelevant, and resynchronising
     * mid-stream after boot chatter is much easier to get right one byte at a time. */
    enum { WAIT_S0, WAIT_S1, WAIT_TYPE, WAIT_SEQ, WAIT_LEN, WAIT_PAYLOAD, WAIT_CRC } state = WAIT_S0;
    uint8_t type = 0, seq = 0, len = 0, got = 0;
    uint8_t payload[LINK_PAYLOAD_MAX];
    bool peer_was_alive = false;
    int64_t last_stat_us = esp_timer_get_time();
    uint32_t stat_frames = 0;

    for (;;) {
        uint8_t b;
        int n = uart_read_bytes(CONFIG_APP_LINK_UART_PORT, &b, 1, pdMS_TO_TICKS(100));
        if (n == 1) {
            switch (state) {
            case WAIT_S0:
                state = (b == LINK_SYNC0) ? WAIT_S1 : WAIT_S0;
                break;
            case WAIT_S1:
                /* A second 0xA5 could be the start of a real frame, so stay armed. */
                state = (b == LINK_SYNC1) ? WAIT_TYPE : (b == LINK_SYNC0 ? WAIT_S1 : WAIT_S0);
                break;
            case WAIT_TYPE:
                type = b;
                state = WAIT_SEQ;
                break;
            case WAIT_SEQ:
                seq = b;
                state = WAIT_LEN;
                break;
            case WAIT_LEN:
                len = b;
                if (len > LINK_PAYLOAD_MAX) {
                    state = WAIT_S0; /* not ours - resynchronise */
                    break;
                }
                got = 0;
                state = len ? WAIT_PAYLOAD : WAIT_CRC;
                break;
            case WAIT_PAYLOAD:
                payload[got++] = b;
                if (got == len) {
                    state = WAIT_CRC;
                }
                break;
            case WAIT_CRC: {
                uint8_t check[LINK_PAYLOAD_MAX + 3];
                check[0] = type;
                check[1] = seq;
                check[2] = len;
                memcpy(&check[3], payload, len);
                if (crc8(check, (size_t)len + 3) == b) {
                    handle_frame(seq, type, payload, len);
                } else {
                    s_crc_errors++;
                }
                state = WAIT_S0;
                break;
            }
            }
        }

        /* Link watchdog: silence is meaningful, because the sender keepalives. */
        bool alive = chip_link_peer_alive();
        if (peer_was_alive && !alive) {
            ESP_LOGW(TAG, "peer silent for %d ms - clearing its input state",
                     CONFIG_APP_LINK_PEER_TIMEOUT_MS);
            LINK_MOUSE_PRESENT(false);
            LINK_KEYBOARD_PRESENT(false);
            s_peer_present = 0;
        } else if (!peer_was_alive && alive) {
            ESP_LOGI(TAG, "peer link up");
        }
        peer_was_alive = alive;

        int64_t now = esp_timer_get_time();
        if (now - last_stat_us >= 10 * 1000 * 1000) {
            if (s_rx_frames != stat_frames) {
                ESP_LOGI(TAG, "received %" PRIu32 " frames (CRC errors %" PRIu32
                              ", sequence-gap events %" PRIu32 ")",
                         s_rx_frames, s_crc_errors, s_seq_gap_events);
                stat_frames = s_rx_frames;
            }
            last_stat_us = now;
        }
    }
#endif /* CONFIG_APP_LINK_PROBE_RX */
}

#endif /* CONFIG_APP_LINK_RECEIVER */

/* -------------------------------------------------------------------------- start */

esp_err_t chip_link_start(void)
{
#if CONFIG_APP_LINK_DISABLED
    return ESP_OK;
#else
    esp_err_t err = link_uart_init();
    if (err != ESP_OK) {
        return err;
    }

#if CONFIG_APP_LINK_SENDER
    s_tx_queue = xQueueCreate(16, sizeof(link_evt_t));
    if (!s_tx_queue) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(sender_task, "link_tx", 3072, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "mode: sender (mouse -> host chip)");
#endif

#if CONFIG_APP_LINK_RECEIVER
    /* Priority above the mapper so an arriving frame is parsed before the next pad tick
     * consumes the state - that is the whole point of the split. */
    if (xTaskCreate(receiver_task, "link_rx", 3072, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "mode: receiver (mouse arrives over UART)");
#endif

    return ESP_OK;
#endif
}
