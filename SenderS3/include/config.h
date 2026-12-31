#pragma once

// All user settings for the sender live in this file.

#include <stdint.h>

namespace config
{
    constexpr char FIRMWARE_VERSION[] = "0.3.0"; // shown on the display

    // ---------------------------------------------------------------------------
    // BLE thermometers
    // ---------------------------------------------------------------------------
    constexpr char OUT_SENSOR_MAC[] = "a4:c1:38:fd:0f:62"; // outdoor
    constexpr char IN_SENSOR_MAC[] = "a4:c1:38:52:8c:33";  // indoor

    constexpr uint32_t BLE_SCAN_SECONDS = 5;
    constexpr uint32_t BLE_SCAN_PAUSE_MS = 1000;
    // A sensor not heard for this long is reported as failed.
    constexpr uint32_t SENSOR_TIMEOUT_MS = 60000;

    // ---------------------------------------------------------------------------
    // Fan
    // ---------------------------------------------------------------------------
    constexpr uint8_t FAN_PIN = 5;
    constexpr uint8_t FAN_PWM_CHANNEL = 0;
    constexpr uint32_t FAN_PWM_FREQ_HZ = 5000;
    constexpr uint8_t FAN_PWM_RESOLUTION_BITS = 8;
    constexpr uint32_t FAN_DUTY = 125; // 0-255, 125 is about 49 %

    // Difference in relative humidity, indoor minus outdoor, in points. The
    // outdoor value is first converted to the indoor temperature.
    // The fan starts at ON or above and stops at OFF or below.
    constexpr float HUM_DIFF_ON = 5.0f;
    constexpr float HUM_DIFF_OFF = 3.0f;
    // The fan also stops when the indoor humidity falls to this value, in %. It
    // can start again above it by the same gap as between ON and OFF.
    // 0 disables the minimum.
    constexpr float IN_HUMIDITY_MIN = 50.0f;

    // ---------------------------------------------------------------------------
    // LoRa radio (RAK3172 in P2P mode)
    // Frequency, SF, bandwidth and preamble must match the receiver.
    // ---------------------------------------------------------------------------
    constexpr int LORA_RX_PIN = 1;
    constexpr int LORA_TX_PIN = 2;
    constexpr uint32_t LORA_BAUD = 115200;

    constexpr uint32_t LORA_FREQ_HZ = 868000000;
    constexpr int LORA_SF = 10;
    constexpr int LORA_BW_KHZ = 250;    // 125, 250 or 500
    constexpr int LORA_CODING_RATE = 1; // RAK code: 0=4/5, 1=4/6, 2=4/7, 3=4/8
    constexpr int LORA_PREAMBLE = 8;
    constexpr int LORA_POWER_DBM = 20;

    // The receiver reconfigures its radio after this long without a valid frame.
    constexpr uint32_t RECEIVER_WATCHDOG_MS = 90000;
    // Keep this well below RECEIVER_WATCHDOG_MS.
    constexpr uint32_t TX_INTERVAL_MS = 30000;
    // Leaves time for the first BLE scans before the first frame.
    constexpr uint32_t FIRST_TX_DELAY_MS = 15000;
    // Consecutive failed transmissions before the radio is configured again.
    constexpr uint8_t LORA_MAX_TX_FAILURES = 3;

    // ---------------------------------------------------------------------------
    // Display
    // ---------------------------------------------------------------------------
    constexpr uint8_t DISPLAY_BRIGHTNESS = 60; // 1-255, library default is 127
    // Press the display to change page. It goes off this long after the last
    // press, and a press turns it on again. An error turns it on and keeps it on
    // until this long after it is solved.
    // 0 keeps it always on.
    constexpr uint32_t DISPLAY_OFF_MS = 2 * 60 * 1000;

    // ---------------------------------------------------------------------------
    // System
    // ---------------------------------------------------------------------------
    constexpr uint32_t CONTROL_INTERVAL_MS = 1000; // fan and display refresh
    constexpr uint32_t WATCHDOG_SECONDS = 30;
    constexpr uint8_t LOW_BATTERY_PERCENT = 15;

    // ---------------------------------------------------------------------------
    // Sanity checks
    // ---------------------------------------------------------------------------
    static_assert(HUM_DIFF_ON > HUM_DIFF_OFF,
                  "HUM_DIFF_ON must be greater than HUM_DIFF_OFF");
    static_assert(LORA_BW_KHZ == 125 || LORA_BW_KHZ == 250 || LORA_BW_KHZ == 500,
                  "LORA_BW_KHZ must be 125, 250 or 500");
    static_assert(TX_INTERVAL_MS >= 10000 && TX_INTERVAL_MS < RECEIVER_WATCHDOG_MS,
                  "TX_INTERVAL_MS must be between 10 s and the receiver watchdog (90 s)");
    static_assert(FAN_DUTY < (1UL << FAN_PWM_RESOLUTION_BITS),
                  "FAN_DUTY does not fit in FAN_PWM_RESOLUTION_BITS");
} // namespace config
