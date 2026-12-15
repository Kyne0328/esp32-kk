/* USB host for keyboard and mouse, including descriptor-driven report-mode devices. */

#include "usb_hid_host.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "usb/hid_host.h"
#include "usb/usb_host.h"

#include "hid_report_parser.h"
#include "input_state.h"
#if CONFIG_APP_LINK_SENDER
#include "chip_link.h"
#endif

static const char *TAG = "usb_host";

#define USB_HID_MAX_IFACES 8

typedef struct {
    hid_host_device_handle_t handle;
    uint8_t proto;
    uint8_t modifiers;
    uint8_t keys[HID_KEYS_MAX];
    uint8_t mouse_buttons;
    bool has_keyboard;
    bool has_mouse;
    bool use_generic;
    bool parsed_layout;
    bool in_use;
    hid_report_layout_t layout;
} iface_t;

static iface_t s_ifaces[USB_HID_MAX_IFACES];
static int s_open_count;

static iface_t *find_iface(hid_host_device_handle_t handle)
{
    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        if (s_ifaces[i].in_use && s_ifaces[i].handle == handle) {
            return &s_ifaces[i];
        }
    }
    return NULL;
}

static iface_t *alloc_iface(hid_host_device_handle_t handle, uint8_t proto)
{
    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        if (!s_ifaces[i].in_use) {
            memset(&s_ifaces[i], 0, sizeof(s_ifaces[i]));
            s_ifaces[i].in_use = true;
            s_ifaces[i].handle = handle;
            s_ifaces[i].proto = proto;
            s_open_count++;
            return &s_ifaces[i];
        }
    }
    return NULL;
}

static void free_iface(iface_t *iface)
{
    if (iface && iface->in_use) {
        memset(iface, 0, sizeof(*iface));
        s_open_count--;
    }
}

static int count_keyboard_ifaces(void)
{
    int n = 0;
    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        n += s_ifaces[i].in_use && s_ifaces[i].has_keyboard;
    }
    return n;
}

static int count_mouse_ifaces(void)
{
    int n = 0;
    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        n += s_ifaces[i].in_use && s_ifaces[i].has_mouse;
    }
    return n;
}

int usb_hid_host_device_count(void)
{
    return s_open_count;
}

static bool key_already_present(const uint8_t keys[HID_KEYS_MAX], uint8_t key)
{
    for (int i = 0; i < HID_KEYS_MAX; i++) {
        if (keys[i] == key) return true;
    }
    return false;
}

static void publish_keyboard_aggregate(void)
{
    uint8_t modifiers = 0;
    uint8_t keys[HID_KEYS_MAX] = {0};
    int next = 0;

    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        const iface_t *it = &s_ifaces[i];
        if (!it->in_use || !it->has_keyboard) continue;
        modifiers |= it->modifiers;
        for (int k = 0; k < HID_KEYS_MAX; k++) {
            const uint8_t key = it->keys[k];
            if (!key || key_already_present(keys, key)) continue;
            if (next < HID_KEYS_MAX) keys[next++] = key;
        }
    }

    input_state_set_keyboard(modifiers, keys);
#if CONFIG_APP_LINK_SENDER
    chip_link_send_keyboard(modifiers, keys);
#endif
}

static uint8_t aggregate_mouse_buttons(void)
{
    uint8_t buttons = 0;
    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        if (s_ifaces[i].in_use && s_ifaces[i].has_mouse) {
            buttons |= s_ifaces[i].mouse_buttons;
        }
    }
    return buttons;
}

#if CONFIG_APP_USB_PASSTHROUGH && CONFIG_APP_LINK_SENDER
static bool aggregate_passthrough_hotkey_down(void)
{
    uint8_t modifiers = 0;
    bool key_down = false;

    for (int i = 0; i < USB_HID_MAX_IFACES; i++) {
        const iface_t *it = &s_ifaces[i];
        if (!it->in_use || !it->has_keyboard) {
            continue;
        }
        modifiers |= it->modifiers;
        for (int k = 0; k < HID_KEYS_MAX; k++) {
            key_down |= it->keys[k] == CONFIG_APP_PASSTHROUGH_KEYCODE;
        }
    }

    return (modifiers & 0x11) && (modifiers & 0x44) && key_down;
}

static bool service_hotkey(void)
{
    static bool was_down;
    const bool combo = aggregate_passthrough_hotkey_down();

    if (combo && !was_down) {
        const bool pt = !chip_link_mode_is_passthrough();
        chip_link_set_mode(pt);
        ESP_LOGI(TAG, "hotkey: pad chip -> %s",
                 pt ? "PASSTHROUGH (keyboard + mouse)" : "GAMEPAD");
    }
    was_down = combo;

    if (combo) {
        /* Consume the combination for its entire held lifetime. This also prevents key-repeat
         * reports or a second keyboard interface from leaking/retriggering the hotkey. */
        uint8_t neutral[HID_KEYS_MAX] = {0};
        input_state_set_keyboard(0, neutral);
        chip_link_send_keyboard(0, neutral);
        return true;
    }
    return false;
}
#else
static bool service_hotkey(void)
{
    return false;
}
#endif

