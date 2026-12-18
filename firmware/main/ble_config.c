#include "ble_config.h"

#include <string.h>

#include "ble_stack.h"
#include "bridge_profile.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "os/os_mbuf.h"
#include "sdkconfig.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_config";

/*
 * f3641400-00b0-4240-ba50-05ca45bf8abc  service
 * f3641401-...                           device/info
 * f3641402-...                           selected profile tuning
 * f3641403-...                           selected profile bindings
 * f3641404-...                           control commands
 * f3641405-...                           live telemetry
 *
 * BLE_UUID128_INIT takes the UUID bytes least-significant first.
 */
static ble_uuid128_t s_service_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x00, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_info_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x01, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_settings_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x02, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_bindings_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x03, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_control_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x04, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_telemetry_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x05, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_motion_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x06, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_variation_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x07, 0x14, 0x64, 0xf3);
static ble_uuid128_t s_radial_uuid = BLE_UUID128_INIT(
    0xbc, 0x8a, 0xbf, 0x45, 0xca, 0x05, 0x50, 0xba,
    0x40, 0x42, 0xb0, 0x00, 0x08, 0x14, 0x64, 0xf3);

enum {
    CTRL_SELECT_EDIT = 0x01,
    CTRL_ACTIVATE = 0x02,
    CTRL_SAVE_ALL = 0x03,
    CTRL_RESET_EDIT = 0x04,
    CTRL_RESET_ALL = 0x05,
};

#define INFO_LEN      20
#define SETTINGS_LEN  20
#define BINDINGS_LEN  15
#define MOTION_LEN    11
#define VARIATION_LEN  9
#define RADIAL_LEN      9
#define TELEMETRY_LEN 16

static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_telemetry_handle;
static bool s_telemetry_subscribed;
static bool s_dirty;
static uint8_t s_edit_profile = 1;

