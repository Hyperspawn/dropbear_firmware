/**
 * @file main.cpp
 * @brief Dropbear ESP32 limb controller — CAN bus actuator node
 *
 * Build with PlatformIO; select the per-limb environment:
 *   pio run -e left_arm
 *
 * See README.md for full flashing instructions.
 */

#include <Arduino.h>
#include "driver/twai.h"   // ESP-IDF TWAI (CAN) driver, ships with arduino-esp32
#include "can_config.h"
#include "limb_config.h"

// Bit timing below is TWAI_TIMING_CONFIG_1MBITS(); keep it in step with CAN_BITRATE
static_assert(CAN_BITRATE == 1000000, "CAN_BITRATE changed: update the TWAI timing config in setup()");

// ─── Globals ─────────────────────────────────────────────────────────────────
static int16_t joint_positions[LIMB_JOINT_COUNT] = {0};
static int16_t joint_setpoints[LIMB_JOINT_COUNT] = {0};
static uint32_t last_heartbeat_ms = 0;

// ─── CAN helpers ─────────────────────────────────────────────────────────────

void can_send_heartbeat() {
    twai_message_t frame = {};   // flags = 0 → standard 11-bit data frame
    frame.identifier       = ((uint32_t)CAN_NODE_ID << 4) | MSG_HEARTBEAT;
    frame.data_length_code = 1;
    frame.data[0] = LIMB_ID;
    twai_transmit(&frame, 0);    // non-blocking; drop if TX queue is full
}

void can_send_state() {
    // TODO: only joints 0-3 fit in one 8-byte frame. Limbs with > 4 joints
    // (arms, legs) need a multi-frame STATE format agreed with the brain side.
    twai_message_t frame = {};
    frame.identifier       = ((uint32_t)CAN_NODE_ID << 4) | MSG_STATE;
    frame.data_length_code = min(LIMB_JOINT_COUNT, 4) * 2;
    for (int i = 0; i < frame.data_length_code / 2; i++) {
        frame.data[i * 2]     = (joint_positions[i] >> 8) & 0xFF;
        frame.data[i * 2 + 1] =  joint_positions[i]       & 0xFF;
    }
    twai_transmit(&frame, 0);
}

void can_handle_rx() {
    twai_message_t frame;
    while (twai_receive(&frame, 0) == ESP_OK) {   // drain RX queue, never block
        if (frame.extd || frame.rtr) continue;    // standard data frames only

        uint8_t src_node  = (frame.identifier >> 4) & 0xFF;
        uint8_t msg_type  =  frame.identifier        & 0x0F;

        if (src_node != NODE_BRAIN) continue;

        if (msg_type == MSG_CMD_POS) {
            for (int i = 0; i < LIMB_JOINT_COUNT && (i * 2 + 1) < frame.data_length_code; i++) {
                joint_setpoints[i] = (int16_t)((frame.data[i * 2] << 8)
                                               | frame.data[i * 2 + 1]);
            }
        }
    }
}

// ─── Arduino lifecycle ────────────────────────────────────────────────────────

void setup() {
    Serial.begin(115200);
    Serial.printf("[dropbear] limb=%s  node_id=0x%02X  joints=%d\n",
                  LIMB_NAME, CAN_NODE_ID, LIMB_JOINT_COUNT);

    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)CAN_TX_PIN, (gpio_num_t)CAN_RX_PIN, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = 10;
    twai_timing_config_t  t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t  f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK ||
        twai_start() != ESP_OK) {
        Serial.println("[dropbear] CAN init FAILED — halting");
        while (true) delay(1000);
    }
    Serial.println("[dropbear] CAN bus online");
}

void loop() {
    can_handle_rx();

    // TODO: replace with closed-loop PID / impedance controller per joint
    for (int i = 0; i < LIMB_JOINT_COUNT; i++) {
        joint_positions[i] = joint_setpoints[i];  // open-loop passthrough for now
    }

    can_send_state();

    uint32_t now = millis();
    if (now - last_heartbeat_ms >= (1000 / HEARTBEAT_HZ)) {
        can_send_heartbeat();
        last_heartbeat_ms = now;
    }

    delay(1000 / CONTROL_LOOP_HZ);
}