static void publish_keyboard_report(iface_t *iface, uint8_t modifiers,
                                    uint8_t keys[HID_KEYS_MAX])
{
    if (!iface) return;
    iface->modifiers = modifiers;
    memcpy(iface->keys, keys, HID_KEYS_MAX);
    if (!service_hotkey()) {
        publish_keyboard_aggregate();
    }
}

static void handle_boot_keyboard(iface_t *iface, const uint8_t *data, size_t len)
{
    if (!iface || len < 8) return;

    uint8_t keys[HID_KEYS_MAX];
    bool any_real = false;
    bool was_rollover = false;
    for (int i = 0; i < HID_KEYS_MAX; i++) {
        uint8_t k = data[2 + i];
        if (k >= 0x01 && k <= 0x03) {
            was_rollover = true;
            k = 0;
        }
        keys[i] = k;
        any_real |= k != 0;
    }
    if (!any_real && data[0] == 0 && was_rollover) return;
    publish_keyboard_report(iface, data[0], keys);
}

static void publish_mouse_report(iface_t *iface, uint8_t buttons, int32_t dx, int32_t dy,
                                 int32_t wheel)
{
    if (!iface) return;
    iface->mouse_buttons = buttons;
    const uint8_t aggregate = aggregate_mouse_buttons();
    input_state_accum_mouse(aggregate, dx, dy, wheel);
#if CONFIG_APP_LINK_SENDER
    chip_link_send_mouse(aggregate, dx, dy, wheel);
#endif
}

static void handle_boot_mouse(iface_t *iface, const uint8_t *data, size_t len)
{
    if (!iface || len < 3) return;

    int32_t dx, dy, wheel = 0;
    if (len >= 5 && len != 4) {
        dx = (int16_t)((uint16_t)data[1] | ((uint16_t)data[2] << 8));
        dy = (int16_t)((uint16_t)data[3] | ((uint16_t)data[4] << 8));
        if (len >= 6) wheel = (int8_t)data[5];
    } else {
        dx = (int8_t)data[1];
        dy = (int8_t)data[2];
        if (len >= 4) wheel = (int8_t)data[3];
    }
    publish_mouse_report(iface, data[0], dx, dy, wheel);
}

static bool handle_generic_report(iface_t *iface, const uint8_t *data, size_t len)
{
    if (!iface || !iface->parsed_layout) return false;
    bool decoded = false;

    if (iface->has_keyboard) {
        uint8_t modifiers = 0;
        uint8_t keys[HID_KEYS_MAX] = {0};
        if (hid_report_decode_keyboard(&iface->layout, data, len, &modifiers, keys)) {
            publish_keyboard_report(iface, modifiers, keys);
            decoded = true;
        }
    }

    if (iface->has_mouse) {
        uint8_t buttons = 0;
        int32_t dx = 0, dy = 0, wheel = 0;
        if (hid_report_decode_mouse(&iface->layout, data, len, &buttons, &dx, &dy, &wheel)) {
            publish_mouse_report(iface, buttons, dx, dy, wheel);
            decoded = true;
        }
    }
    return decoded;
}

static void refresh_presence(void)
{
    const bool keyboard = count_keyboard_ifaces() > 0;
    const bool mouse = count_mouse_ifaces() > 0;
    input_state_set_keyboard_present(keyboard);
    input_state_set_mouse_present(mouse);
#if CONFIG_APP_LINK_SENDER
    chip_link_set_presence(mouse, keyboard);
#endif
}

/* ------------------------------------------------------------------- callbacks */

static void iface_event_cb(hid_host_device_handle_t dev, const hid_host_interface_event_t event,
                           void *arg)
{
    (void)arg;
    hid_host_dev_params_t params;
    if (hid_host_device_get_params(dev, &params) != ESP_OK) return;

    iface_t *iface = find_iface(dev);

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
        if (!iface) return;
        uint8_t data[128];
        size_t len = 0;
        if (hid_host_device_get_raw_input_report_data(dev, data, sizeof(data), &len) != ESP_OK) {
            return;
        }

        bool decoded = false;
        if (iface->use_generic) {
            decoded = handle_generic_report(iface, data, len);
        } else if (params.proto == HID_PROTOCOL_KEYBOARD) {
            handle_boot_keyboard(iface, data, len);
            decoded = true;
        } else if (params.proto == HID_PROTOCOL_MOUSE) {
            handle_boot_mouse(iface, data, len);
            decoded = true;
        } else {
            decoded = handle_generic_report(iface, data, len);
        }

        static int64_t last_log_us;
        const int64_t now = esp_timer_get_time();
        if (now - last_log_us > 1000000) {
            last_log_us = now;
            ESP_LOGI(TAG, "%s report len=%u [%02x %02x %02x %02x]",
                     decoded ? (iface->use_generic ? "HID*" :
                         (params.proto == HID_PROTOCOL_KEYBOARD ? "KBD" : "MOU")) : "HID?",
                     (unsigned)len, len > 0 ? data[0] : 0, len > 1 ? data[1] : 0,
                     len > 2 ? data[2] : 0, len > 3 ? data[3] : 0);
        }
        break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED: {
        const bool had_keyboard = iface && iface->has_keyboard;
        const bool had_mouse = iface && iface->has_mouse;
        ESP_LOGW(TAG, "HID disconnected (addr %u iface %u keyboard=%d mouse=%d)",
                 params.addr, params.iface_num, had_keyboard, had_mouse);
        free_iface(iface);

        if (had_keyboard) {
            if (count_keyboard_ifaces() == 0) input_state_set_keyboard_present(false);
            else publish_keyboard_aggregate();
        }
        if (had_mouse) {
            if (count_mouse_ifaces() == 0) input_state_set_mouse_present(false);
            else input_state_accum_mouse(aggregate_mouse_buttons(), 0, 0, 0);
        }
#if CONFIG_APP_LINK_SENDER
        chip_link_set_presence(count_mouse_ifaces() > 0, count_keyboard_ifaces() > 0);
#endif
        hid_host_device_close(dev);
        break;
    }

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "transfer error on addr %u iface %u", params.addr, params.iface_num);
        break;

    default:
        break;
    }
}