static ble_config_telemetry_t s_telemetry;
static portMUX_TYPE s_telemetry_mux = portMUX_INITIALIZER_UNLOCKED;

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int append_flat(struct os_mbuf *om, const void *data, uint16_t len)
{
    return os_mbuf_append(om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int copy_write(struct ble_gatt_access_ctxt *ctxt, uint8_t *out, uint16_t expected)
{
    const uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len != expected) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    if (os_mbuf_copydata(ctxt->om, 0, len, out) != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    return 0;
}

static void encode_info(uint8_t out[INFO_LEN])
{
    memset(out, 0, INFO_LEN);
    out[0] = BLE_CONFIG_PROTOCOL_VERSION;
    out[1] = BRIDGE_PROFILE_COUNT;
    out[2] = bridge_profile_active_index();
    out[3] = s_edit_profile;
    out[4] = (s_dirty ? 0x01u : 0u) | 0x02u; /* bit1: telemetry supported */
    out[5] = CONFIG_APP_BLE_CONFIG_TELEMETRY_HZ;
    put_u16(&out[6], BRIDGE_PROFILE_VERSION);

    const esp_app_desc_t *app = esp_app_get_description();
    if (app) {
        size_t n = strnlen(app->version, INFO_LEN - 8);
        memcpy(&out[8], app->version, n);
    }
}

static void encode_settings(uint8_t index, const bridge_profile_t *p,
                            uint8_t out[SETTINGS_LEN])
{
    memset(out, 0, SETTINGS_LEN);
    out[0] = index;
    out[1] = p->wasd_smoothing ? 0x01u : 0u;
    put_u16(&out[2], p->wasd_attack_ms);
    put_u16(&out[4], p->wasd_release_ms);
    out[6] = p->walk_percent;
    put_u16(&out[7], p->mouse_scale_div);
    put_u16(&out[9], p->mouse_smoothing_ms);
    out[11] = p->mouse_curve_strength;
    out[12] = p->ads_percent;
    put_u16(&out[13], p->ads_blend_ms);
    out[15] = p->wheel_up_button;
    out[16] = p->wheel_down_button;
    put_u16(&out[17], p->wheel_pulse_ms);
}

static esp_err_t decode_settings(const uint8_t in[SETTINGS_LEN])
{
    const uint8_t index = in[0];
    bridge_profile_t p;
    esp_err_t err = bridge_profile_get(index, &p);
    if (err != ESP_OK) {
        return err;
    }

    p.wasd_smoothing = (in[1] & 0x01u) != 0;
    p.wasd_attack_ms = get_u16(&in[2]);
    p.wasd_release_ms = get_u16(&in[4]);
    p.walk_percent = in[6];
    p.mouse_scale_div = get_u16(&in[7]);
    p.mouse_smoothing_ms = get_u16(&in[9]);
    p.mouse_curve_strength = in[11];
    p.ads_percent = in[12];
    p.ads_blend_ms = get_u16(&in[13]);
    p.wheel_up_button = in[15];
    p.wheel_down_button = in[16];
    p.wheel_pulse_ms = get_u16(&in[17]);

    err = bridge_profile_set(index, &p);
    if (err == ESP_OK) {
        s_edit_profile = index;
        s_dirty = true;
    }
    return err;
}

static void encode_bindings(uint8_t index, const bridge_profile_t *p,
                            uint8_t out[BINDINGS_LEN])
{
    out[0] = index;
    for (uint8_t i = 0; i < BRIDGE_BINDING_COUNT; i++) {
        out[i + 1] = p->bindings[i].target_button;
    }
}

static esp_err_t decode_bindings(const uint8_t in[BINDINGS_LEN])
{
    const uint8_t index = in[0];
    bridge_profile_t p;
    esp_err_t err = bridge_profile_get(index, &p);
    if (err != ESP_OK) {
        return err;
    }

    for (uint8_t i = 0; i < BRIDGE_BINDING_COUNT; i++) {
        p.bindings[i].target_button = in[i + 1];
    }

    err = bridge_profile_set(index, &p);
    if (err == ESP_OK) {
        s_edit_profile = index;
        s_dirty = true;
    }
    return err;
}

/* Motion tuning is separate from the original 20-byte settings characteristic,
 * preserving the old wire format for existing clients and ATT's default MTU. */
static void encode_motion(uint8_t index, const bridge_profile_t *p,
                          uint8_t out[MOTION_LEN])
{
    out[0] = index;
    out[1] = p->wasd_model;
    put_u16(&out[2], p->wasd_turn_ms);
    out[4] = p->wasd_ease_percent;
    put_u16(&out[5], p->wasd_rotation_dps);
    put_u16(&out[7], p->wasd_spring_response_ms);
    put_u16(&out[9], p->wasd_radial_speed_x100);
}

static esp_err_t decode_motion(const uint8_t in[MOTION_LEN])
{
    const uint8_t index = in[0];
    bridge_profile_t p;
    esp_err_t err = bridge_profile_get(index, &p);
    if (err != ESP_OK) return err;

    p.wasd_model = in[1];
    p.wasd_turn_ms = get_u16(&in[2]);
    p.wasd_ease_percent = in[4];
    p.wasd_rotation_dps = get_u16(&in[5]);
    p.wasd_spring_response_ms = get_u16(&in[7]);
    p.wasd_radial_speed_x100 = get_u16(&in[9]);

    err = bridge_profile_set(index, &p);
    if (err == ESP_OK) {
        s_edit_profile = index;
        s_dirty = true;
    }
    return err;
}

static int motion_access(uint16_t conn_handle, uint16_t attr_handle,
                         struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        bridge_profile_t p;
        if (bridge_profile_get(s_edit_profile, &p) != ESP_OK) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        uint8_t data[MOTION_LEN];
        encode_motion(s_edit_profile, &p, data);
        return append_flat(ctxt->om, data, sizeof(data));
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t data[MOTION_LEN];
        int rc = copy_write(ctxt, data, sizeof(data));
        if (rc != 0) return rc;
        return decode_motion(data) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static void encode_variation(uint8_t index, const bridge_profile_t *p,
                             uint8_t out[VARIATION_LEN])
{
    out[0] = index;
    put_u16(&out[1], p->wasd_opening_variation_x100);
    put_u16(&out[3], p->wasd_settle_ms);
    put_u16(&out[5], p->wasd_held_drift_x100);
    put_u16(&out[7], p->wasd_variation_pace_ms);
}

static esp_err_t decode_variation(const uint8_t in[VARIATION_LEN])
{
    const uint8_t index = in[0];
    bridge_profile_t p;
    esp_err_t err = bridge_profile_get(index, &p);
    if (err != ESP_OK) return err;

    p.wasd_opening_variation_x100 = get_u16(&in[1]);
    p.wasd_settle_ms = get_u16(&in[3]);
    p.wasd_held_drift_x100 = get_u16(&in[5]);
    p.wasd_variation_pace_ms = get_u16(&in[7]);

    err = bridge_profile_set(index, &p);
    if (err == ESP_OK) {
        s_edit_profile = index;
        s_dirty = true;
    }
    return err;
}

static int variation_access(uint16_t conn_handle, uint16_t attr_handle,
                            struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        bridge_profile_t p;
        if (bridge_profile_get(s_edit_profile, &p) != ESP_OK) return BLE_ATT_ERR_UNLIKELY;
        uint8_t data[VARIATION_LEN];
        encode_variation(s_edit_profile, &p, data);
        return append_flat(ctxt->om, data, sizeof(data));
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t data[VARIATION_LEN];
        int rc = copy_write(ctxt, data, sizeof(data));
        if (rc != 0) return rc;
        return decode_variation(data) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static void encode_radial(uint8_t index, const bridge_profile_t *p,
                          uint8_t out[RADIAL_LEN])
{
    out[0] = index;
    out[1] = p->wasd_normal_min_percent;
    out[2] = p->wasd_normal_max_percent;
    out[3] = p->wasd_walk_min_percent;
    out[4] = p->wasd_walk_max_percent;
    put_u16(&out[5], p->wasd_held_radius_drift_x100);
    put_u16(&out[7], p->wasd_radius_variation_pace_ms);
}

static esp_err_t decode_radial(const uint8_t in[RADIAL_LEN])
{
    const uint8_t index = in[0];
    bridge_profile_t p;
    esp_err_t err = bridge_profile_get(index, &p);
    if (err != ESP_OK) return err;

    p.wasd_normal_min_percent = in[1];
    p.wasd_normal_max_percent = in[2];
    p.wasd_walk_min_percent = in[3];
    p.wasd_walk_max_percent = in[4];
    p.wasd_held_radius_drift_x100 = get_u16(&in[5]);
    p.wasd_radius_variation_pace_ms = get_u16(&in[7]);

    err = bridge_profile_set(index, &p);
    if (err == ESP_OK) {
        s_edit_profile = index;
        s_dirty = true;
    }
    return err;
}

static int radial_access(uint16_t conn_handle, uint16_t attr_handle,
                         struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        bridge_profile_t p;
        if (bridge_profile_get(s_edit_profile, &p) != ESP_OK) return BLE_ATT_ERR_UNLIKELY;
        uint8_t data[RADIAL_LEN];
        encode_radial(s_edit_profile, &p, data);
        return append_flat(ctxt->om, data, sizeof(data));
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t data[RADIAL_LEN];
        int rc = copy_write(ctxt, data, sizeof(data));
        if (rc != 0) return rc;
        return decode_radial(data) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int info_access(uint16_t conn_handle, uint16_t attr_handle,
                       struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    uint8_t data[INFO_LEN];
    encode_info(data);
    return append_flat(ctxt->om, data, sizeof(data));
}

static int settings_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        bridge_profile_t p;
        if (bridge_profile_get(s_edit_profile, &p) != ESP_OK) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        uint8_t data[SETTINGS_LEN];
        encode_settings(s_edit_profile, &p, data);
        return append_flat(ctxt->om, data, sizeof(data));
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t data[SETTINGS_LEN];
        int rc = copy_write(ctxt, data, sizeof(data));
        if (rc != 0) {
            return rc;
        }
        return decode_settings(data) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static int bindings_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        bridge_profile_t p;
        if (bridge_profile_get(s_edit_profile, &p) != ESP_OK) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        uint8_t data[BINDINGS_LEN];
        encode_bindings(s_edit_profile, &p, data);
        return append_flat(ctxt->om, data, sizeof(data));
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t data[BINDINGS_LEN];
        int rc = copy_write(ctxt, data, sizeof(data));
        if (rc != 0) {
            return rc;
        }
        return decode_bindings(data) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static int control_access(uint16_t conn_handle, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    uint8_t data[2] = {0};
    const uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len < 1 || len > sizeof(data) ||
        os_mbuf_copydata(ctxt->om, 0, len, data) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    esp_err_t err = ESP_OK;
    switch (data[0]) {
    case CTRL_SELECT_EDIT:
        if (len != 2 || data[1] >= BRIDGE_PROFILE_COUNT) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        s_edit_profile = data[1];
        break;

    case CTRL_ACTIVATE:
        if (len != 2 || data[1] >= BRIDGE_PROFILE_COUNT) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        err = bridge_profile_set_active(data[1]);
        if (err == ESP_OK) {
            s_edit_profile = data[1];
        }
        break;

    case CTRL_SAVE_ALL:
        err = bridge_profiles_save();
        if (err == ESP_OK) {
            s_dirty = false;
            ESP_LOGI(TAG, "profiles saved to NVS");
        }
        break;

    case CTRL_RESET_EDIT:
        err = bridge_profile_reset(s_edit_profile);
        if (err == ESP_OK) {
            err = bridge_profiles_save();
        }
        if (err == ESP_OK) {
            s_dirty = false;
            ESP_LOGI(TAG, "profile %u reset to firmware defaults", (unsigned)s_edit_profile);
        }
        break;

    case CTRL_RESET_ALL:
        err = bridge_profiles_reset_all();
        if (err == ESP_OK) {
            err = bridge_profiles_save();
        }
        if (err == ESP_OK) {
            s_edit_profile = bridge_profile_active_index();
            s_dirty = false;
            ESP_LOGI(TAG, "all profiles reset to firmware defaults");
        }
        break;

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }

    return err == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static void telemetry_snapshot(ble_config_telemetry_t *out)
{
    taskENTER_CRITICAL(&s_telemetry_mux);
    *out = s_telemetry;
    taskEXIT_CRITICAL(&s_telemetry_mux);
}

static void encode_telemetry(uint8_t out[TELEMETRY_LEN])
{
    ble_config_telemetry_t t;
    telemetry_snapshot(&t);

    memset(out, 0, TELEMETRY_LEN);
    out[0] = BLE_CONFIG_PROTOCOL_VERSION;
    out[1] = bridge_profile_active_index();
    out[2] = (uint8_t)t.lx;
    out[3] = (uint8_t)t.ly;
    out[4] = (uint8_t)t.rx;
    out[5] = (uint8_t)t.ry;
    put_u16(&out[6], (uint16_t)t.raw_dx);
    put_u16(&out[8], (uint16_t)t.raw_dy);
    put_u16(&out[10], (uint16_t)t.ema_x);
    put_u16(&out[12], (uint16_t)t.ema_y);
    out[14] = t.ads_percent;
    out[15] = (t.saturated ? 0x01u : 0u) | (t.passthrough ? 0x02u : 0u);
}

static int telemetry_access(uint16_t conn_handle, uint16_t attr_handle,
                            struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    uint8_t data[TELEMETRY_LEN];
    encode_telemetry(data);
    return append_flat(ctxt->om, data, sizeof(data));
}

static const struct ble_gatt_svc_def s_config_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_info_uuid.u,
                .access_cb = info_access,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                .uuid = &s_settings_uuid.u,
                .access_cb = settings_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_bindings_uuid.u,
                .access_cb = bindings_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_control_uuid.u,
                .access_cb = control_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_motion_uuid.u,
                .access_cb = motion_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_variation_uuid.u,
                .access_cb = variation_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_radial_uuid.u,
                .access_cb = radial_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &s_telemetry_uuid.u,
                .access_cb = telemetry_access,
                .val_handle = &s_telemetry_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {0},
        },
    },
    {0},
};

static int gap_event(struct ble_gap_event *event, void *arg);

static esp_err_t start_advertising(void)
{
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        return ESP_OK;
    }

    struct ble_hs_adv_fields adv = {0};
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids128 = &s_service_uuid;
    adv.num_uuids128 = 1;
    adv.uuids128_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&adv);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields: rc=%d", rc);
        return ESP_FAIL;
    }

    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields rsp = {0};
    rsp.name = (uint8_t *)name;
    rsp.name_len = strlen(name);
    rsp.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_rsp_set_fields: rc=%d", rc);
        return ESP_FAIL;
    }

    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    rc = ble_gap_adv_start(ble_stack_own_addr_type(), NULL, BLE_HS_FOREVER,
                           &params, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "ble_gap_adv_start: rc=%d", rc);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "advertising settings service as '%s'", name);
    return ESP_OK;
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "config connection failed: status=%d", event->connect.status);
            start_advertising();
            return 0;
        }
        s_conn_handle = event->connect.conn_handle;
        s_edit_profile = bridge_profile_active_index();
        s_telemetry_subscribed = false;
        ESP_LOGI(TAG, "configuration app connected, handle=%u", s_conn_handle);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "configuration app disconnected, reason=%d", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_telemetry_subscribed = false;
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_telemetry_handle) {
            s_telemetry_subscribed = event->subscribe.cur_notify;
            ESP_LOGI(TAG, "telemetry notifications %s",
                     s_telemetry_subscribed ? "enabled" : "disabled");
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "configuration MTU=%u", event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

static void config_task(void *arg)
{
    (void)arg;
    if (!ble_stack_wait_synced(portMAX_DELAY)) {
        vTaskDelete(NULL);
        return;
    }

    if (start_advertising() != ESP_OK) {
        ESP_LOGE(TAG, "cannot start configuration advertising");
    }

    uint32_t hz = CONFIG_APP_BLE_CONFIG_TELEMETRY_HZ;
    if (hz < 1) {
        hz = 1;
    }
    TickType_t period = pdMS_TO_TICKS(1000 / hz);
    if (period < 1) {
        period = 1;
    }

    while (true) {
        vTaskDelay(period);
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE ||
            !s_telemetry_subscribed ||
            s_telemetry_handle == 0) {
            continue;
        }

        uint8_t data[TELEMETRY_LEN];
        encode_telemetry(data);
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, sizeof(data));
        if (!om) {
            continue;
        }

        int rc = ble_gatts_notify_custom(s_conn_handle, s_telemetry_handle, om);
        if (rc != 0 && rc != BLE_HS_ENOTCONN) {
            ESP_LOGD(TAG, "telemetry notify rc=%d", rc);
        }
    }
}

esp_err_t ble_config_start(void)
{
    int rc = ble_svc_gap_device_name_set(CONFIG_APP_BLE_CONFIG_DEVICE_NAME);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_svc_gap_device_name_set: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_count_cfg(s_config_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg: rc=%d", rc);
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(s_config_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs: rc=%d", rc);
        return ESP_FAIL;
    }

    s_edit_profile = bridge_profile_active_index();
    if (xTaskCreate(config_task, "ble_config", 4096, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "BLE configuration service registered (protocol %d, telemetry %d Hz)",
             BLE_CONFIG_PROTOCOL_VERSION, CONFIG_APP_BLE_CONFIG_TELEMETRY_HZ);
    return ESP_OK;
}

void ble_config_set_telemetry(const ble_config_telemetry_t *telemetry)
{
    if (!telemetry) {
        return;
    }
    taskENTER_CRITICAL(&s_telemetry_mux);
    s_telemetry = *telemetry;
    taskEXIT_CRITICAL(&s_telemetry_mux);
}

bool ble_config_is_connected(void)
{
    return s_conn_handle != BLE_HS_CONN_HANDLE_NONE;
}
