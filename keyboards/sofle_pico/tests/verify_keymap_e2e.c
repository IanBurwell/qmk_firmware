#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

// Mock QMK environment & include real QMK keycodes.h and sofle_pico/config.h
#define PROGMEM
#define pgm_read_byte(addr) (*(const uint8_t *)(addr))
#define pgm_read_word(addr) (*(const uint16_t *)(addr))

#define MATRIX_ROWS 10
#define MATRIX_COLS 6
#define NUM_ENCODERS 2
#define NUM_DIRECTIONS 2
#define ENCODER_ENABLE
#define ENCODER_MAP_ENABLE
#define VIA_ENABLE
#define RAW_ENABLE
#define OS_DETECTION_ENABLE
#define RGB_MATRIX_ENABLE
#define RGB_MATRIX_MAXIMUM_BRIGHTNESS 180
#define RGB_MATRIX_DEFAULT_MODE RGB_MATRIX_SOLID_COLOR
#define RGB_MATRIX_DEFAULT_HUE 32
#define RGB_MATRIX_DEFAULT_SAT 20
#define RGB_MATRIX_DEFAULT_VAL 255
#define ENABLE_RGB_MATRIX_GRADIENT_UP_DOWN
#define ENABLE_RGB_MATRIX_GRADIENT_UP_DOWN_VAL
#define ENABLE_RGB_MATRIX_RAINBOW_MOVING_CHEVRON
#define OLED_ENABLE
#define OLED_TRANSPORT_I2C
#define OLED_DISPLAY_ADDRESS 0x3C
#define OLED_I2C_TIMEOUT 100
#define OLED_MATRIX_SIZE 1024
#define RAW_EPSIZE 32
typedef int16_t i2c_status_t;
#define I2C_STATUS_SUCCESS (0)

#define GP24 24
#define GP25 25

#include "keyboards/sofle_pico/config.h"
#include "quantum/quantum_keycodes.h"
#include "quantum/modifiers.h"
#include "tmk_core/protocol/usb_device_state.h"
#include "quantum/os_detection.h"

#define SOFLE_USB_RECOVERY_TEST 1
#define SPLIT_USB_DETECT 1

#define ENCODER_CCW_CW(ccw, cw) { (cw), (ccw) }

#define LAYOUT(k0A, k0B, k0C, k0D, k0E, k0F, k5F, k5E, k5D, k5C, k5B, k5A, k1A, k1B, k1C, k1D, k1E, k1F, k6F, k6E, k6D, k6C, k6B, k6A, k2A, k2B, k2C, k2D, k2E, k2F, k7F, k7E, k7D, k7C, k7B, k7A, k3A, k3B, k3C, k3D, k3E, k3F, k4F, k9F, k8F, k8E, k8D, k8C, k8B, k8A, k4A, k4B, k4C, k4D, k4E, k9E, k9D, k9C, k9B, k9A) { \
    { k0A, k0B, k0C, k0D, k0E, k0F }, \
    { k1A, k1B, k1C, k1D, k1E, k1F }, \
    { k2A, k2B, k2C, k2D, k2E, k2F }, \
    { k3A, k3B, k3C, k3D, k3E, k3F }, \
    { k4A, k4B, k4C, k4D, k4E, k4F }, \
    { k5A, k5B, k5C, k5D, k5E, k5F }, \
    { k6A, k6B, k6C, k6D, k6E, k6F }, \
    { k7A, k7B, k7C, k7D, k7E, k7F }, \
    { k8A, k8B, k8C, k8D, k8E, k8F }, \
    { k9A, k9B, k9C, k9D, k9E, k9F } \
}

typedef uint32_t layer_state_t;
typedef struct {
    bool caps_lock;
} led_t;
typedef struct {
    uint8_t h;
    uint8_t s;
    uint8_t v;
} hsv_t;
typedef struct {
    uint8_t enable;
    uint8_t mode;
    hsv_t   hsv;
    uint8_t speed;
    uint8_t flags;
} rgb_config_t;
typedef struct {
    bool pressed;
} keyevent_t;
typedef struct {
    keyevent_t event;
} keyrecord_t;

enum {
    RGB_MATRIX_NONE = 0,
    RGB_MATRIX_SOLID_COLOR = 1,
    RGB_MATRIX_GRADIENT_UP_DOWN = 2,
    RGB_MATRIX_GRADIENT_UP_DOWN_VAL = 3,
    RGB_MATRIX_RAINBOW_MOVING_CHEVRON = 4,
    RGB_MATRIX_EFFECT_MAX = 5
};

typedef void (*slave_callback_t)(uint8_t in_buflen, const void *in_data, uint8_t out_buflen, void *out_data);
enum { USR_BTN_SYNC = 1, SETTINGS_SYNC = 2 };

// Simulated QMK state
static layer_state_t layer_state = 0;
static layer_state_t default_layer_state = 1;
static uint8_t sim_mods = 0;
static bool sim_caps = false;
static bool sim_is_master = true;
static bool sim_is_left = true;
static bool sim_transport_connected = true;
static uint32_t sim_timer = 100;
static uint32_t sim_last_input_time = 0;
static uint32_t sim_activity_triggers = 0;
static bool sim_oled_is_on = true;
static uint8_t sim_oled_brightness = 255;
static uint32_t sim_oled_brightness_calls = 0;
static uint32_t sim_i2c_tx_count = 0;
static uint16_t sim_i2c_last_len = 0;
static uint8_t sim_i2c_last_buf[32] = {0};
static bool sim_oled_hw_panel_on = false;
static uint32_t sim_oled_render_dirty_all_calls = 0;
static bool sim_oled_panel_on_during_last_flush = true;
static bool sim_rgb_suspended = false;
static uint8_t sim_oled_hw_fb[OLED_MATRIX_SIZE];
static slave_callback_t registered_rpc_cb = NULL;
static slave_callback_t registered_settings_rpc_cb = NULL;
static uint8_t sim_matrix[MATRIX_ROWS] = {0};

static rgb_config_t rgb_matrix_config = {1, 1, {32, 20, 255}, 128, 255};
static uint32_t g_rgb_timer = 12345;
static uint8_t last_raw_hid_tx[RAW_EPSIZE];
static uint32_t raw_hid_tx_count = 0;
static uint32_t sim_reset_keyboard_calls = 0;
static uint32_t sim_mcu_reset_calls = 0;
static bool sim_eeconfig_enabled = true;
static uint32_t sim_usb_disconnect_calls = 0;
static uint32_t sim_wait_ms_calls = 0;
static int sim_usb_connect_on_poll = -1; // >=0 means usb_connected_state() turns true after N polls
static bool sim_master_btn_pressed = false;
static bool sim_slave_btn_pressed = false;
static bool sim_usb_suspended = false;
static bool sim_usb_active = true;
static bool sim_usb_remote_wakeup = false;
static uint32_t sim_sof_armed_count = 0;
static uint32_t sim_usb_restart_count = 0;
static uint32_t sim_raw_out_rearm_count = 0;
static uint32_t sim_rgb_ee_flushes = 0;
static bool sim_wdt_enabled = false;
static uint32_t sim_wdt_enable_count = 0;
static uint32_t sim_wdt_feed_count = 0;
static uint32_t sim_wdt_disable_count = 0;
static os_variant_t sim_detected_os = OS_WINDOWS;
static char sim_typed_buf[512] = {0};
static size_t sim_typed_len = 0;
static uint8_t sim_taps[32] = {0};
static size_t sim_tap_count = 0;
static uint16_t sim_taps16[16] = {0};
static size_t sim_tap16_count = 0;
static uint32_t sim_mods_cleared_count = 0;

#define USB_STATE_IS_SUSPENDED() (sim_usb_suspended)
#define USB_STATE_IS_ACTIVE() (sim_usb_active)
#define USB_REMOTE_WAKEUP_ENABLED() (sim_usb_remote_wakeup)

static void sofle_wdt_enable(void) {
    sim_wdt_enabled = true;
    sim_wdt_enable_count++;
}

static void sofle_wdt_feed(void) {
    if (sim_wdt_enabled) {
        sim_wdt_feed_count++;
    }
}

static void sofle_wdt_disable(void) {
    if (sim_wdt_enabled) {
        sim_wdt_enabled = false;
        sim_wdt_disable_count++;
    }
}

static void sofle_usb_arm_sof_wakeup(void) {
    if (sim_usb_suspended) {
        sim_sof_armed_count++;
    }
}

static void sofle_usb_restart(void) {
    sim_usb_restart_count++;
    sim_usb_suspended = false;
    sim_usb_active = false;
}

static void sofle_usb_rearm_raw_out(void) {
    sim_raw_out_rearm_count++;
}

static void reset_keyboard(void) {
    sim_reset_keyboard_calls++;
}

static void mcu_reset(void) {
    sim_mcu_reset_calls++;
}

static bool eeconfig_is_enabled(void) {
    return sim_eeconfig_enabled;
}

static bool usb_connected_state(void) {
    if (sim_usb_connect_on_poll > 0) {
        sim_usb_connect_on_poll--;
        return false;
    }
    if (sim_usb_connect_on_poll == 0) {
        sim_usb_active = true;
        sim_usb_connect_on_poll = -1;
    }
    return sim_usb_active;
}

static void usb_disconnect(void) {
    sim_usb_disconnect_calls++;
    sim_usb_active = false;
}

static void wait_ms(uint16_t ms) {
    sim_timer += ms;
    sim_wait_ms_calls++;
}

static uint8_t matrix_get_row(uint8_t row) {
    assert(row < MATRIX_ROWS);
    return sim_matrix[row];
}

// Simulated VIA dynamic EEPROM keymap
static uint16_t via_eeprom_keymap[4][MATRIX_ROWS][MATRIX_COLS];
static uint16_t via_eeprom_encoders[4][NUM_ENCODERS][NUM_DIRECTIONS];
static uint8_t via_custom_eeprom[VIA_EEPROM_CUSTOM_CONFIG_SIZE] = {0};
static uint8_t sim_user_ee[EECONFIG_USER_DATA_SIZE] = {0};
static bool sim_user_ee_valid = false;
static uint32_t sim_user_ee_writes = 0;
static int dynamic_keymap_reset_calls = 0;

static bool eeconfig_is_user_datablock_valid(void) {
    return sim_user_ee_valid;
}
static uint32_t eeconfig_read_user_datablock(void *data, uint32_t offset, uint32_t length) {
    assert(offset + length <= EECONFIG_USER_DATA_SIZE);
    if (!sim_user_ee_valid) {
        memset(data, 0, length);
        return length;
    }
    memcpy(data, sim_user_ee + offset, length);
    return length;
}
static uint32_t eeconfig_update_user_datablock(const void *data, uint32_t offset, uint32_t length) {
    assert(offset + length <= EECONFIG_USER_DATA_SIZE);
    sim_user_ee_valid = true;
    memcpy(sim_user_ee + offset, data, length);
    sim_user_ee_writes++;
    return length;
}

static uint8_t get_highest_layer(layer_state_t state) {
    for (int8_t l = 31; l >= 0; l--) {
        if (state & ((layer_state_t)1 << l)) return (uint8_t)l;
    }
    return 0;
}
static layer_state_t layer_state_set_user(layer_state_t state);
static bool layer_state_is(uint8_t l) { return (layer_state & ((layer_state_t)1 << l)) != 0; }
static void layer_on(uint8_t l) {
    layer_state |= ((layer_state_t)1 << l);
    layer_state = layer_state_set_user(layer_state);
}
static void layer_off(uint8_t l) {
    layer_state &= ~((layer_state_t)1 << l);
    layer_state = layer_state_set_user(layer_state);
}
static void update_tri_layer(uint8_t l1, uint8_t l2, uint8_t l3) {
    if (layer_state_is(l1) && layer_state_is(l2)) {
        layer_on(l3);
    } else {
        layer_off(l3);
    }
}

static uint8_t get_mods(void) { return sim_mods; }
static uint8_t get_weak_mods(void) { return 0; }
static uint8_t get_oneshot_mods(void) { return 0; }
static void clear_mods(void) { sim_mods = 0; sim_mods_cleared_count++; }
static void clear_weak_mods(void) {}
static void clear_oneshot_mods(void) {}
static void send_keyboard_report(void) {}
os_variant_t detected_host_os(void) { return sim_detected_os; }
static void tap_code(uint8_t code) {
    if (sim_tap_count < sizeof(sim_taps) / sizeof(sim_taps[0])) {
        sim_taps[sim_tap_count++] = code;
    }
    if (code == KC_CAPS) {
        sim_caps = !sim_caps;
    }
}
static void tap_code16(uint16_t code) {
    if (sim_tap16_count < sizeof(sim_taps16) / sizeof(sim_taps16[0])) {
        sim_taps16[sim_tap16_count++] = code;
    }
}
static void send_char(char ch) {
    if (sim_typed_len + 1 < sizeof(sim_typed_buf)) {
        sim_typed_buf[sim_typed_len++] = ch;
        sim_typed_buf[sim_typed_len] = '\0';
    }
}
static void reset_host_setup_capture(void) {
    memset(sim_typed_buf, 0, sizeof(sim_typed_buf));
    sim_typed_len = 0;
    sim_tap_count = 0;
    sim_tap16_count = 0;
    sim_mods_cleared_count = 0;
}
static led_t host_keyboard_led_state(void) { led_t l = { sim_caps }; return l; }
static bool is_keyboard_master(void) { return sim_is_master; }
static bool is_keyboard_left(void) { return sim_is_left; }
static bool is_transport_connected(void) { return sim_transport_connected; }

static bool sim_in_slave_rpc = false;
static bool sim_usr_led = false;
static void gpio_set_pin_output(int p) { (void)p; }
static void gpio_set_pin_input_high(int p) { (void)p; }
__attribute__((unused)) static void gpio_write_pin_high(int p) {
    if (p == GP25) sim_usr_led = true;
}
static void gpio_write_pin(int p, bool v) {
    if (p == GP25) sim_usr_led = v;
}
static bool gpio_read_pin(int p) {
    if (p == GP24) {
        return sim_in_slave_rpc ? !sim_slave_btn_pressed : !sim_master_btn_pressed;
    }
    return true;
}

