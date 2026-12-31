# BLE-LoRa Bridge for Home Assistant

Collect temperature, humidity and battery readings from two Xiaomi BLE thermometers and send them over a point-to-point LoRa link. The sender also displays the readings and controls a PWM fan using the humidity difference between indoors and outdoors, corrected for temperature.

The [native ESPHome receiver](Receiver/ESPHome/BLE-Lora-Bridge.yaml) connects directly to Home Assistant over Wi-Fi using the encrypted ESPHome API. It uses only built-in ESPHome components and inline C++ lambdas. No external component or MQTT broker is required.

## System overview

```mermaid
graph TD
    A["Outdoor thermometer"] -->|BLE| C["AtomS3 sender"]
    B["Indoor thermometer"] -->|BLE| C
    C -->|PWM| D["Fan driver"]
    C -->|LoRa P2P| E["Atom Lite with ESPHome"]
    E -->|ESPHome API| F["Home Assistant"]
```

## Hardware

- **Sender** — [M5Stack AtomS3](https://docs.m5stack.com/en/core/AtomS3) with LCD, two Xiaomi LYWSD03MMC thermometers running [compatible BLE firmware](https://github.com/atc1441/ATC_MiThermometer), and a PWM fan with a suitable driver.
- **Receiver** — [M5Stack Atom Lite](https://docs.m5stack.com/en/core/ATOM%20Lite) with Wi-Fi coverage.
- **Radio link** — One [M5Stack LoRaWAN Unit EU868](https://docs.m5stack.com/en/unit/Unit%20LoRaWAN-EU868) with RAK3172 at each end. The modules operate in LoRa P2P mode. No LoRaWAN gateway or network server is required.

The example uses 868 MHz. Choose hardware and settings appropriate for your region and match both ends of the link.

## Set up the sender

1. Open [SenderS3](SenderS3/) in PlatformIO. Its [platformio.ini](SenderS3/platformio.ini) defines the build environment and dependencies.
2. Edit [config.h](SenderS3/include/config.h). It holds all the sender settings. Enter the thermometer addresses in `OUT_SENSOR_MAC` and `IN_SENSOR_MAC`.
3. Check the UART pins and PWM output against your wiring. The defaults are RX GPIO1, TX GPIO2 and PWM GPIO5.
4. Place the outdoor thermometer where the incoming air comes from, and the indoor one in the space to dry. Then review the [fan settings](#fan-control).
5. Build and flash the sender. Check the LCD, described below. The default transmission interval is approximately 30 seconds.

### Fan control

The fan runs when the indoor air is more humid than the outdoor air, and not already dry:

- It **starts** when the difference is 5 points or more (`HUM_DIFF_ON`) and the indoor humidity is 52 % or more.
- It **stops** when the difference is 3 points or less (`HUM_DIFF_OFF`), when the indoor humidity falls to 50 % (`IN_HUMIDITY_MIN`), or if a sensor fails.

The indoor minimum prevents the fan from running all the time in cold weather, when the outdoor air is always drier. The 2 extra points to start again are the gap between `HUM_DIFF_ON` and `HUM_DIFF_OFF`. Set `IN_HUMIDITY_MIN` to 0 to disable it.

Relative humidity depends on temperature, so two readings can only be compared at the same temperature. The sender first converts the outdoor humidity to the value that the same air would have at the indoor temperature. When both thermometers read the same temperature, nothing changes.

For example, these three cases have the same humidity readings, 70 % indoors and 60 % outdoors:

| Indoor | Outdoor, received | Outdoor, converted | Difference | Fan |
| --- | --- | --- | --- | --- |
| 18 °C, 70 % | 18 °C, 60 % | 60 % | +10 | Runs |
| 18 °C, 70 % | 16 °C, 60 % | 53 % | +17 | Runs |
| 18 °C, 70 % | 22 °C, 60 % | 77 % | -7 | Stopped, it would bring water in |

A converted value above 100 % means that part of the water would condense indoors.

To check the sensors, leave them side by side for an hour. The difference shown on the display (`DIF`) should stay close to 0.

### Display

The LCD has three pages. Press it to change page.

- **Sensors** — Battery, temperature, relative humidity and BLE signal of each thermometer, as received. A failed sensor is shown in red.
- **Radio and fan** — Radio state (`LORA OK` when configured) and status code sent to the receiver, confirmed (`TX`) and failed (`ERR`) transmissions since startup, time since the last confirmed one (`AGO`), and fan state. Below, the values that control the fan: indoor humidity (`IN`), outdoor humidity as received and converted (`OUT 60>77%`), and their difference (`DIF`). `IN` and `DIF` are green when they let the fan run, and it needs both. `TX` confirms that the module transmitted, not that the receiver got the frame.
- **Diagnostics** — Firmware version, uptime, reason of the last reset (`POWER`, `SOFT`, `PANIC`, `WDT`, `BROWN` or `OTHER`), seconds since each thermometer was last heard, fan start and stop levels (`HYST +5/+3`), current fan power (`PWM`), and lowest free memory since startup.

The display turns off 2 minutes after the last press. Press it again to turn it on. It also turns on by itself, at the page with the problem, when a sensor is lost or when 90 seconds pass without a confirmed transmission. It then stays on until 2 minutes after the problem is solved. If the same problem comes back for a moment during that time, the wait does not start again. Set the brightness and the time with the `DISPLAY_` settings in [config.h](SenderS3/include/config.h). `DISPLAY_OFF_MS = 0` keeps it always on.

The frame can carry temperatures down to -9.9 °C and humidity up to 99.9 %. Values beyond those limits are sent as the limit.

The frame, humidity, fan and radio logic can be tested on a PC with `pio test -e native`, which requires gcc.

## Native ESPHome receiver

### Radio initialization and recovery

The RAK3172 may still be in continuous receive mode when the ESP32 restarts. To prevent `AT_BUSY_ERROR` responses, the receiver stops active reception before applying the radio configuration.

The receiver runs the following sequence at startup and during watchdog recovery.

| Step | Command | Purpose |
| --- | --- | --- |
| 1 | `AT` | Check UART communication. |
| 2 | `AT+PRECV=0` | Stop continuous reception. On `OK`, skip step 3. |
| 3 | `AT+NWM=0` | Switch to P2P only if step 2 returned `AT_MODE_ERROR` or `AT_MODE_NO_SUPPORT`. Wait 3 seconds after confirmation to allow a module restart. |
| 4 | `AT+P2P=868000000:10:1:1:8:5` | Apply the radio settings. |
| 5 | `AT+PRECV=65534` | Start continuous reception. |

**Updating an existing native ESPHome installation** — Update your local YAML from [BLE-Lora-Bridge.yaml](Receiver/ESPHome/BLE-Lora-Bridge.yaml), keeping your device name, secrets and local customizations. Reflash only the receiver. The frame format, entity names and 90-second watchdog are unchanged.

### Upgrading from the external component

Replace [BLE-Lora-Bridge.yaml](Receiver/ESPHome/BLE-Lora-Bridge.yaml) with the current version. If you maintain a customized configuration, preserve your node name, API key, Wi-Fi settings and OTA configuration. Remove the old `external_components` entry for this receiver and the `lora_rak3172_receiver:` block. You can then delete `Receiver/ESPHome/components/lora_rak3172_receiver/`.

The existing sensor names and short status codes are unchanged. The new receiver adds a frame age diagnostic. No sender update is needed.

### Install

1. Copy [BLE-Lora-Bridge.yaml](Receiver/ESPHome/BLE-Lora-Bridge.yaml) into your ESPHome configuration directory. The example node name is `ble-lora-bridge` and its friendly name is `BLE-Lora-Bridge`.
2. Add the following entries to your local `secrets.yaml`. Replace all placeholders. For an existing device, reuse its API key so Home Assistant can reconnect.

   ```yaml
   wifi_ssid: "YOUR_WIFI_SSID"
   wifi_password: "YOUR_WIFI_PASSWORD"
   ble_lora_bridge_api_key: "YOUR_BASE64_ENCODED_32_BYTE_KEY"
   ble_lora_bridge_ap_password: "YOUR_FALLBACK_HOTSPOT_PASSWORD"
   ```

   Keep this file private. The secret names must match the YAML even if you rename the node. Generate a new API key only for a new installation, for example with `openssl rand -base64 32`.
3. Validate, install and open the logs in ESPHome Device Builder. Alternatively, run these commands from the configuration directory.

   ```sh
   esphome config BLE-Lora-Bridge.yaml
   esphome run BLE-Lora-Bridge.yaml
   ```

4. Add the device through the ESPHome integration in Home Assistant. Look for `Continuous reception confirmed` in the logs and check that the frame age resets when packets arrive.

### Radio settings

| Parameter | ESPHome default |
| --- | --- |
| Board and framework | esp32dev, ESP-IDF |
| Receiver UART | TX GPIO22, RX GPIO19, 115200 baud, 8N1 |
| Frequency | 868000000 Hz |
| Spreading factor | SF10 |
| Bandwidth | 250 kHz (RAK code 1) |
| Coding rate | 4/6 (RAK code 1) |
| Preamble | 8 symbols |
| Receiver TX power setting | 5 dBm |
| Continuous reception | `AT+PRECV=65534` |

### Entities and diagnostics

| Entity | Meaning |
| --- | --- |
| OUT / INT Temperature, Humidity and Battery | Outdoor and indoor readings in °C, % RH and % battery |
| LoRa RSSI / LoRa SNR | Signal strength in dBm and signal-to-noise ratio in dB for the last accepted frame |
| Lora Rx status | ESPHome connection status. This alone does not confirm LoRa reception. |
| LoRa Last Valid Frame Age | Seconds since the last accepted frame. Unknown until the first valid frame, then updated every 5 seconds and reset on reception. |
| Last CRC status | `ok`, `crc_mismatch`, `length_error`, `hex_error` or `format_error` |
| BLE system short status / BLE system status | Sender status code and description |

| Code | Description | Readings marked unknown |
| --- | --- | --- |
| R | Fan running | None |
| S | Fan stopped | None |
| I | Inside error | Indoor |
| O | Outside error | Outdoor |
| D | No data | Both |

The receiver accepts ASCII or hex-encoded payloads in RAK3172 `+EVT:RXP2P` messages. Each decoded frame contains two 9-character sensor records, one status character and four hexadecimal CRC digits. CRC-16/CCITT-FALSE covers the first 19 ASCII characters.

### Recovery and troubleshooting

- **AT errors** — The receiver waits up to 3 seconds for each command to return `OK`. Apart from the mode-switch case in step 2, an error or timeout triggers a new initialization attempt after 10 seconds. Check UART wiring, baud rate and module power if this repeats.
- **No valid frames** — After 90 seconds without an accepted frame in continuous receive mode, the receiver reconfigures the radio without rebooting the ESP32. Check the sender and radio settings. Last readings can remain visible during a radio outage, so use frame age to detect stale data.
- **Fresh frames but missing measurements** — Check the BLE status code and thermometer batteries. A valid frame reporting a BLE failure still resets the frame age.

## License

[GNU General Public License v3.0](LICENSE)