static void driver_event_cb(hid_host_device_handle_t dev, const hid_host_driver_event_t event,
                            void *arg)
{
    (void)arg;
    if (event != HID_HOST_DRIVER_EVENT_CONNECTED) return;

    hid_host_dev_params_t params;
    if (hid_host_device_get_params(dev, &params) != ESP_OK) return;

    ESP_LOGI(TAG, "HID connected: addr %u iface %u sub_class %u proto %u", params.addr,
             params.iface_num, params.sub_class, params.proto);

    const hid_host_device_config_t dev_cfg = {
        .callback = iface_event_cb,
        .callback_arg = NULL,
    };
    esp_err_t err = hid_host_device_open(dev, &dev_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_device_open failed: %s", esp_err_to_name(err));
        return;
    }

    iface_t *iface = alloc_iface(dev, params.proto);
    if (!iface) {
        ESP_LOGW(TAG, "interface table full (%d) - closing addr %u iface %u",
                 USB_HID_MAX_IFACES, params.addr, params.iface_num);
        hid_host_device_close(dev);
        return;
    }

    iface->has_keyboard = params.proto == HID_PROTOCOL_KEYBOARD;
    iface->has_mouse = params.proto == HID_PROTOCOL_MOUSE;

    size_t desc_len = 0;
    uint8_t *report_desc = hid_host_get_report_descriptor(dev, &desc_len);
    if (report_desc && desc_len &&
        hid_report_layout_parse(report_desc, desc_len, &iface->layout)) {
        iface->parsed_layout = true;
        iface->has_keyboard |= iface->layout.keyboard_count > 0;
        iface->has_mouse |= iface->layout.mouse_count > 0;
        ESP_LOGI(TAG, "  parsed report descriptor: %u B, keyboard reports=%u mouse reports=%u",
                 (unsigned)desc_len, iface->layout.keyboard_count, iface->layout.mouse_count);
    }

    if (!iface->has_keyboard && !iface->has_mouse) {
        ESP_LOGI(TAG, "  interface has no keyboard/mouse inputs - ignoring");
        free_iface(iface);
        hid_host_device_close(dev);
        return;
    }

    iface->use_generic = params.sub_class != HID_SUBCLASS_BOOT_INTERFACE;
    if (params.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
        err = hid_class_request_set_protocol(dev, HID_REPORT_PROTOCOL_BOOT);
        if (err != ESP_OK) {
            iface->use_generic = iface->parsed_layout;
            ESP_LOGW(TAG, "SET_PROTOCOL(boot) failed: %s - %s",
                     esp_err_to_name(err),
                     iface->use_generic ? "using report descriptor" : "boot fallback remains");
        }
    }

    err = hid_host_device_start(dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_device_start failed: %s", esp_err_to_name(err));
        free_iface(iface);
        hid_host_device_close(dev);
        return;
    }

    refresh_presence();
}

/* ------------------------------------------------------------------------ start */

static void usb_events_task(void *arg)
{
    (void)arg;
    while (true) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

esp_err_t usb_hid_host_start(void)
{
    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t err = usb_host_install(&host_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    if (xTaskCreate(usb_events_task, "usb_events", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const hid_host_driver_config_t hid_cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = tskNO_AFFINITY,
        .callback = driver_event_cb,
        .callback_arg = NULL,
    };
    err = hid_host_install(&hid_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "USB host up, waiting for keyboard/mouse HID interfaces");
#if CONFIG_USB_HOST_HUBS_SUPPORTED
    ESP_LOGI(TAG, "  external hubs: supported%s",
             CONFIG_USB_HOST_HUB_MULTI_LEVEL ? " (multi-level)" : " (single)");
#else
    ESP_LOGW(TAG, "  external hubs: NOT enabled - only one device can be attached directly");
#endif
    return ESP_OK;
}