static uint16_t timer_read(void) { return (uint16_t)sim_timer; }
static uint16_t timer_elapsed(uint16_t last) { return (uint16_t)((uint16_t)sim_timer - last); }
static uint32_t timer_read32(void) { return sim_timer; }
static uint32_t timer_elapsed32(uint32_t last) { return sim_timer - last; }
static uint32_t sync_timer_read32(void) { return sim_timer; }
static uint32_t last_encoder_activity_time(void) { return 0; }
static uint32_t last_pointing_device_activity_time(void) { return 0; }
static void set_activity_timestamps(uint32_t mat, uint32_t enc, uint32_t pd) {
    (void)enc;
    (void)pd;
    sim_last_input_time = mat;
    sim_activity_triggers++;
}
static uint32_t last_input_activity_elapsed(void) {
    return sim_timer - sim_last_input_time;
}

static void eeconfig_update_rgb_matrix_default(void) {
    rgb_matrix_config.enable = 1;
    rgb_matrix_config.mode = RGB_MATRIX_SOLID_COLOR;
    rgb_matrix_config.hsv = (hsv_t){32, 20, 255};
    rgb_matrix_config.speed = 128;
    rgb_matrix_config.flags = 255;
}
static void rgb_matrix_set_suspend_state(bool state) { sim_rgb_suspended = state; }
static bool rgb_matrix_get_suspend_state(void) { return sim_rgb_suspended; }
static void eeconfig_force_flush_rgb_matrix(void) {
    sim_rgb_ee_flushes++;
}
static uint8_t rgb_matrix_is_enabled(void) { return rgb_matrix_config.enable; }
__attribute__((unused)) static void rgb_matrix_enable(void) { rgb_matrix_config.enable = 1; }
__attribute__((unused)) static void rgb_matrix_disable(void) { rgb_matrix_config.enable = 0; }
static void rgb_matrix_enable_noeeprom(void) { rgb_matrix_config.enable = 1; }
static void rgb_matrix_disable_noeeprom(void) { rgb_matrix_config.enable = 0; }
static uint8_t rgb_matrix_get_mode(void) { return rgb_matrix_config.mode; }
static void rgb_matrix_mode(uint8_t m) { if (rgb_matrix_config.enable) rgb_matrix_config.mode = m; }
static void rgb_matrix_mode_noeeprom(uint8_t m) { if (rgb_matrix_config.enable) rgb_matrix_config.mode = m; }
__attribute__((unused)) static void rgb_matrix_step(void) {
    if (!rgb_matrix_config.enable) return;
    rgb_matrix_config.mode++;
    if (rgb_matrix_config.mode >= RGB_MATRIX_EFFECT_MAX) rgb_matrix_config.mode = 1;
}
static hsv_t rgb_matrix_get_hsv(void) { return rgb_matrix_config.hsv; }
static void rgb_matrix_sethsv(uint16_t h, uint8_t s, uint8_t v) {
    if (!rgb_matrix_config.enable) return;
    rgb_matrix_config.hsv = (hsv_t){(uint8_t)h, s, v > RGB_MATRIX_MAXIMUM_BRIGHTNESS ? RGB_MATRIX_MAXIMUM_BRIGHTNESS : v};
}
static void rgb_matrix_sethsv_noeeprom(uint16_t h, uint8_t s, uint8_t v) {
    if (!rgb_matrix_config.enable) return;
    rgb_matrix_config.hsv = (hsv_t){(uint8_t)h, s, v > RGB_MATRIX_MAXIMUM_BRIGHTNESS ? RGB_MATRIX_MAXIMUM_BRIGHTNESS : v};
}
static uint8_t rgb_matrix_get_speed(void) { return rgb_matrix_config.speed; }
static void rgb_matrix_set_speed(uint8_t s) { rgb_matrix_config.speed = s; }
static void rgb_matrix_set_speed_noeeprom(uint8_t s) { rgb_matrix_config.speed = s; }

static void raw_hid_send(uint8_t *data, uint8_t length) {
    assert(length == RAW_EPSIZE);
    memcpy(last_raw_hid_tx, data, length);
    raw_hid_tx_count++;
}

static i2c_status_t i2c_transmit(uint8_t address, const uint8_t *data, uint16_t length, uint16_t timeout) {
    (void)timeout;
    assert(address == (OLED_DISPLAY_ADDRESS << 1));
    sim_i2c_tx_count++;
    sim_i2c_last_len = length;
    memset(sim_i2c_last_buf, 0, sizeof(sim_i2c_last_buf));
    if (data != NULL && length > 0U) {
        uint16_t copy_len = (length < sizeof(sim_i2c_last_buf)) ? length : (uint16_t)sizeof(sim_i2c_last_buf);
        memcpy(sim_i2c_last_buf, data, copy_len);
        if (data[0] == 0x00U && length >= 2U) {
            uint8_t last_cmd = data[length - 1U];
            if (last_cmd == 0xAFU && (length == 2U || data[length - 2U] == 0x2EU)) {
                sim_oled_hw_panel_on = true;
            } else if (last_cmd == 0xAEU && length == 2U) {
                sim_oled_hw_panel_on = false;
            }
        }
    }
    return I2C_STATUS_SUCCESS;
}

bool oled_send_cmd(const uint8_t *data, uint16_t size);
static bool oled_on(void) {
    static const uint8_t display_on[] = {0x00, 0xAF};
    if (!sim_oled_is_on) {
        if (!oled_send_cmd(display_on, sizeof(display_on))) {
            return sim_oled_is_on;
        }
        sim_oled_is_on = true;
    }
    return sim_oled_is_on;
}
static bool oled_off(void) {
    static const uint8_t display_off[] = {0x00, 0xAE};
    if (sim_oled_is_on) {
        if (!oled_send_cmd(display_off, sizeof(display_off))) {
            return sim_oled_is_on;
        }
        sim_oled_is_on = false;
    }
    return !sim_oled_is_on;
}
static void oled_render_dirty(bool all) {
    oled_on();
    if (all) {
        sim_oled_render_dirty_all_calls++;
        sim_oled_panel_on_during_last_flush = sim_oled_hw_panel_on;
    }
}
static bool is_oled_on(void) { return sim_oled_is_on; }
static uint8_t oled_set_brightness(uint8_t level) {
    sim_oled_brightness = level;
    sim_oled_brightness_calls++;
    return sim_oled_brightness;
}
static void oled_set_cursor(uint8_t c, uint8_t l) { (void)c; (void)l; }
static void oled_write_raw(const char *data, uint16_t size) {
    assert(size == OLED_MATRIX_SIZE);
    memcpy(sim_oled_hw_fb, data, size);
}

static void transaction_register_rpc(int id, slave_callback_t cb) {
    if (id == USR_BTN_SYNC) {
        registered_rpc_cb = cb;
    } else if (id == SETTINGS_SYNC) {
        registered_settings_rpc_cb = cb;
    } else {
        assert(0);
    }
}

static bool transaction_rpc_exec(int id, uint8_t in_len, const void *in_data, uint8_t out_len, void *out_data) {
    assert(in_len <= RPC_M2S_BUFFER_SIZE);
    if (id == USR_BTN_SYNC) {
        if (registered_rpc_cb) {
            sim_in_slave_rpc = true;
            registered_rpc_cb(in_len, in_data, out_len, out_data);
            sim_in_slave_rpc = false;
        }
        return true;
    }
    if (id == SETTINGS_SYNC) {
        if (registered_settings_rpc_cb) {
            sim_in_slave_rpc = true;
            registered_settings_rpc_cb(in_len, in_data, out_len, out_data);
            sim_in_slave_rpc = false;
        }
        return true;
    }
    assert(0);
    return false;
}

static void via_read_custom_config(void *buf, uint8_t offset, uint8_t len) {
    assert(offset + len <= VIA_EEPROM_CUSTOM_CONFIG_SIZE);
    memcpy(buf, via_custom_eeprom + offset, len);
}

static void via_update_custom_config(const void *buf, uint8_t offset, uint8_t len) {
    assert(offset + len <= VIA_EEPROM_CUSTOM_CONFIG_SIZE);
    memcpy(via_custom_eeprom + offset, buf, len);
}

static uint8_t keymap_layer_count_raw(void);
static uint8_t keymap_layer_count(void);
static uint16_t keycode_at_keymap_location_raw(uint8_t l, uint8_t r, uint8_t c);
static uint16_t keycode_at_keymap_location(uint8_t l, uint8_t r, uint8_t c);
static uint8_t encodermap_layer_count(void);
static uint16_t keycode_at_encodermap_location_raw(uint8_t l, uint8_t e, bool cw);
static uint16_t keycode_at_encodermap_location(uint8_t l, uint8_t e, bool cw);
static void dynamic_keymap_reset(void);

#define QMK_KEYBOARD_H "/dev/null"
#pragma GCC diagnostic push
#include "keyboards/sofle_pico/keymaps/default/keymap.c"
#pragma GCC diagnostic pop

static uint8_t keymap_layer_count_raw(void) { return 4; }
static uint8_t keymap_layer_count(void) { return 4; }
static uint8_t encodermap_layer_count(void) { return 4; }

static uint16_t keycode_at_keymap_location_raw(uint8_t l, uint8_t r, uint8_t c) {
    return keymaps[l][r][c];
}
static uint16_t keycode_at_keymap_location(uint8_t l, uint8_t r, uint8_t c) {
    return via_eeprom_keymap[l][r][c];
}
static uint16_t keycode_at_encodermap_location_raw(uint8_t l, uint8_t e, bool cw) {
    return encoder_map[l][e][cw ? 0 : 1];
}
static uint16_t keycode_at_encodermap_location(uint8_t l, uint8_t e, bool cw) {
    return via_eeprom_encoders[l][e][cw ? 0 : 1];
}

static void dynamic_keymap_reset(void) {
    dynamic_keymap_reset_calls++;
    memcpy(via_eeprom_keymap, keymaps, sizeof(keymaps));
    memcpy(via_eeprom_encoders, encoder_map, sizeof(encoder_map));
}

static void dump_fb(const char *path, const uint8_t *fb) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    fwrite(fb, 1, OLED_MATRIX_SIZE, f);
    fclose(f);
}

static void dump_fb_in(const char *dir, const char *filename, const uint8_t *fb) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);
    dump_fb(path, fb);
}

int main(int argc, char **argv) {
    const char *out_dir = (argc > 1 && argv[1][0] != '\0') ? argv[1] : "keyboards/sofle_pico/tests/out";
    // 1. Check RPC packet size vs RPC_M2S_BUFFER_SIZE
    printf("sizeof(slave_sync_hdr_t)    = %zu\n", sizeof(slave_sync_hdr_t));
    printf("sizeof(slave_sync_packet_t) = %zu (RPC_M2S_BUFFER_SIZE = %d)\n",
           sizeof(slave_sync_packet_t), RPC_M2S_BUFFER_SIZE);
    assert(sizeof(slave_sync_packet_t) <= RPC_M2S_BUFFER_SIZE);

    // 2. Test Left stale RGB mode recovery (> RGB_MATRIX_EFFECT_MAX) + FNV-1a flash hash check
    rgb_matrix_config.mode = 16;
    rgb_matrix_config.flags = 0;
    sim_is_master = true;
    sim_is_left = true;
    keyboard_post_init_user();
    assert(dynamic_keymap_reset_calls == 1);
    assert(rgb_matrix_config.mode == RGB_MATRIX_SOLID_COLOR);
    assert(rgb_matrix_config.flags == 255);

    via_eeprom_keymap[0][1][1] = KC_F12;
    keyboard_post_init_user();
    assert(dynamic_keymap_reset_calls == 1);
    assert(via_eeprom_keymap[0][1][1] == KC_F12);
    dynamic_keymap_reset();

    // 2b. Verify boot-time OLED blanking until first full frame is flushed
    assert(oled_boot_blank == true);
    assert(sim_oled_hw_panel_on == false);
    {
        static const uint8_t display_setup2[] = {0x00, 0xDA, 0x12, 0x81, 0xFF, 0xD9, 0xF1, 0xDB, 0x20, 0xA4, 0xA6, 0x2E, 0xAF};
        static const uint8_t cmd_on[]         = {0x00, 0xAF};
        static const uint8_t cmd_contrast[]   = {0x00, 0x81, 0xAF};
        static const uint8_t cmd_off[]        = {0x00, 0xAE};

        uint32_t i2c_before = sim_i2c_tx_count;
        assert(oled_send_cmd(display_setup2, sizeof(display_setup2)));
        assert(sim_i2c_tx_count == i2c_before + 1U);
        assert(sim_i2c_last_len == sizeof(display_setup2) - 1U);
        assert(sim_i2c_last_buf[sim_i2c_last_len - 1U] == 0x2EU);
        assert(sim_oled_hw_panel_on == false);

        i2c_before = sim_i2c_tx_count;
        assert(oled_send_cmd(cmd_on, sizeof(cmd_on)));
        assert(sim_i2c_tx_count == i2c_before);
        assert(sim_oled_hw_panel_on == false);

        i2c_before = sim_i2c_tx_count;
        assert(oled_send_cmd(cmd_contrast, sizeof(cmd_contrast)));
        assert(sim_i2c_tx_count == i2c_before + 1U);
        assert(sim_i2c_last_len == 3U && sim_i2c_last_buf[2] == 0xAFU);
        assert(sim_oled_hw_panel_on == false);

        i2c_before = sim_i2c_tx_count;
        assert(oled_send_cmd(cmd_off, sizeof(cmd_off)));
        assert(sim_i2c_tx_count == i2c_before + 1U);
        assert(sim_i2c_last_len == 2U && sim_i2c_last_buf[1] == 0xAEU);
        assert(sim_oled_hw_panel_on == false);

        // Stay blank while lights_disabled == true
        lights_disabled = true;
        oled_task_user();
        assert(oled_boot_blank == true);
        assert(sim_oled_hw_panel_on == false);
        assert(sim_oled_render_dirty_all_calls == 0U);
        lights_disabled = false;

        // First real frame flushes all blocks while dark, then snaps panel ON even when oled_active started true
        sim_oled_is_on = true;
        oled_task_user();
        assert(sim_oled_render_dirty_all_calls == 1U);
        assert(sim_oled_panel_on_during_last_flush == false);
        assert(oled_boot_blank == false);
        assert(sim_oled_hw_panel_on == true);
        assert(sim_oled_is_on == true);

        // Subsequent frames do not re-trigger full boot flush
        oled_task_user();
        assert(sim_oled_render_dirty_all_calls == 1U);
        assert(sim_oled_hw_panel_on == true);
    }

    // 3. Render TRRS mode states + test TRRS wake propagation
    sim_transport_connected = true;
    struct {
        const char *name;
        layer_state_t lstate;
        uint8_t mods;
        bool caps;
    } states[] = {
        {"l0_qwerty",  0,        0,                           false},
        {"l0_shift",   0,        MOD_BIT_LSHIFT,              false},
        {"l0_caps",    0,        0,                           true},
        {"l1_lower",   (1 << 1), 0,                           false},
        {"l2_raise",   (1 << 2), 0,                           false},
        {"l3_adjust",  (1 << 1) | (1 << 2) | (1 << 3), 0,     false},
    };

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        layer_state = states[i].lstate;
        sim_mods = states[i].mods;
        sim_caps = states[i].caps;
        host_audio_output = HOST_AUDIO_HEADSET;

        // Put Slave OLED/RGB to sleep before Master activity tick and verify TRRS wake wakes Slave!
        sim_oled_is_on = false;
        sim_rgb_suspended = true;
        sim_timer += 25;
        sim_last_input_time = sim_timer;
        sim_is_master = true;
        sim_is_left = true;
        housekeeping_task_user();
        assert(sim_oled_is_on == true);
        assert(sim_rgb_suspended == false);
        oled_task_user();

        char path_l[256];
        snprintf(path_l, sizeof(path_l), "fb_%s_left.bin", states[i].name);
        dump_fb_in(out_dir, path_l, sim_oled_hw_fb);

        sim_is_master = false;
        sim_is_left = false;
        oled_task_user();

        char path_r[256];
        snprintf(path_r, sizeof(path_r), "fb_%s_right.bin", states[i].name);
        dump_fb_in(out_dir, path_r, sim_oled_hw_fb);
    }

    // 4. Test Dual-USB Raw HID Sync (no TRRS): N/C -> WAIT -> SYNC + OLED/RGB wake
    sim_transport_connected = false;
    sim_is_master = true;
    sim_is_left = true;
    layer_state = 0;
    sim_mods = 0;
    sim_caps = false;
    lights_disabled = false;
    sim_oled_is_on = true;
    clear_host_sync_state();
    last_sent_mods = 0;
    snapshot_current_rgb(&last_rgb_snapshot);

    // 4a. Without host service -> 0:N/C, and raw_hid_send must NOT be called
    uint32_t tx_before = raw_hid_tx_count;
    keyrecord_t rec_dn = {{true}};
    keyrecord_t rec_up = {{false}};
    assert(!process_record_user(TL_LOWR, &rec_dn));
    assert(layer_state_is(_LOWER));
    assert(raw_hid_tx_count == tx_before);
    assert(!process_record_user(TL_LOWR, &rec_up));
    assert(!layer_state_is(_LOWER));

    sim_timer += 25;
    housekeeping_task_user();
    oled_task_user();
    dump_fb_in(out_dir, "fb_usb_disc_left.bin", sim_oled_hw_fb);

    // 4b. Normal VIA packet (cmd 0x01) must return false
    uint8_t via_ping[32] = {0x01, 0};
    assert(!via_command_kb(via_ping, 32));

    // 4c. Host WAIT ping -> replies with Left ID and does NOT set HALF_FLAG_ACTIVITY_WAKE
    uint8_t host_ping[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_PING, 0, 1, 0};
    tx_before = raw_hid_tx_count;
    assert(via_command_kb(host_ping, 32));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[4] == 1);
    assert((last_raw_hid_tx[5] & HALF_FLAG_ACTIVITY_WAKE) == 0);
    assert(host_service_connected && !host_peer_connected);
    oled_task_user();
    dump_fb_in(out_dir, "fb_usb_wait_left.bin", sim_oled_hw_fb);

    // 4d. Host pairs Right -> verify normal key press sends throttled HALF_FLAG_ACTIVITY_WAKE
    host_ping[4] = 1;
    assert(via_command_kb(host_ping, 32));
    assert(host_peer_connected);

    tx_before = raw_hid_tx_count;
    assert(process_record_user(KC_A, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert((last_raw_hid_tx[5] & HALF_FLAG_ACTIVITY_WAKE) != 0);
    // Tapping again within 50ms must be throttled
    sim_timer += 50;
    tx_before = raw_hid_tx_count;
    assert(process_record_user(KC_S, &rec_dn));
    assert(raw_hid_tx_count == tx_before);
    // Tapping after >= 1000ms sends a new wake keepalive
    sim_timer += 1000;
    assert(process_record_user(KC_D, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert((last_raw_hid_tx[5] & HALF_FLAG_ACTIVITY_WAKE) != 0);

    // 4e. Receiving HALF_FLAG_ACTIVITY_WAKE wakes sleeping OLED and suspended RGB!
    sim_oled_is_on = false;
    sim_rgb_suspended = true;
    uint32_t trig_before = sim_activity_triggers;
    uint8_t wake_pkt[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HALF_STATE, 0, HALF_FLAG_ACTIVITY_WAKE};
    assert(via_command_kb(wake_pkt, 32));
    assert(sim_oled_is_on == true);
    assert(sim_rgb_suspended == false);
    assert(sim_activity_triggers == trig_before + 1);

    // Receiving HALF_FLAG_ACTIVITY_WAKE while lights_disabled == true must NOT turn lights back on!
    lights_disabled = true;
    sim_oled_is_on = false;
    sim_rgb_suspended = true;
    assert(via_command_kb(wake_pkt, 32));
    assert(sim_oled_is_on == false);
    assert(sim_rgb_suspended == true);
    lights_disabled = false;
    sim_oled_is_on = true;
    sim_rgb_suspended = false;

    // 4f. Left holds TL_LOWR + Right holds TL_UPPR + Right Shift -> 3:SYNC with S pill active
    assert(!process_record_user(TL_LOWR, &rec_dn));
    uint8_t right_pkt[32] = {0};
    right_pkt[0] = RAW_SYNC_CMD_ID;
    right_pkt[1] = 'S';
    right_pkt[2] = 'P';
    right_pkt[3] = RAW_MSG_HALF_STATE;
    right_pkt[4] = 0; // Right
    right_pkt[5] = HALF_FLAG_UPPER_HELD | HALF_FLAG_RGB_CHANGED | HALF_FLAG_SYNC_TIMER | HALF_FLAG_ACTIVITY_WAKE;
    right_pkt[6] = MOD_BIT_RSHIFT;
    right_pkt[7] = 1;
    right_pkt[8] = RGB_MATRIX_GRADIENT_UP_DOWN_VAL;
    right_pkt[9] = 120;
    right_pkt[10] = 200;
    right_pkt[11] = 100;
    right_pkt[12] = 64;
    tx_before = raw_hid_tx_count;
    assert(via_command_kb(right_pkt, 32));
    assert(layer_state_is(_ADJUST));
    assert(remote_mods == MOD_BIT_RSHIFT);
    assert(get_mods() == 0);
    assert(rgb_matrix_config.mode == RGB_MATRIX_GRADIENT_UP_DOWN_VAL);
    assert(rgb_matrix_config.speed == 64);
    assert(g_rgb_timer == 0);
    sim_timer += 25;
    housekeeping_task_user();
    assert(raw_hid_tx_count == tx_before);

    uint8_t spk_status_pkt[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_STATUS, HOST_AUDIO_SPEAKER};
    assert(via_command_kb(spk_status_pkt, 32));
    oled_task_user();
    dump_fb_in(out_dir, "fb_usb_sync_left.bin", sim_oled_hw_fb);

    assert(!process_record_user(TL_LOWR, &rec_up));
    sim_timer += HOST_SYNC_TIMEOUT_MS + 10;
    housekeeping_task_user();
    assert(!host_service_connected);
    assert(!layer_state_is(_RAISE));
    assert(remote_mods == 0);

    // 4g. RAW_MSG_IDENTIFY & RAW_MSG_BOOTLOADER (Dual-USB & TRRS)
    assert(!host_service_connected && !host_peer_connected);
    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;
    sim_timer = 0x12345678UL;
    sim_last_input_time = sim_timer;
    uint8_t id_req[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_IDENTIFY, 0xAB, 0xCD};
    tx_before = raw_hid_tx_count;
    assert(via_command_kb(id_req, 32));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[0] == RAW_SYNC_CMD_ID && last_raw_hid_tx[3] == RAW_MSG_IDENTIFY);
    assert(last_raw_hid_tx[4] == 1); // Left
    assert(last_raw_hid_tx[5] == 0); // Dual-USB (no TRRS)
    assert(last_raw_hid_tx[6] == 0xAB && last_raw_hid_tx[7] == 0xCD);
    uint32_t decoded_up = ((uint32_t)last_raw_hid_tx[8]) | ((uint32_t)last_raw_hid_tx[9] << 8) |
                          ((uint32_t)last_raw_hid_tx[10] << 16) | ((uint32_t)last_raw_hid_tx[11] << 24);
    assert(decoded_up == 0x12345678UL);
    assert(!host_service_connected && !host_peer_connected); // zero side effects on sync state

    // Also verify IDENTIFY works when TRRS is active, reporting Right + TRRS=1
    sim_is_left = false;
    sim_transport_connected = true;
    id_req[4] = 0x11;
    id_req[5] = 0x22;
    assert(via_command_kb(id_req, 32));
    assert(last_raw_hid_tx[4] == 0 && last_raw_hid_tx[5] == 1);
    assert(last_raw_hid_tx[6] == 0x11 && last_raw_hid_tx[7] == 0x22);

    // Slave half must swallow IDENTIFY/BOOTLOADER without transmitting
    sim_is_master = false;
    tx_before = raw_hid_tx_count;
    assert(via_command_kb(id_req, 32));
    assert(raw_hid_tx_count == tx_before);

    // Bootloader validation: bad magic rejected, wrong side rejected, valid match + deferred reset works
    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;
    sim_reset_keyboard_calls = 0;

    uint8_t bad_magic[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_BOOTLOADER, 1, 'N', 'O', 'P', 'E', 0x01, 0x02};
    assert(via_command_kb(bad_magic, 32));
    assert(last_raw_hid_tx[3] == RAW_MSG_BOOTLOADER && last_raw_hid_tx[4] == 1 && last_raw_hid_tx[5] == 0);
    assert(!bootloader_pending);

    uint8_t wrong_side[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_BOOTLOADER, 0, 'B', 'O', 'O', 'T', 0x03, 0x04};
    assert(via_command_kb(wrong_side, 32));
    assert(last_raw_hid_tx[4] == 1 && last_raw_hid_tx[5] == 0 && last_raw_hid_tx[6] == 0x03);
    assert(!bootloader_pending);

    uint8_t good_left[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_BOOTLOADER, 1, 'B', 'O', 'O', 'T', 0x55, 0x66};
    assert(via_command_kb(good_left, 32));
    assert(last_raw_hid_tx[4] == 1 && last_raw_hid_tx[5] == 1 && last_raw_hid_tx[6] == 0x55 && last_raw_hid_tx[7] == 0x66);
    assert(bootloader_pending);

    sim_oled_is_on = true;
    sim_timer += RAW_BOOTLOADER_DELAY_MS - 1;
    housekeeping_task_user();
    assert(sim_reset_keyboard_calls == 0);
    assert(sim_oled_is_on == true);

    sim_timer += 1;
    housekeeping_task_user();
    assert(sim_reset_keyboard_calls == 1);
    assert(sim_oled_is_on == false);
    assert(!bootloader_pending);

    // Target side 2 (Any) works on Right half even when TRRS is active
    sim_is_left = false;
    sim_transport_connected = true;
    uint8_t good_any[32] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_BOOTLOADER, 2, 'B', 'O', 'O', 'T', 0x77, 0x88};
    assert(via_command_kb(good_any, 32));
    assert(last_raw_hid_tx[4] == 0 && last_raw_hid_tx[5] == 1);
    assert(bootloader_pending);
    sim_timer += RAW_BOOTLOADER_DELAY_MS;
    housekeeping_task_user();
    assert(sim_reset_keyboard_calls == 2);
    sim_transport_connected = false;
    sim_is_left = true;
    sim_oled_is_on = true;

    // 4h. OLED App Cycling (GP24 button on Right vs Left) & RGB Info Screen
    // Default app must be OLED_APP_KEYMAP
    assert(current_oled_app == OLED_APP_KEYMAP);
    sim_master_btn_pressed = false;
    sim_slave_btn_pressed = false;
    // Sync housekeeping edge detector with released buttons
    sim_timer += 25;
    housekeeping_task_user();

    // Dual-USB: Right master GP24 press cycles OLED_APP_KEYMAP -> OLED_APP_RGB_INFO and sends HALF_FLAG_APP_CHANGED
    sim_is_master = true;
    sim_is_left = false;
    sim_transport_connected = false;
    host_service_connected = true;
    host_peer_connected = true;
    host_service_last_rx = sim_timer;
    lights_disabled = false;
    rgb_matrix_config.enable = 1;
    rgb_matrix_config.mode = RGB_MATRIX_GRADIENT_UP_DOWN_VAL;
    rgb_matrix_config.hsv = (hsv_t){32, 20, 180};
    rgb_matrix_config.speed = 128;
    snapshot_current_rgb(&last_rgb_snapshot);
    last_sent_mods = get_local_mods();
    layer_state = 0;

    sim_master_btn_pressed = true;
    sim_timer += 25;
    tx_before = raw_hid_tx_count;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_RGB_INFO);
    assert(layer_state_is(_ADJUST)); // Entering RGB Info automatically forces _ADJUST without holding LOWER+UPPER!
    assert(raw_hid_tx_count == tx_before + 1);
    assert((last_raw_hid_tx[5] & HALF_FLAG_APP_CHANGED) != 0);
    assert(last_raw_hid_tx[15] == OLED_APP_RGB_INFO);
    uint8_t right_app_pkt[RAW_EPSIZE];
    memcpy(right_app_pkt, last_raw_hid_tx, sizeof(right_app_pkt));

    // Release Right button, simulate pressing RM_VALU while _ADJUST is automatically forced on
    sim_master_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    assert(layer_state_is(_ADJUST));
    assert(!layer_state_is(_LOWER) && !layer_state_is(_RAISE));

    // Verify encoders actually resolve to forced _ADJUST RGB bindings (not falling through to QWERTY Scroll/Volume)
    layer_state_t forced_adj_mask = layer_state | default_layer_state;
    assert(resolve_active_encoder(forced_adj_mask, _ADJUST, 0, false) == RM_VALD);
    assert(resolve_active_encoder(forced_adj_mask, _ADJUST, 0, true) == RM_VALU);
    assert(resolve_active_encoder(forced_adj_mask, _ADJUST, 1, true) == RM_HUED);  // Right PCB physical CCW
    assert(resolve_active_encoder(forced_adj_mask, _ADJUST, 1, false) == RM_HUEU); // Right PCB physical CW
    uint16_t tmp_keys[5][6], tmp_ccw = KC_NO, tmp_cw = KC_NO;
    populate_half_keys(true, forced_adj_mask, _ADJUST, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_VALD && tmp_cw == RM_VALU);
    populate_half_keys(false, forced_adj_mask, _ADJUST, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_HUED && tmp_cw == RM_HUEU);

    oled_task_user();
    uint8_t dual_usb_rgb_right_fb[OLED_MATRIX_SIZE];
    memcpy(dual_usb_rgb_right_fb, sim_oled_hw_fb, OLED_MATRIX_SIZE);
    dump_fb_in(out_dir, "fb_rgb_app_right.bin", sim_oled_hw_fb);

    // Verify format_rgb_enc_desc presets and custom VIA fallback
    char enc_desc_buf[12];
    format_rgb_enc_desc(RM_VALD, RM_VALU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "BRI -/+") == 0);
    format_rgb_enc_desc(RM_VALU, RM_VALD, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "BRI +/-") == 0);
    format_rgb_enc_desc(RM_HUED, RM_HUEU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "HUE -/+") == 0);
    format_rgb_enc_desc(RM_HUEU, RM_HUED, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "HUE +/-") == 0);
    format_rgb_enc_desc(RM_SATD, RM_SATU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "SAT -/+") == 0);
    format_rgb_enc_desc(RM_SPDD, RM_SPDU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "SPD -/+") == 0);
    format_rgb_enc_desc(RM_PREV, RM_NEXT, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "MOD -/+") == 0);
    format_rgb_enc_desc(KC_VOLD, KC_VOLU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "VOL -/+") == 0);
    format_rgb_enc_desc(MS_WHLU, MS_WHLD, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "SCROLL") == 0);
    format_rgb_enc_desc(KC_NO, KC_TRNS, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "NONE") == 0);
    format_rgb_enc_desc(RM_VALD, RM_NEXT, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "B-/R+") == 0);
    format_rgb_enc_desc(KC_NO, RM_VALU, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "--/B+") == 0);
    format_rgb_enc_desc(KC_UP, KC_DOWN, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "^/V") == 0);
    format_rgb_enc_desc(KC_MPRV, KC_MNXT, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "<</>>") == 0);
    format_rgb_enc_desc(KC_PGUP, KC_PGDN, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "PU/PD") == 0);
    format_rgb_enc_desc(KC_BSPC, KC_DEL, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "BS/DL") == 0);
    format_rgb_enc_desc(C(KC_LEFT), C(KC_RGHT), enc_desc_buf);
    assert(strcmp(enc_desc_buf, "^</^>") == 0);
    format_rgb_enc_desc(RM_TOGG, QK_BOOT, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "RG/BT") == 0);
    format_rgb_enc_desc(G(KC_DOT), G(KC_1), enc_desc_buf);
    assert(strcmp(enc_desc_buf, "G./G1") == 0);
    format_rgb_enc_desc(HOST_SYNC_SETUP, QK_BOOT, enc_desc_buf);
    assert(strcmp(enc_desc_buf, "DN/BT") == 0);

    // Pressing & releasing TL_LOWR while in RGB Info preserves forced _ADJUST layer!
    assert(!process_record_user(TL_LOWR, &rec_dn));
    assert(layer_state_is(_LOWER) && layer_state_is(_ADJUST));
    assert(!process_record_user(TL_LOWR, &rec_up));
    assert(!layer_state_is(_LOWER) && layer_state_is(_ADJUST));

    // Simulate pressing RM_VALU (row 6 col 3 on Right) while forced _ADJUST is active
    sim_matrix[6] = (1U << 3);
    oled_task_user();
    dump_fb_in(out_dir, "fb_rgb_app_adj_right.bin", sim_oled_hw_fb);
    sim_matrix[6] = 0;

    // Dual-USB Left receives Right's HALF_FLAG_APP_CHANGED packet -> switches Left to OLED_APP_RGB_INFO and forces _ADJUST
    sim_is_left = true;
    layer_state = 0;
    current_oled_app = OLED_APP_KEYMAP;
    assert(via_command_kb(right_app_pkt, RAW_EPSIZE));
    assert(current_oled_app == OLED_APP_RGB_INFO);
    assert(layer_state_is(_ADJUST));
    oled_task_user();
    dump_fb_in(out_dir, "fb_rgb_app_left.bin", sim_oled_hw_fb);

    // Left OLED in RGB Info with RGB disabled -> shows OFF badge cleanly
    rgb_matrix_config.enable = 0;
    oled_task_user();
    dump_fb_in(out_dir, "fb_rgb_app_off_left.bin", sim_oled_hw_fb);
    rgb_matrix_config.enable = 1;

    // Safety guard: Left losing Dual-USB host sync while in RGB Info resets app to KEYMAP and clears forced _ADJUST
    clear_host_sync_state();
    assert(current_oled_app == OLED_APP_KEYMAP);
    assert(!layer_state_is(_ADJUST));
    // Re-sync Right -> Left into RGB Info before testing buttons
    host_service_connected = true;
    host_peer_connected = true;
    host_service_last_rx = sim_timer;
    assert(via_command_kb(right_app_pkt, RAW_EPSIZE));
    assert(current_oled_app == OLED_APP_RGB_INFO && layer_state_is(_ADJUST));

    // Left GP24 button toggles lights_disabled without altering current_oled_app or _ADJUST
    sim_master_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(lights_disabled == true);
    assert(current_oled_app == OLED_APP_RGB_INFO);
    sim_master_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    sim_master_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(lights_disabled == false);
    sim_master_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();

    // Right GP24 second press cycles OLED_APP_RGB_INFO -> OLED_APP_SETTINGS and clears _ADJUST cleanly!
    sim_is_left = false;
    sim_master_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_SETTINGS);
    assert(!layer_state_is(_ADJUST));
    sim_master_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();

    // Right GP24 third press wraps OLED_APP_SETTINGS -> OLED_APP_KEYMAP!
    sim_master_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_KEYMAP);
    assert(!layer_state_is(_ADJUST));
    sim_master_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();

    // Main app preserves all layers, keys, and encoders (QWERTY -> LOWER -> RAISE -> ADJUST -> QWERTY)
    assert(resolve_active_keycode(layer_state | default_layer_state, get_highest_layer(layer_state | default_layer_state), 1, 1) == KC_Q);
    populate_half_keys(true, layer_state | default_layer_state, _QWERTY, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == MS_WHLU && tmp_cw == MS_WHLD);
    populate_half_keys(false, layer_state | default_layer_state, _QWERTY, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == KC_VOLD && tmp_cw == KC_VOLU);

    assert(!process_record_user(TL_LOWR, &rec_dn));
    assert(layer_state_is(_LOWER) && !layer_state_is(_ADJUST));
    populate_half_keys(true, layer_state | default_layer_state, _LOWER, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_VALD && tmp_cw == RM_VALU);
    populate_half_keys(false, layer_state | default_layer_state, _LOWER, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_HUEU && tmp_cw == RM_HUED);

    assert(!process_record_user(TL_UPPR, &rec_dn));
    assert(layer_state_is(_LOWER) && layer_state_is(_RAISE) && layer_state_is(_ADJUST));
    assert(!process_record_user(TL_LOWR, &rec_up));
    assert(!layer_state_is(_LOWER) && layer_state_is(_RAISE) && !layer_state_is(_ADJUST));
    populate_half_keys(true, layer_state | default_layer_state, _RAISE, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_SPDD && tmp_cw == RM_SPDU);
    populate_half_keys(false, layer_state | default_layer_state, _RAISE, tmp_keys, &tmp_ccw, &tmp_cw);
    assert(tmp_ccw == RM_NEXT && tmp_cw == RM_PREV);

    assert(!process_record_user(TL_UPPR, &rec_up));
    assert(!layer_state_is(_LOWER) && !layer_state_is(_RAISE) && !layer_state_is(_ADJUST));

    // TRRS Left-master: Right slave GP24 press cycles app -> forces _ADJUST even across layer_off(_ADJUST) -> releases back when returning to KEYMAP
    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = true;
    sim_slave_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_RGB_INFO);
    assert(layer_state_is(_ADJUST));
    update_tri_layer(_LOWER, _RAISE, _ADJUST); // simulating releasing LOWER/UPPER in QMK core
    assert(layer_state_is(_ADJUST)); // layer_state_set_user keeps _ADJUST active!
    // Next tick sends updated hdr.oled_app, _ADJUST keys, and both L/R _ADJUST encoders to Right slave
    sim_slave_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    assert(slave_hdr_state.oled_app == OLED_APP_RGB_INFO);
    assert(slave_keys[0][5] == RM_HUED);
    assert(slave_enc_ccw == RM_HUED && slave_enc_cw == RM_HUEU);
    assert(slave_peer_enc_ccw == RM_VALD && slave_peer_enc_cw == RM_VALU);

    // Rendering TRRS Right slave RGB Info panel matches Dual-USB Right RGB Info panel (identical [L]/[R] knob labels)
    sim_is_master = false;
    sim_is_left = false;
    oled_task_user();
    assert(memcmp(sim_oled_hw_fb, dual_usb_rgb_right_fb, OLED_MATRIX_SIZE) == 0);
    sim_is_master = true;
    sim_is_left = true;
    // Cycling from OLED_APP_RGB_INFO -> OLED_APP_SETTINGS -> OLED_APP_KEYMAP clears _ADJUST in TRRS mode too
    sim_slave_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_SETTINGS);
    assert(!layer_state_is(_ADJUST));
    sim_slave_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    sim_slave_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_KEYMAP);
    assert(!layer_state_is(_ADJUST));
    sim_slave_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();

    // TRRS Right-master: Left slave GP24 press toggles lights_disabled without changing app
    sim_slave_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(current_oled_app == OLED_APP_RGB_INFO);
    assert(layer_state_is(_ADJUST));
    sim_slave_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    sim_is_left = false;
    sim_slave_btn_pressed = true;
    sim_timer += 25;
    housekeeping_task_user();
    assert(lights_disabled == true);
    assert(current_oled_app == OLED_APP_RGB_INFO);
    sim_slave_btn_pressed = false;
    sim_timer += 25;
    housekeeping_task_user();
    // Clean restore to defaults before preset tests
    lights_disabled = false;
    set_oled_app(OLED_APP_KEYMAP);
    sim_is_left = true;
    sim_transport_connected = false;
    sim_oled_is_on = true;

    // 4i. Per-mode RGB preset persistence & Dual-USB sync
    sim_user_ee_valid = false;
    sim_user_ee_writes = 0;
    memset(sim_user_ee, 0, sizeof(sim_user_ee));
    rgb_presets_loaded = false;
    rgb_presets_dirty = false;
    eeconfig_update_rgb_matrix_default();
    rgb_matrix_config.hsv.v = RGB_MATRIX_MAXIMUM_BRIGHTNESS;
    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;
    host_service_connected = true;
    host_peer_connected = true;
    host_service_last_rx = sim_timer;
    keyboard_post_init_user();

    // Verify smart per-mode defaults seeded on cold boot (1 write for sofle_settings + 1 write for rgb_presets)
    assert(sim_user_ee_writes == 2);
    assert(rgb_presets_get(RGB_MATRIX_SOLID_COLOR).h == 32 && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).s == 20 &&
           rgb_presets_get(RGB_MATRIX_SOLID_COLOR).v == RGB_MATRIX_MAXIMUM_BRIGHTNESS && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).speed == 128);
    assert(rgb_presets_get(RGB_MATRIX_GRADIENT_UP_DOWN).h == 148 && rgb_presets_get(RGB_MATRIX_GRADIENT_UP_DOWN).s == 255);
    assert(rgb_presets_get(RGB_MATRIX_GRADIENT_UP_DOWN_VAL).s == 20 && rgb_presets_get(RGB_MATRIX_GRADIENT_UP_DOWN_VAL).v == RGB_MATRIX_MAXIMUM_BRIGHTNESS);
    assert(rgb_presets_get(RGB_MATRIX_RAINBOW_MOVING_CHEVRON).s == 255 && rgb_presets_get(RGB_MATRIX_RAINBOW_MOVING_CHEVRON).v == RGB_MATRIX_MAXIMUM_BRIGHTNESS);

    // Switching SOLID_COLOR -> RAINBOW_MOVING_CHEVRON immediately restores S=255 and sends ONE Dual-USB packet
    uint32_t ee_writes_before = sim_user_ee_writes;
    tx_before = raw_hid_tx_count;
    rgb_matrix_mode(RGB_MATRIX_RAINBOW_MOVING_CHEVRON);
    post_process_record_user(RM_NEXT, &rec_up);
    assert(rgb_matrix_config.hsv.s == 255);
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[8] == RGB_MATRIX_RAINBOW_MOVING_CHEVRON && last_raw_hid_tx[10] == 255);
    assert(sim_user_ee_writes == ee_writes_before); // No EEPROM write on simple mode switch

    // Tuning V=80, SPD=210 in RAINBOW marks dirty, does NOT flush before 1500ms, flushes at >=1500ms
    rgb_matrix_sethsv(0, 255, 80);
    rgb_matrix_set_speed(210);
    post_process_record_user(RM_VALD, &rec_up);
    assert(rgb_presets_dirty);
    assert(sim_user_ee_writes == ee_writes_before);
    sim_timer += RGB_PRESET_SAVE_DELAY_MS - 1;
    housekeeping_task_user();
    assert(sim_user_ee_writes == ee_writes_before);
    assert(rgb_presets_dirty);
    sim_timer += 50;
    host_service_last_rx = sim_timer;
    housekeeping_task_user();
    assert(sim_user_ee_writes == ee_writes_before + 1);
    assert(!rgb_presets_dirty);
    assert(rgb_presets_get(RGB_MATRIX_SOLID_COLOR).s == 20 && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).v == RGB_MATRIX_MAXIMUM_BRIGHTNESS);

    // Switch back to SOLID_COLOR -> restores warm white (S=20, V=180, SPD=128); tune SOLID H=100 -> switch back -> V=80, SPD=210!
    rgb_matrix_mode(RGB_MATRIX_SOLID_COLOR);
    post_process_record_user(RM_NEXT, &rec_up);
    assert(rgb_matrix_config.hsv.h == 32 && rgb_matrix_config.hsv.s == 20 && rgb_matrix_config.hsv.v == RGB_MATRIX_MAXIMUM_BRIGHTNESS && rgb_matrix_config.speed == 128);
    rgb_matrix_sethsv(100, 25, 110);
    post_process_record_user(RM_HUEU, &rec_up);
    assert(rgb_presets_dirty);
    // Test shutdown_user() flushes immediately even before 1500ms debounce expires
    ee_writes_before = sim_user_ee_writes;
    assert(shutdown_user(true));
    assert(!rgb_presets_dirty);
    assert(sim_user_ee_writes == ee_writes_before + 1);

    // Simulated power-cycle reboot restores per-mode presets from EEPROM
    memset(&rgb_presets, 0, sizeof(rgb_presets));
    rgb_presets_loaded = false;
    rgb_matrix_config.mode = RGB_MATRIX_SOLID_COLOR;
    rgb_matrix_config.hsv = (hsv_t){100, 25, 110};
    rgb_matrix_config.speed = 128;
    keyboard_post_init_user();
    assert(rgb_matrix_config.hsv.h == 100 && rgb_matrix_config.hsv.s == 25);
    rgb_matrix_mode(RGB_MATRIX_RAINBOW_MOVING_CHEVRON);
    post_process_record_user(RM_NEXT, &rec_up);
    assert(rgb_matrix_config.hsv.h == 0 && rgb_matrix_config.hsv.s == 255 && rgb_matrix_config.hsv.v == 80 && rgb_matrix_config.speed == 210);

    // Dual-USB receiving half applies peer preset update without ping-ponging back
    uint8_t sync_rainbow_white[RAW_EPSIZE] = {0};
    sync_rainbow_white[0] = RAW_SYNC_CMD_ID;
    sync_rainbow_white[1] = 'S';
    sync_rainbow_white[2] = 'P';
    sync_rainbow_white[3] = RAW_MSG_HALF_STATE;
    sync_rainbow_white[4] = 0; // Right
    sync_rainbow_white[5] = HALF_FLAG_RGB_CHANGED | HALF_FLAG_SYNC_TIMER;
    sync_rainbow_white[7] = 1;
    sync_rainbow_white[8] = RGB_MATRIX_SOLID_COLOR;
    sync_rainbow_white[9] = 160;
    sync_rainbow_white[10] = 220;
    sync_rainbow_white[11] = 90;
    sync_rainbow_white[12] = 75;
    tx_before = raw_hid_tx_count;
    assert(via_command_kb(sync_rainbow_white, RAW_EPSIZE));
    assert(rgb_matrix_config.mode == RGB_MATRIX_SOLID_COLOR && rgb_matrix_config.hsv.h == 160 && rgb_matrix_config.hsv.v == 90);
    assert(rgb_presets_get(RGB_MATRIX_SOLID_COLOR).h == 160 && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).s == 220 && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).speed == 75);
    sim_timer += 25;
    housekeeping_task_user();
    assert(raw_hid_tx_count == tx_before); // zero ping-pong bounce!

    // EE_CLR restores factory smart defaults
    eeconfig_init_user();
    assert(rgb_presets_get(RGB_MATRIX_SOLID_COLOR).h == 32 && rgb_presets_get(RGB_MATRIX_SOLID_COLOR).s == 20);
    assert(rgb_presets_get(RGB_MATRIX_RAINBOW_MOVING_CHEVRON).s == 255 && rgb_presets_get(RGB_MATRIX_RAINBOW_MOVING_CHEVRON).v == RGB_MATRIX_MAXIMUM_BRIGHTNESS);

    // Restore default state before USB sleep/wake recovery tests
    rgb_presets_dirty = false;
    eeconfig_update_rgb_matrix_default();
    rgb_matrix_config.hsv.v = RGB_MATRIX_MAXIMUM_BRIGHTNESS;
    clear_host_sync_state();

    // 4j. USB suspend/wake recovery & Left-half post-sleep lockup prevention
    sim_is_master = true;
    sim_is_left = true;
    lights_disabled = false;
    bootloader_pending = false;
    memset(sim_matrix, 0, sizeof(sim_matrix));
    sim_master_btn_pressed = false;
    suspend_wake_attempt_active = false;
    suspend_key_was_pressed = false;
    usb_unconfigured_active = false;
    last_usb_restart_valid = false;
    sim_usb_restart_count = 0;
    sim_sof_armed_count = 0;
    sim_raw_out_rearm_count = 0;

    // 4j-1: Entering suspend arms SOF wakeup without triggering USB restart when idle
    sim_usb_suspended = true;
    sim_usb_active = false;
    sim_usb_remote_wakeup = false;
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    for (int i = 0; i < 40; i++) {
        sim_timer += 20;
        suspend_power_down_user();
    }
    assert(sim_sof_armed_count == 40);
    assert(sim_usb_restart_count == 0);
    assert(suspend_wake_attempt_active == false);

    // 4j-2: Quick keypress while suspended with REMOTE_WAKEUP == 0 triggers restart at 300ms (even after release)
    sim_matrix[0] = (1U << 2);
    sim_timer += 17;
    suspend_power_down_user();
    assert(suspend_wake_attempt_active == true);
    sim_matrix[0] = 0; // release quickly before 300ms
    sim_timer += USB_SUSPEND_RECOVER_NO_RWU_MS - 1;
    suspend_power_down_user();
    assert(sim_usb_restart_count == 0);
    sim_timer += 2;
    suspend_power_down_user();
    assert(sim_usb_restart_count == 1);
    assert(sim_usb_suspended == false && sim_usb_active == false);

    // Cooldown prevents repeated restarts; holding a key continuously does NOT re-trigger after cooldown without a fresh edge
    sim_usb_suspended = true;
    sim_matrix[1] = (1U << 0);
    suspend_power_down_user(); // fresh press while in 5s cooldown
    assert(suspend_wake_attempt_active == true);
    sim_timer += USB_SUSPEND_RECOVER_NO_RWU_MS + 10;
    suspend_power_down_user(); // still inside 5s cooldown -> suppressed
    assert(sim_usb_restart_count == 1);
    sim_timer += USB_RESTART_COOLDOWN_MS;
    suspend_power_down_user(); // cooldown elapsed for that attempt -> restarts once
    assert(sim_usb_restart_count == 2);
    sim_usb_suspended = true;
    sim_timer += USB_RESTART_COOLDOWN_MS + USB_SUSPEND_RECOVER_NO_RWU_MS + 50;
    suspend_power_down_user(); // key still held continuously with no release -> must NOT restart again!
    assert(sim_usb_restart_count == 2);
    sim_matrix[1] = 0;
    suspend_power_down_user();

    // 4j-3: With REMOTE_WAKEUP == 1, waits 1500ms; normal wakeup cancels restart, re-arms RAW OUT, and wakes OLED+RGB
    sim_timer += USB_RESTART_COOLDOWN_MS + 100;
    sim_usb_remote_wakeup = true;
    sim_matrix[0] = (1U << 1);
    suspend_power_down_user();
    sim_timer += USB_SUSPEND_RECOVER_RWU_MS - 50;
    suspend_power_down_user();
    assert(sim_usb_restart_count == 2);
    // Normal host wakeup arrives before 1500ms!
    sim_usb_suspended = false;
    sim_usb_active = true;
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    uint32_t rearm_before = sim_raw_out_rearm_count;
    suspend_wakeup_init_user();
    assert(sim_raw_out_rearm_count == rearm_before + 1);
    assert(sim_usb_restart_count == 2);
    assert(sim_oled_is_on == true && sim_rgb_suspended == false);
    assert(suspend_wake_attempt_active == false);
    sim_matrix[0] = 0;

    // 4j-4: If REMOTE_WAKEUP == 1 stays stuck suspended at 1500ms, restart fires
    sim_timer += USB_RESTART_COOLDOWN_MS + 100;
    sim_usb_suspended = true;
    sim_usb_active = false;
    sim_matrix[2] = (1U << 3);
    suspend_power_down_user();
    sim_timer += USB_SUSPEND_RECOVER_RWU_MS - 1;
    suspend_power_down_user();
    assert(sim_usb_restart_count == 2);
    sim_timer += 1;
    suspend_power_down_user();
    assert(sim_usb_restart_count == 3);
    sim_matrix[2] = 0;

    // 4j-5: notify_usb_device_state_change_user(CONFIGURED) wakes OLED+RGB unless lights_disabled == true
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    lights_disabled = false;
    struct usb_device_state usb_st = {0, 0, USB_PROTOCOL_REPORT, USB_DEVICE_STATE_CONFIGURED};
    notify_usb_device_state_change_user(usb_st);
    assert(sim_oled_is_on == true && sim_rgb_suspended == false);
    lights_disabled = true;
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    notify_usb_device_state_change_user(usb_st);
    assert(sim_oled_is_on == false && sim_rgb_suspended == true);
    lights_disabled = false;

    // 4j-6: Unconfigured master (!active && !suspended) recovers at 3000ms (unless slave or bootloader_pending)
    sim_timer += USB_RESTART_COOLDOWN_MS + 100;
    sim_usb_suspended = false;
    sim_usb_active = false;
    usb_unconfigured_active = false;
    bootloader_pending = true;
    bootloader_req_time = sim_timer;
    sim_timer += 30;
    housekeeping_task_user();
    assert(!usb_unconfigured_active); // skipped while bootloader_pending
    bootloader_pending = false;
    sim_is_master = false;
    housekeeping_task_user();
    sim_timer += USB_UNCONFIGURED_RECOVER_MS + 100;
    housekeeping_task_user();
    assert(!usb_unconfigured_active);
    assert(sim_usb_restart_count == 3); // skipped on TRRS slave
    sim_is_master = true;
    housekeeping_task_user(); // arms usb_unconfigured_since
    assert(usb_unconfigured_active);
    sim_timer += USB_UNCONFIGURED_RECOVER_MS - 1;
    housekeeping_task_user();
    assert(sim_usb_restart_count == 3);
    sim_timer += 1;
    housekeeping_task_user();
    assert(sim_usb_restart_count == 4);

    // 4j-7: Active USB safety net in housekeeping_task_user clears stale sim_rgb_suspended (respects lights_disabled)
    sim_usb_active = true;
    sim_usb_suspended = false;
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    lights_disabled = false;
    housekeeping_task_user();
    assert(sim_oled_is_on == true && sim_rgb_suspended == false);
    lights_disabled = true;
    sim_rgb_suspended = true;
    sim_oled_is_on = false;
    housekeeping_task_user();
    assert(sim_oled_is_on == false && sim_rgb_suspended == true);
    lights_disabled = false;
    sim_oled_is_on = true;
    sim_rgb_suspended = false;
    last_usb_restart_valid = false;
    usb_unconfigured_active = false;

    // 4k. Home Assistant Hex Lights button (_ADJUST Left F & _LOWER Left B -> HA_HEX_TOGG -> RAW_MSG_HOST_ACTION)
    assert(keymaps[_ADJUST][2][4] == HA_HEX_TOGG);
    assert(keymaps[_LOWER][3][5] == HA_HEX_TOGG);
    assert(keymaps[_LOWER][1][0] == KC_TILD);
    {
        char tild_lbl[4];
        format_keycode_label(KC_TILD, false, false, tild_lbl);
        assert(tild_lbl[0] == '~' && tild_lbl[1] == '\0');
    }
    char hx_lbl[4];
    format_keycode_label(HA_HEX_TOGG, false, false, hx_lbl);
    assert(hx_lbl[0] == CHAR_ICON_BULB && hx_lbl[1] == '\0');
    format_keycode_label(HA_HEX_TOGG, true, true, hx_lbl);
    assert(hx_lbl[0] == CHAR_ICON_BULB && hx_lbl[1] == '\0');

    // Dual-USB paired Left master: press fires wake + RAW_MSG_HOST_ACTION, release sends nothing, rapid press increments seq
    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;
    host_service_connected = true;
    host_peer_connected = true;
    last_activity_sync_valid = false;
    uint8_t base_seq = local_host_action_seq;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 2);
    assert(last_raw_hid_tx[0] == RAW_SYNC_CMD_ID && last_raw_hid_tx[1] == 'S' && last_raw_hid_tx[2] == 'P');
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION);
    assert(last_raw_hid_tx[4] == 1);
    assert(last_raw_hid_tx[5] == HOST_ACTION_HA_HEX_TOGGLE);
    assert(last_raw_hid_tx[6] == (uint8_t)(base_seq + 1));

    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_up));
    assert(raw_hid_tx_count == tx_before);

    sim_timer += 50;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[6] == (uint8_t)(base_seq + 2));

    // Dual-USB unpaired / no-host-service mode still emits RAW_MSG_HOST_ACTION
    clear_host_sync_state();
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 1 && last_raw_hid_tx[6] == (uint8_t)(base_seq + 3));

    // TRRS master mode (Left master & Right master) emits RAW_MSG_HOST_ACTION; TRRS slave stays silent
    sim_transport_connected = true;
    sim_is_left = true;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 1);

    sim_is_left = false;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 0);

    sim_is_master = false;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(HA_HEX_TOGG, &rec_dn));
    assert(raw_hid_tx_count == tx_before);

    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;

    // 4l. Windows Audio Output Switcher button (_ADJUST Left D & _RAISE Right / -> WIN_AUD_SWP -> HOST_ACTION_AUDIO_SWAP & dynamic icon)
    assert(keymaps[_ADJUST][2][3] == WIN_AUD_SWP);
    assert(keymaps[_RAISE][8][1] == WIN_AUD_SWP);
    char au_lbl[4];
    format_keycode_label(WIN_AUD_SWP, false, false, au_lbl);
    assert(au_lbl[0] == CHAR_ICON_SPEAKER && au_lbl[1] == '\0');
    format_keycode_label_ex(WIN_AUD_SWP, false, false, HOST_AUDIO_UNKNOWN, au_lbl);
    assert(au_lbl[0] == CHAR_ICON_SPEAKER && au_lbl[1] == '\0');
    format_keycode_label_ex(WIN_AUD_SWP, false, false, HOST_AUDIO_HEADSET, au_lbl);
    assert(au_lbl[0] == CHAR_ICON_SPEAKER && au_lbl[1] == '\0');
    format_keycode_label_ex(WIN_AUD_SWP, true, true, HOST_AUDIO_SPEAKER, au_lbl);
    assert(au_lbl[0] == CHAR_ICON_HEADPHONES && au_lbl[1] == '\0');

    // RAW_MSG_HOST_STATUS updates host_audio_output in BOTH Dual-USB and TRRS modes
    host_audio_output = HOST_AUDIO_UNKNOWN;
    uint8_t status_spk[RAW_EPSIZE] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_STATUS, HOST_AUDIO_SPEAKER};
    uint8_t status_hs[RAW_EPSIZE]  = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_STATUS, HOST_AUDIO_HEADSET};
    uint8_t status_bad[RAW_EPSIZE] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_STATUS, 99};

    sim_transport_connected = false;
    sim_is_master = true;
    assert(via_command_kb(status_spk, RAW_EPSIZE));
    assert(host_audio_output == HOST_AUDIO_SPEAKER);
    clear_host_sync_state();
    assert(host_audio_output == HOST_AUDIO_UNKNOWN);

    // TRRS master receives HOST_AUDIO_SPEAKER -> relays to slave_hdr_state & slave OLED redraws cleanly
    sim_transport_connected = true;
    sim_is_left = true;
    layer_state = (1 << 1) | (1 << 2) | (1 << 3);
    assert(via_command_kb(status_spk, RAW_EPSIZE));
    assert(host_audio_output == HOST_AUDIO_SPEAKER);
    sim_timer += 25;
    housekeeping_task_user();
    assert(((slave_hdr_state.flags & SLAVE_HDR_AUDIO_MASK) >> SLAVE_HDR_AUDIO_SHIFT) == HOST_AUDIO_SPEAKER);
    oled_cache.valid = false;
    oled_task_user();
    uint8_t fb_left_headphones[OLED_MATRIX_SIZE];
    memcpy(fb_left_headphones, sim_oled_hw_fb, OLED_MATRIX_SIZE);

    // Flip to HOST_AUDIO_HEADSET -> master OLED pixel buffer actually changes cleanly (Headphones -> Speaker)
    assert(via_command_kb(status_hs, RAW_EPSIZE));
    assert(host_audio_output == HOST_AUDIO_HEADSET);
    sim_timer += 25;
    housekeeping_task_user();
    assert(((slave_hdr_state.flags & SLAVE_HDR_AUDIO_MASK) >> SLAVE_HDR_AUDIO_SHIFT) == HOST_AUDIO_HEADSET);
    oled_task_user();
    assert(memcmp(fb_left_headphones, sim_oled_hw_fb, OLED_MATRIX_SIZE) != 0);

    // Unpack verified on TRRS slave side (e.g. Right master -> Left slave)
    sim_is_master = false;
    sim_is_left = true;
    oled_cache.valid = false;
    oled_task_user();
    assert(oled_cache.ctx.host_audio_output == HOST_AUDIO_HEADSET);
    sim_is_master = true;
    // TRRS keepalive ping keeps audio state alive, timeout clears it cleanly to UNKNOWN
    uint8_t ping_keep[RAW_EPSIZE] = {RAW_SYNC_CMD_ID, 'S', 'P', RAW_MSG_HOST_PING, 0, 1, 0};
    sim_timer += HOST_SYNC_TIMEOUT_MS - 100;
    assert(via_command_kb(ping_keep, RAW_EPSIZE));
    assert(host_audio_output == HOST_AUDIO_HEADSET);
    sim_timer += 200;
    housekeeping_task_user();
    assert(host_audio_output == HOST_AUDIO_HEADSET);
    sim_timer += HOST_SYNC_TIMEOUT_MS + 10;
    housekeeping_task_user();
    assert(host_audio_output == HOST_AUDIO_UNKNOWN);

    assert(via_command_kb(status_spk, RAW_EPSIZE));
    assert(via_command_kb(status_bad, RAW_EPSIZE));
    assert(host_audio_output == HOST_AUDIO_UNKNOWN);
    layer_state = 0;
    sim_transport_connected = false;

    // Dual-USB paired Left master: press emits RAW_MSG_HOST_ACTION with HOST_ACTION_AUDIO_SWAP, release silent
    host_service_connected = true;
    host_peer_connected = true;
    last_activity_sync_valid = true;
    last_activity_sync_tx = sim_timer;
    uint8_t au_seq = local_host_action_seq;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[0] == RAW_SYNC_CMD_ID && last_raw_hid_tx[1] == 'S' && last_raw_hid_tx[2] == 'P');
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION);
    assert(last_raw_hid_tx[4] == 1);
    assert(last_raw_hid_tx[5] == HOST_ACTION_AUDIO_SWAP);
    assert(last_raw_hid_tx[6] == (uint8_t)(au_seq + 1));

    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_up));
    assert(raw_hid_tx_count == tx_before);

    // Dual-USB unpaired / no-host-service still emits HOST_ACTION_AUDIO_SWAP and increments seq
    clear_host_sync_state();
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 1);
    assert(last_raw_hid_tx[5] == HOST_ACTION_AUDIO_SWAP && last_raw_hid_tx[6] == (uint8_t)(au_seq + 2));

    // TRRS master (Left & Right) emits HOST_ACTION_AUDIO_SWAP; TRRS slave stays silent
    sim_transport_connected = true;
    sim_is_left = true;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 1 && last_raw_hid_tx[5] == HOST_ACTION_AUDIO_SWAP);

    sim_is_left = false;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_dn));
    assert(raw_hid_tx_count == tx_before + 1);
    assert(last_raw_hid_tx[3] == RAW_MSG_HOST_ACTION && last_raw_hid_tx[4] == 0 && last_raw_hid_tx[5] == HOST_ACTION_AUDIO_SWAP);

    sim_is_master = false;
    tx_before = raw_hid_tx_count;
    assert(!process_record_user(WIN_AUD_SWP, &rec_dn));
    assert(raw_hid_tx_count == tx_before);

    sim_is_master = true;
    sim_is_left = true;
    sim_transport_connected = false;

    // 4m. Watchdog lifecycle, active RAW_OUT self-healing, and deferred synced RGB EEPROM flush
    sim_wdt_enabled = false;
    sim_wdt_enable_count = 0;
    sim_wdt_feed_count = 0;
    sim_wdt_disable_count = 0;

    // TRRS slave boot must NOT enable watchdog
    sim_is_master = false;
    keyboard_post_init_user();
    assert(!sim_wdt_enabled && sim_wdt_enable_count == 0);

    // Master boot enables watchdog; housekeeping + suspend keep it fed; shutdown disables it
    sim_is_master = true;
    keyboard_post_init_user();
    assert(sim_wdt_enabled && sim_wdt_enable_count == 1);

    uint32_t feeds_before = sim_wdt_feed_count;
    sim_timer += 25;
    uint32_t rearms_before = sim_raw_out_rearm_count;
    sim_usb_active = true;
    sim_usb_suspended = false;
    housekeeping_task_user();
    assert(sim_wdt_feed_count == feeds_before + 1);
    assert(sim_raw_out_rearm_count == rearms_before + 1);

    sim_usb_suspended = true;
    sim_usb_active = false;
    suspend_power_down_user();
    assert(sim_wdt_feed_count == feeds_before + 2);
    sim_usb_suspended = false;
    sim_usb_active = true;

    assert(shutdown_user(true));
    assert(!sim_wdt_enabled && sim_wdt_disable_count == 1);

    // Deferred EEPROM flush on synced RGB update from peer
    rgb_presets_dirty = false;
    synced_rgb_eeprom_dirty = false;
    sim_rgb_ee_flushes = 0;
    eeconfig_update_rgb_matrix_default();
    rgb_matrix_config.hsv.v = RGB_MATRIX_MAXIMUM_BRIGHTNESS;
    host_service_connected = true;
    host_peer_connected = true;
    host_service_last_rx = sim_timer;

    uint8_t sync_rgb_pkt[RAW_EPSIZE] = {0};
    sync_rgb_pkt[0] = RAW_SYNC_CMD_ID;
    sync_rgb_pkt[1] = 'S';
    sync_rgb_pkt[2] = 'P';
    sync_rgb_pkt[3] = RAW_MSG_HALF_STATE;
    sync_rgb_pkt[4] = 0; // Right
    sync_rgb_pkt[5] = HALF_FLAG_RGB_CHANGED;
    sync_rgb_pkt[7] = 1;
    sync_rgb_pkt[8] = RGB_MATRIX_RAINBOW_MOVING_CHEVRON;
    sync_rgb_pkt[9] = 12;
    sync_rgb_pkt[10] = 240;
    sync_rgb_pkt[11] = 150;
    sync_rgb_pkt[12] = 90;
    assert(via_command_kb(sync_rgb_pkt, RAW_EPSIZE));
    assert(rgb_matrix_config.mode == RGB_MATRIX_RAINBOW_MOVING_CHEVRON);
    assert(rgb_matrix_config.hsv.s == 240 && rgb_matrix_config.hsv.v == 150);
    assert(sim_rgb_ee_flushes == 0);
    assert(synced_rgb_eeprom_dirty);

    sim_timer += RGB_PRESET_SAVE_DELAY_MS - 10;
    housekeeping_task_user();
    assert(sim_rgb_ee_flushes == 0);
    assert(synced_rgb_eeprom_dirty);

    sim_timer += 25;
    housekeeping_task_user();
    assert(sim_rgb_ee_flushes == 1);
    assert(!synced_rgb_eeprom_dirty);

    // Second synced change flushed immediately on shutdown_user(true) even before delay elapses
    sync_rgb_pkt[11] = 120;
    assert(via_command_kb(sync_rgb_pkt, RAW_EPSIZE));
    assert(synced_rgb_eeprom_dirty);
    assert(shutdown_user(true));
    assert(sim_rgb_ee_flushes == 2);
    assert(!synced_rgb_eeprom_dirty);
    clear_host_sync_state();

    // 5. Exhaustive 524,288-cell pixel bounds audit
    uint8_t test_fb[OLED_MATRIX_SIZE];
    uint32_t total_cells = 0;
    for (uint32_t kc = 0; kc <= 0xFFFF; kc++) {
        for (int sft = 0; sft <= 1; sft++) {
            for (int cps = 0; cps <= 1; cps++) {
                for (int act = 0; act <= 1; act++) {
                    memset(test_fb, 0, sizeof(test_fb));
                    char lbl[4];
                    format_keycode_label((uint16_t)kc, sft != 0, cps != 0, lbl);
                    fb_draw_cell(test_fb, 10, 20, lbl, act != 0, true, kc == KC_NO || kc == KC_TRNS);
                    for (uint8_t y = 0; y < 128; y++) {
                        for (uint8_t x = 0; x < 64; x++) {
                            bool on = (test_fb[(y >> 3) * 64 + x] & (1U << (y & 7))) != 0;
                            if (x < 10 || x > 18 || y < 20 || y > 33) {
                                assert(!on);
                            }
                        }
                    }
                    total_cells++;
                }
            }
        }
    }
    printf("Verified %u keycode cells with zero out-of-bounds pixels!\n", total_cells);

    // 5b. Verify keycode-to-icon mappings and preserved text labels
    struct {
        uint16_t kc;
        char     expected;
    } icon_cases[] = {
        {KC_TAB, CHAR_ICON_TAB},
        {KC_BSPC, CHAR_ICON_BSPC},
        {KC_DEL, CHAR_ICON_DEL},
        {KC_SPC, CHAR_ICON_SPACE},
        {KC_ENT, CHAR_ICON_ENTER},
        {KC_PENT, CHAR_ICON_ENTER},
        {KC_LSFT, CHAR_ICON_SHIFT},
        {KC_RSFT, CHAR_ICON_SHIFT},
        {OSM(MOD_LSFT), CHAR_ICON_SHIFT},
        {KC_CAPS, CHAR_ICON_CAPS},
        {KC_LGUI, CHAR_ICON_GUI},
        {KC_RGUI, CHAR_ICON_GUI},
        {OSM(MOD_LGUI), CHAR_ICON_GUI},
        {KC_MPLY, CHAR_ICON_PLAY},
        {KC_MSTP, CHAR_ICON_STOP},
        {KC_MPRV, CHAR_ICON_PREV},
        {KC_MRWD, CHAR_ICON_PREV},
        {KC_MNXT, CHAR_ICON_NEXT},
        {KC_MFFD, CHAR_ICON_NEXT},
        {KC_MUTE, CHAR_ICON_MUTE},
        {KC_KB_MUTE, CHAR_ICON_MUTE},
        {KC_VOLU, CHAR_ICON_VOLU},
        {KC_KB_VOLUME_UP, CHAR_ICON_VOLU},
        {KC_VOLD, CHAR_ICON_VOLD},
        {KC_KB_VOLUME_DOWN, CHAR_ICON_VOLD},
        {KC_PGUP, CHAR_ICON_PGUP},
        {KC_PGDN, CHAR_ICON_PGDN},
        {MS_WHLU, CHAR_ICON_SCRL_UP},
        {MS_WHLD, CHAR_ICON_SCRL_DN},
        {KC_PSCR, CHAR_ICON_PSCR},
        {KC_APP, CHAR_ICON_MENU},
        {KC_MENU, CHAR_ICON_MENU},
        {KC_CALC, CHAR_ICON_CALC},
        {KC_HOME, CHAR_ICON_HOME},
        {KC_END, CHAR_ICON_END},
        {KC_LALT, CHAR_ICON_ALT},
        {KC_RALT, CHAR_ICON_ALT},
        {OSM(MOD_LALT), CHAR_ICON_ALT},
        {KC_LCTL, CHAR_ICON_CTL},
        {KC_RCTL, CHAR_ICON_CTL},
        {OSM(MOD_LCTL), CHAR_ICON_CTL},
        {TL_LOWR, CHAR_ICON_LOWER},
        {MO(1), CHAR_ICON_LOWER},
        {TL_UPPR, CHAR_ICON_RAISE},
        {MO(2), CHAR_ICON_RAISE},
        {C(KC_LEFT), CHAR_ICON_WORD_LEFT},
        {C(KC_RGHT), CHAR_ICON_WORD_RGHT},
        {A(KC_F4), CHAR_ICON_CLOSE},
        {RM_TOGG, CHAR_ICON_POWER},
        {RM_VALU, CHAR_ICON_BRI_UP},
        {KC_BRIU, CHAR_ICON_BRI_UP},
        {RM_VALD, CHAR_ICON_BRI_DN},
        {KC_BRID, CHAR_ICON_BRI_DN},
        {QK_BOOT, CHAR_ICON_BOOT},
        {G(KC_DOT), CHAR_ICON_EMOJI},
        {HOST_SYNC_SETUP, CHAR_ICON_DOWNLOAD},
    };
    for (size_t ic = 0; ic < sizeof(icon_cases) / sizeof(icon_cases[0]); ic++) {
        char lbl[4];
        format_keycode_label(icon_cases[ic].kc, false, false, lbl);
        assert(lbl[0] == icon_cases[ic].expected && lbl[1] == '\0');
    }
    // Verify text labels intentionally preserved, Win+1..4 labels, and _RAISE nav/shortcut layout
    {
        char lbl[4];
        format_keycode_label(KC_ESC, false, false, lbl);
        assert(strcmp(lbl, "ES") == 0);
        format_keycode_label(KC_INS, false, false, lbl);
        assert(strcmp(lbl, "IN") == 0);
        format_keycode_label(RM_HUEU, false, false, lbl);
        assert(strcmp(lbl, "H+") == 0);
        format_keycode_label(RM_SATU, false, false, lbl);
        assert(strcmp(lbl, "S+") == 0);
        format_keycode_label(RM_SPDU, false, false, lbl);
        assert(strcmp(lbl, "P+") == 0);
        format_keycode_label(RM_NEXT, false, false, lbl);
        assert(strcmp(lbl, "R+") == 0);
        format_keycode_label(G(KC_1), false, false, lbl);
        assert(strcmp(lbl, "G1") == 0);
        format_keycode_label(G(KC_2), false, false, lbl);
        assert(strcmp(lbl, "G2") == 0);
        format_keycode_label(G(KC_3), false, false, lbl);
        assert(strcmp(lbl, "G3") == 0);
        format_keycode_label(G(KC_4), false, false, lbl);
        assert(strcmp(lbl, "G4") == 0);

        assert(keymaps[_RAISE][2][1] == G(KC_1));
        assert(keymaps[_RAISE][2][2] == G(KC_2));
        assert(keymaps[_RAISE][2][3] == G(KC_3));
        assert(keymaps[_RAISE][2][4] == G(KC_4));
        assert(keymaps[_RAISE][3][5] == G(KC_DOT));

        assert(keymaps[_RAISE][6][5] == KC_HOME);
        assert(keymaps[_RAISE][6][1] == KC_END);
        assert(keymaps[_RAISE][7][5] == KC_PGUP);
        assert(keymaps[_RAISE][8][5] == KC_PGDN);
        assert(keymaps[_RAISE][5][0] == HOST_SYNC_SETUP);
        assert(keymaps[_LOWER][4][4] == KC_ENT);
        assert(keymaps[_RAISE][9][4] == KC_SPC);
        assert(keymaps[_ADJUST][0][1] == XXXXXXX);
    }

    // 5b3. Verify HOST_SYNC_SETUP requires 1.5s hold and non-blocking OS-aware installer macro
    {
        keyrecord_t s_dn = {{true}};
        keyrecord_t s_up = {{false}};
        sim_is_master = true;
        sim_is_left = false;
        sim_transport_connected = false;
        sim_usb_active = true;
        sim_usb_suspended = false;

        // Case 0a: Quick tap (< 1500ms) must NOT start installer
        sim_detected_os = OS_WINDOWS;
        sim_mods = 0;
        sim_caps = false;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 140; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        sim_timer += 500;
        housekeeping_task_user();
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(sim_tap16_count == 0);
        assert(sim_tap_count == 0);
        assert(sim_typed_len == 0);

        // Case 0b: Esc cancels pending hold before 1500ms
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        sim_timer += 500;
        housekeeping_task_user();
        assert(host_setup_hold_active == true);
        assert(!process_record_user(KC_ESC, &s_dn));
        assert(host_setup_hold_active == false);
        sim_timer += 2000;
        housekeeping_task_user();
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));

        // Case 1: OS_WINDOWS with Caps Lock OFF -> 1.5s hold triggers LGUI(KC_R), types cmd, even if held continuously
        sim_detected_os = OS_WINDOWS;
        sim_mods = 0;
        sim_caps = false;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 149; step++) {
            sim_timer += 10;
            housekeeping_task_user();
            assert(host_setup_stage == HOST_SETUP_IDLE);
        }
        sim_timer += 10;
        housekeeping_task_user();
        assert(host_setup_stage == HOST_SETUP_PRE_DELAY);
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        // Extra hold time after completion must not double-trigger
        for (int step = 0; step < 200; step++) {
            sim_timer += 10;
            housekeeping_task_user();
            assert(host_setup_stage == HOST_SETUP_IDLE);
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(sim_tap16_count == 1 && sim_taps16[0] == LGUI(KC_R));
        assert(sim_tap_count == 1 && sim_taps[0] == KC_ENT);
        assert(strcmp(sim_typed_buf, host_setup_cmd_win) == 0);
        assert(strlen(sim_typed_buf) < 259);
        assert(sim_caps == false);

        // Case 2: OS_UNSURE falls back to Windows
        sim_detected_os = OS_UNSURE;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(sim_tap16_count == 1 && sim_taps16[0] == LGUI(KC_R));
        assert(strcmp(sim_typed_buf, host_setup_cmd_win) == 0);

        // Case 3: OS_LINUX -> taps LCTL(LALT(KC_T)), types host_setup_cmd_unix, taps KC_ENT
        sim_detected_os = OS_LINUX;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(sim_tap16_count == 1 && sim_taps16[0] == LCTL(LALT(KC_T)));
        assert(sim_tap_count == 1 && sim_taps[0] == KC_ENT);
        assert(strcmp(sim_typed_buf, host_setup_cmd_unix) == 0);

        // Case 4: OS_MACOS -> taps LGUI(KC_SPC), types "Terminal", taps KC_ENT, types host_setup_cmd_unix, taps KC_ENT
        sim_detected_os = OS_MACOS;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 800 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(sim_tap16_count == 1 && sim_taps16[0] == LGUI(KC_SPC));
        assert(sim_tap_count == 2 && sim_taps[0] == KC_ENT && sim_taps[1] == KC_ENT);
        assert(strncmp(sim_typed_buf, "Terminal", 8) == 0);
        assert(strcmp(sim_typed_buf + 8, host_setup_cmd_unix) == 0);

        // Case 5: Shift override forces Linux even when OS_WINDOWS detected; Ctrl override forces Windows when OS_LINUX
        sim_detected_os = OS_WINDOWS;
        sim_mods = MOD_BIT_LSHIFT;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(sim_tap16_count == 1 && sim_taps16[0] == LCTL(LALT(KC_T)));
        assert(strcmp(sim_typed_buf, host_setup_cmd_unix) == 0);

        sim_detected_os = OS_LINUX;
        sim_mods = MOD_BIT_LCTRL;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(sim_tap16_count == 1 && sim_taps16[0] == LGUI(KC_R));
        assert(strcmp(sim_typed_buf, host_setup_cmd_win) == 0);

        // Case 6: Caps Lock ON before press -> toggled OFF during typing, restored ON at completion
        sim_detected_os = OS_WINDOWS;
        sim_mods = 0;
        sim_caps = true;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        for (int step = 0; step < 600 && host_setup_stage != HOST_SETUP_IDLE; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(sim_tap_count == 3);
        assert(sim_taps[0] == KC_CAPS && sim_taps[1] == KC_ENT && sim_taps[2] == KC_CAPS);
        assert(sim_caps == true);
        assert(strcmp(sim_typed_buf, host_setup_cmd_win) == 0);

        // Case 7: Pressing KC_ESC mid-typing aborts cleanly and restores Caps Lock
        sim_detected_os = OS_LINUX;
        sim_caps = true;
        reset_host_setup_capture();
        assert(!process_record_user(HOST_SYNC_SETUP, &s_dn));
        for (int step = 0; step < 150; step++) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(!process_record_user(HOST_SYNC_SETUP, &s_up));
        while (host_setup_stage != HOST_SETUP_TYPING || sim_typed_len < 10) {
            sim_timer += 10;
            housekeeping_task_user();
        }
        assert(sim_caps == false);
        assert(!process_record_user(KC_ESC, &s_dn));
        assert(host_setup_stage == HOST_SETUP_IDLE);
        assert(sim_caps == true);
        assert(sim_typed_len < strlen(host_setup_cmd_unix));
        sim_caps = false;
    }

    // 5b2. Verify both blue user LEDs (USR_LED_PIN = GP25) indicate Caps Lock across all modes/roles
    {
        // Dual-USB Left (disconnected AND synced) -> follows sim_caps
        sim_transport_connected = false;
        sim_is_master = true;
        sim_is_left = true;
        host_service_connected = false;
        host_peer_connected = false;
        sim_caps = false;
        housekeeping_task_user();
        assert(sim_usr_led == false);
        sim_caps = true;
        housekeeping_task_user();
        assert(sim_usr_led == true);

        host_service_connected = true;
        host_peer_connected = true;
        host_service_last_rx = sim_timer;
        sim_caps = false;
        housekeeping_task_user();
        assert(sim_usr_led == false);
        sim_caps = true;
        housekeeping_task_user();
        assert(sim_usr_led == true);
        clear_host_sync_state();

        // Dual-USB Right -> follows sim_caps
        sim_is_left = false;
        sim_caps = false;
        housekeeping_task_user();
        assert(sim_usr_led == false);
        sim_caps = true;
        housekeeping_task_user();
        assert(sim_usr_led == true);

        // TRRS Master -> follows sim_caps (NOT solid on!)
        sim_transport_connected = true;
        sim_is_left = true;
        sim_caps = false;
        housekeeping_task_user();
        assert(sim_usr_led == false);
        assert((slave_hdr_state.flags & SLAVE_HDR_CAPS_LOCK) == 0);
        sim_caps = true;
        sim_timer += 25;
        housekeeping_task_user();
        assert(sim_usr_led == true);
        assert((slave_hdr_state.flags & SLAVE_HDR_CAPS_LOCK) != 0);

        // TRRS Slave -> follows SLAVE_HDR_CAPS_LOCK
        sim_is_master = false;
        sim_is_left = false;
        sim_caps = false;
        housekeeping_task_user();
        assert(sim_usr_led == true); // still synced via slave_hdr_state.flags
        sim_is_master = true;
        sim_is_left = true;
        sim_caps = false;
        sim_timer += 25;
        housekeeping_task_user(); // updates slave_hdr_state.flags to 0
        sim_is_master = false;
        sim_is_left = false;
        housekeeping_task_user();
        assert(sim_usr_led == false);

        sim_is_master = true;
        sim_is_left = true;
        sim_transport_connected = false;
        sim_caps = false;
    }

    // 5b3. Settings Screen, Default-OFF TRRS Boot Detect, Sync, Runtime Timeouts, Brightness, & Orphaned Slave Recovery
    {
        printf("Testing Settings app, TRRS boot detect, sync, runtime timeouts, brightness, and orphaned slave recovery...\n");
        keyrecord_t k_dn = {{true}};
        keyrecord_t k_up = {{false}};

        // Cold EEPROM boot -> defaults: trrs=0, oled_to=2 (30S), rgb_to=0 (OFF), oled_bri=3 (100%)
        sim_user_ee_valid = false;
        sim_user_ee_writes = 0;
        memset(sim_user_ee, 0, sizeof(sim_user_ee));
        sofle_settings_loaded = false;
        sofle_settings_dirty = false;
        rgb_presets_loaded = false;
        rgb_presets_dirty = false;
        sim_oled_brightness = 0;
        sim_oled_brightness_calls = 0;
        sim_is_master = true;
        sim_is_left = true;
        sim_transport_connected = false;
        lights_disabled = false;
        rgb_idle_timed_out = false;
        sim_rgb_suspended = false;
        sim_oled_is_on = true;
        sim_last_input_time = sim_timer;
        keyboard_post_init_user();
        assert(sofle_settings.trrs_enabled == 0U);
        assert(sofle_settings.oled_timeout_idx == 2U);
        assert(sofle_settings.rgb_timeout_idx == 0U);
        assert(sofle_settings.oled_brightness_idx == 3U);
        assert(sim_oled_brightness == 255U);

        // Default-OFF TRRS: sofle_detect_master_from_settings() returns true immediately even with USB disconnected!
        sim_eeconfig_enabled = true;
        sim_usb_active = false;
        sim_usb_connect_on_poll = -1;
        uint32_t disc_before = sim_usb_disconnect_calls;
        uint32_t wait_before = sim_wait_ms_calls;
        assert(sofle_detect_master_from_settings() == true);
        assert(boot_trrs_enabled == false);
        assert(sim_usb_disconnect_calls == disc_before);
        assert(sim_wait_ms_calls == wait_before);

        // Enable TRRS in EEPROM -> sofle_detect_master_from_settings() polls USB_ACTIVE and disconnects if host absent
        sofle_settings.trrs_enabled = 1U;
        eeconfig_update_user_datablock(&sofle_settings, SOFLE_SETTINGS_EE_OFFSET, sizeof(sofle_settings));
        sim_usb_active = false;
        assert(sofle_detect_master_from_settings() == false);
        assert(boot_trrs_enabled == true);
        assert(sim_usb_disconnect_calls == disc_before + 1);
        assert(sim_wait_ms_calls == wait_before + (SPLIT_USB_TIMEOUT / 10));

        // TRRS enabled with host enumerating after 3 polls -> returns true without usb_disconnect()
        sim_usb_active = false;
        sim_usb_connect_on_poll = 3;
        assert(sofle_detect_master_from_settings() == true);
        assert(sim_usb_disconnect_calls == disc_before + 1);

        // Restore defaults (TRRS=0, boot_trrs=0) and enter OLED_APP_SETTINGS via Right GP24 cycling
        sofle_settings_set_defaults(&sofle_settings);
        eeconfig_update_user_datablock(&sofle_settings, SOFLE_SETTINGS_EE_OFFSET, sizeof(sofle_settings));
        boot_trrs_enabled = false;
        sim_usb_active = true;
        sim_usb_suspended = false;
        sim_is_master = true;
        sim_is_left = false;
        sim_transport_connected = false;
        host_service_connected = true;
        host_peer_connected = true;
        host_service_last_rx = sim_timer;
        last_rx_settings_seq_valid = false;
        set_oled_app(OLED_APP_KEYMAP);
        settings_cursor = SETTING_ITEM_TRRS;

        // Release edge sync then 2 Right GP24 presses -> RGB_INFO -> SETTINGS
        sim_master_btn_pressed = false;
        sim_timer += 25;
        housekeeping_task_user();
        sim_master_btn_pressed = true;
        sim_timer += 25;
        housekeeping_task_user();
        assert(current_oled_app == OLED_APP_RGB_INFO);
        sim_master_btn_pressed = false;
        sim_timer += 25;
        housekeeping_task_user();
        sim_master_btn_pressed = true;
        sim_timer += 25;
        housekeeping_task_user();
        assert(current_oled_app == OLED_APP_SETTINGS);
        assert(!layer_state_is(_ADJUST));
        sim_master_btn_pressed = false;
        sim_timer += 25;
        housekeeping_task_user();

        // Render & dump default Settings panels (Left & Right)
        sim_is_left = true;
        oled_task_user();
        dump_fb_in(out_dir, "fb_settings_app_left.bin", sim_oled_hw_fb);
        sim_is_left = false;
        oled_task_user();
        dump_fb_in(out_dir, "fb_settings_app_right.bin", sim_oled_hw_fb);

        // Toggle TRRS ON via KC_ENT -> intercepted (returns false), marks dirty, sends Dual-USB settings packet
        tx_before = raw_hid_tx_count;
        assert(!process_record_user(KC_ENT, &k_dn));
        assert(!process_record_user(KC_ENT, &k_up));
        assert(sofle_settings.trrs_enabled == 1U);
        assert(sofle_settings_dirty == true);
        assert(raw_hid_tx_count == tx_before + 1);
        assert((last_raw_hid_tx[16] & (SETTINGS_SYNC_FLAG_VALID | SETTINGS_SYNC_FLAG_TRRS)) == (SETTINGS_SYNC_FLAG_VALID | SETTINGS_SYNC_FLAG_TRRS));
        assert((last_raw_hid_tx[16] & SETTINGS_SYNC_FLAG_REBOOT) == 0);
        uint8_t dual_usb_settings_pkt[RAW_EPSIZE];
        memcpy(dual_usb_settings_pkt, last_raw_hid_tx, sizeof(dual_usb_settings_pkt));

        // Render & dump pending-reboot Settings panels (shows RST badge & REBOOT TO SET banner)
        sim_is_left = true;
        oled_task_user();
        dump_fb_in(out_dir, "fb_settings_app_reboot_left.bin", sim_oled_hw_fb);
        sim_is_left = false;
        oled_task_user();
        dump_fb_in(out_dir, "fb_settings_app_reboot_right.bin", sim_oled_hw_fb);

        // Navigate down/up across all items with W/S/I/K/MS_WHLU/MS_WHLD, edit with A/D/J/L/KC_VOLD/KC_VOLU
        assert(settings_cursor == SETTING_ITEM_TRRS);
        assert(!process_record_user(KC_S, &k_dn));
        assert(!process_record_user(KC_S, &k_up));
        assert(settings_cursor == SETTING_ITEM_OLED_TIMEOUT);
        assert(!process_record_user(KC_D, &k_dn)); // 30S (2) -> 1M (3)
        assert(!process_record_user(KC_D, &k_up));
        assert(sofle_settings.oled_timeout_idx == 3U);
        assert(!process_record_user(KC_A, &k_dn)); // 1M (3) -> 30S (2)
        assert(!process_record_user(KC_A, &k_up));
        assert(sofle_settings.oled_timeout_idx == 2U);
        assert(!process_record_user(KC_A, &k_dn)); // 30S (2) -> 15S (1)
        assert(!process_record_user(KC_A, &k_up));
        assert(sofle_settings.oled_timeout_idx == 1U);

        assert(!process_record_user(KC_K, &k_dn));
        assert(!process_record_user(KC_K, &k_up));
        assert(settings_cursor == SETTING_ITEM_RGB_TIMEOUT);
        assert(!process_record_user(KC_VOLU, &k_dn)); // OFF (0) -> 30S (1)
        assert(!process_record_user(KC_VOLU, &k_up));
        assert(sofle_settings.rgb_timeout_idx == 1U);

        assert(!process_record_user(MS_WHLD, &k_dn));
        assert(!process_record_user(MS_WHLD, &k_up));
        assert(settings_cursor == SETTING_ITEM_OLED_BRIGHTNESS);
        assert(!process_record_user(KC_J, &k_dn)); // 100% (3) -> 75% (2)
        assert(!process_record_user(KC_J, &k_up));
        assert(sofle_settings.oled_brightness_idx == 2U);
        assert(sim_oled_brightness == 192U);

        // Moving to REBOOT and pressing KC_D / KC_VOLU does NOT trigger reboot!
        assert(!process_record_user(KC_DOWN, &k_dn));
        assert(!process_record_user(KC_DOWN, &k_up));
        assert(settings_cursor == SETTING_ITEM_REBOOT);
        uint32_t mcu_rst_before = sim_mcu_reset_calls;
        assert(!process_record_user(KC_D, &k_dn));
        assert(!process_record_user(KC_D, &k_up));
        assert(!process_record_user(KC_VOLU, &k_dn));
        assert(!process_record_user(KC_VOLU, &k_up));
        assert(reboot_pending == false);
        assert(sim_mcu_reset_calls == mcu_rst_before);

        // Unmapped key (e.g. KC_Q) passes through normally (returns true)
        assert(process_record_user(KC_Q, &k_dn) == true);
        assert(process_record_user(KC_Q, &k_up) == true);

        // Pressing KC_ENT on REBOOT flushes EEPROM, broadcasts REBOOT flag, and calls mcu_reset() after RAW_BOOTLOADER_DELAY_MS
        sofle_settings_dirty = true;
        uint32_t ee_w_before = sim_user_ee_writes;
        tx_before = raw_hid_tx_count;
        assert(!process_record_user(KC_ENT, &k_dn));
        assert(!process_record_user(KC_ENT, &k_up));
        assert(sofle_settings_dirty == false);
        assert(sim_user_ee_writes == ee_w_before + 1);
        assert(reboot_pending == true);
        assert(raw_hid_tx_count == tx_before + 1);
        assert((last_raw_hid_tx[16] & SETTINGS_SYNC_FLAG_REBOOT) != 0);
        uint8_t dual_usb_reboot_pkt[RAW_EPSIZE];
        memcpy(dual_usb_reboot_pkt, last_raw_hid_tx, sizeof(dual_usb_reboot_pkt));

        sim_timer += RAW_BOOTLOADER_DELAY_MS;
        housekeeping_task_user();
        assert(reboot_pending == false);
        assert(sim_mcu_reset_calls == mcu_rst_before + 1);

        // ESC exits OLED_APP_SETTINGS -> OLED_APP_KEYMAP and absorbs both press & release
        assert(!process_record_user(KC_ESC, &k_dn));
        assert(current_oled_app == OLED_APP_KEYMAP);
        assert(!process_record_user(KC_ESC, &k_up));

        // Dual-USB peer receives settings packet (bytes 16..21) and reboot packet -> applies, saves, and reboots
        sofle_settings_set_defaults(&sofle_settings);
        sofle_settings_dirty = false;
        last_rx_settings_seq_valid = false;
        sim_is_left = true; // peer is Left while dual_usb_settings_pkt came from Right (byte 4 == 0)
        assert(via_command_kb(dual_usb_settings_pkt, RAW_EPSIZE));
        assert(sofle_settings.trrs_enabled == 1U);
        assert(sofle_settings_dirty == true);
        assert(via_command_kb(dual_usb_reboot_pkt, RAW_EPSIZE));
        assert(sofle_settings.oled_timeout_idx == 1U);
        assert(sofle_settings.rgb_timeout_idx == 1U);
        assert(sofle_settings.oled_brightness_idx == 2U);
        assert(sim_oled_brightness == 192U);
        assert(sofle_settings_dirty == false);
        assert(reboot_pending == true);
        sim_timer += RAW_BOOTLOADER_DELAY_MS;
        housekeeping_task_user();
        assert(sim_mcu_reset_calls == mcu_rst_before + 2);

        // TRRS Settings RPC sync (SETTINGS_SYNC) updates slave settings, brightness, and synced reboot
        sim_transport_connected = true;
        sim_is_master = true;
        sim_is_left = true;
        sofle_settings_set_defaults(&sofle_settings);
        sofle_settings.oled_brightness_idx = 0U; // 25% -> 64
        sofle_settings.oled_timeout_idx = 1U;    // 15S
        sofle_settings.rgb_timeout_idx = 2U;     // 1M
        local_settings_seq++;
        settings_trrs_dirty = true;
        last_rx_settings_seq_valid = false;
        sim_timer += 25;
        housekeeping_task_user();
        assert(settings_trrs_dirty == false);
        assert(sim_oled_brightness == 64U);
        request_synced_reboot();
        assert(reboot_pending == true);
        sim_timer += RAW_BOOTLOADER_DELAY_MS;
        housekeeping_task_user();
        assert(sim_mcu_reset_calls == mcu_rst_before + 3);

        // Runtime OLED & RGB idle timeouts + active USB safety net respect rgb_idle_timed_out
        sim_transport_connected = false;
        sim_is_master = true;
        sim_is_left = true;
        sim_usb_active = true;
        sim_usb_suspended = false;
        lights_disabled = false;
        sofle_settings.oled_timeout_idx = 1U; // 15S
        sofle_settings.rgb_timeout_idx = 1U;  // 30S
        rgb_idle_timed_out = false;
        sim_rgb_suspended = false;
        sim_oled_is_on = true;
        sim_last_input_time = sim_timer;
        housekeeping_task_user();
        assert(sim_oled_is_on == true && sim_rgb_suspended == false);

        sim_timer += 15000;
        housekeeping_task_user();
        assert(sim_oled_is_on == false && sim_rgb_suspended == false);

        sim_timer += 15000; // total elapsed = 30000ms
        housekeeping_task_user();
        assert(sim_oled_is_on == false && rgb_idle_timed_out == true && sim_rgb_suspended == true);
        // Next housekeeping tick while USB_STATE_IS_ACTIVE() must NOT falsely wake timed-out RGB!
        sim_timer += 25;
        housekeeping_task_user();
        assert(rgb_idle_timed_out == true && sim_rgb_suspended == true);

        // Activity wakes both OLED and RGB cleanly
        sim_last_input_time = sim_timer;
        housekeeping_task_user();
        assert(sim_oled_is_on == true && rgb_idle_timed_out == false && sim_rgb_suspended == false);

        // Orphaned slave (!is_keyboard_master() && !slave_has_hdr): OLED renders 0:SLV? (not 0:TRRS) and GP24 reboots
        sim_is_master = false;
        sim_is_left = true;
        sim_transport_connected = false;
        slave_has_hdr = false;
        slave_has_keys = false;
        layer_state = 0;
        set_oled_app(OLED_APP_KEYMAP);
        oled_task_user();
        uint8_t slv_wait_fb[OLED_MATRIX_SIZE];
        memcpy(slv_wait_fb, sim_oled_hw_fb, OLED_MATRIX_SIZE);
        // Compare against expected 0:SLV? header vs 0:TRRS header (pixels in header x=0..30, y=0..8 must differ)
        sim_transport_connected = true;
        oled_task_user();
        assert(memcmp(slv_wait_fb, sim_oled_hw_fb, OLED_MATRIX_SIZE) != 0);
        sim_transport_connected = false;

        sim_master_btn_pressed = false;
        sim_timer += 25;
        housekeeping_task_user();
        sim_master_btn_pressed = true;
        sim_timer += 25;
        housekeeping_task_user();
        assert(sim_mcu_reset_calls == mcu_rst_before + 4);
        sim_master_btn_pressed = false;
        sim_timer += 25;
        housekeeping_task_user();

        // Restore clean state
        sim_is_master = true;
        sim_is_left = true;
        sim_transport_connected = false;
        lights_disabled = false;
        sofle_settings_set_defaults(&sofle_settings);
        sofle_settings_dirty = false;
        sofle_settings_apply_runtime();
        boot_trrs_enabled = false;
        rgb_idle_timed_out = false;
        sim_rgb_suspended = false;
        sim_oled_is_on = true;
        sim_last_input_time = sim_timer;
    }

    // 5c. Exhaustive bounds & non-empty interior check across all 7x9 icons
    for (uint8_t c = (uint8_t)CHAR_ICON_FIRST; c <= (uint8_t)CHAR_ICON_LAST; c++) {
        for (int act = 0; act <= 1; act++) {
            memset(test_fb, 0, sizeof(test_fb));
            char icon_lbl[4] = {(char)c, '\0', '\0', '\0'};
            fb_draw_cell(test_fb, 10, 20, icon_lbl, act != 0, false, false);
            int interior_lit = 0;
            for (uint8_t y = 0; y < 128; y++) {
                for (uint8_t x = 0; x < 64; x++) {
                    bool on = (test_fb[(y >> 3) * 64 + x] & (1U << (y & 7))) != 0;
                    if (x < 10 || x > 18 || y < 20 || y > 33) {
                        assert(!on);
                    } else if (x >= 11 && x <= 17 && y >= 22 && y <= 30 && on) {
                        interior_lit++;
                    }
                }
            }
            if (act == 0) {
                assert(interior_lit > 0);
            }
        }
    }
    printf("Verified %u icons (normal+active) with zero OOB pixels!\n", (unsigned)CHAR_ICON_COUNT);
    printf("ALL E2E KEYMAP.C TESTS PASSED!\n");
    return 0;
}
