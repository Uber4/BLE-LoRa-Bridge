// BLE-LoRa Bridge sender: M5Stack AtomS3 + Unit LoRaWAN EU868 (RAK3172).
// Settings are in include/config.h.

#include <M5Unified.h>
#include <ATC_MiThermometer.h>
#include <driver/gpio.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <stdarg.h>
#include <string>
#include <vector>

#include "config.h"
#include "frame.h"
#include "humidity.h"
#include "rak_radio.h"
#include "screen.h"

enum SensorIndex
{
  OUTDOOR = 0,
  INDOOR = 1,
  SENSOR_COUNT = 2
};

struct SensorState
{
  Reading reading;
  bool seen = false;
  uint32_t lastSeenMs = 0;
  int16_t rssi = 0; // dBm
};

// Written by the BLE task and read by loop(). Protected by sensorsMutex.
static SensorState sensors[SENSOR_COUNT];
static SemaphoreHandle_t sensorsMutex;

static constexpr FanLimits fanLimits = {
    config::HUM_DIFF_ON, config::HUM_DIFF_OFF, config::IN_HUMIDITY_MIN};
static bool fanOn = false;

// ---------------------------------------------------------------------------
// Radio
// ---------------------------------------------------------------------------
static void radioWrite(const char *command)
{
  Serial2.print(command);
  Serial2.print("\r\n");
}

static void radioLog(const char *message)
{
  Serial.printf("[LORA] %s\n", message);
}

static RakRadio radio(
    RadioSettings{config::LORA_FREQ_HZ, config::LORA_SF, config::LORA_BW_KHZ,
                  config::LORA_CODING_RATE, config::LORA_PREAMBLE,
                  config::LORA_POWER_DBM, config::LORA_MAX_TX_FAILURES},
    radioWrite, radioLog);

// M5.begin() looks for other M5Stack boards, and that search uses the radio
// pins. The signals leave the RAK3172 deaf until its power is cut, so both
// pins are held in their idle state until the serial port takes over.
static void holdRadioPins()
{
  digitalWrite(config::LORA_TX_PIN, HIGH);
  pinMode(config::LORA_TX_PIN, OUTPUT);
  digitalWrite(config::LORA_TX_PIN, HIGH);
  pinMode(config::LORA_RX_PIN, INPUT_PULLUP);
  gpio_hold_en((gpio_num_t)config::LORA_TX_PIN);
  gpio_hold_en((gpio_num_t)config::LORA_RX_PIN);
}

static void startRadioSerial()
{
  Serial2.begin(config::LORA_BAUD, SERIAL_8N1, config::LORA_RX_PIN, config::LORA_TX_PIN);
  gpio_hold_dis((gpio_num_t)config::LORA_RX_PIN);
  gpio_hold_dis((gpio_num_t)config::LORA_TX_PIN);
}

static void updateRadio()
{
  static char line[160];
  static size_t length = 0;

  while (Serial2.available() > 0)
  {
    const char c = (char)Serial2.read();
    if (c == '\r' || c == '\n')
    {
      line[length] = '\0';
      radio.onLine(line);
      length = 0;
    }
    else if (length < sizeof(line) - 1)
    {
      line[length++] = c;
    }
  }
  radio.tick(millis());
}

// ---------------------------------------------------------------------------
// BLE
// ---------------------------------------------------------------------------
// The library compares addresses as lowercase text.
static std::string lowercase(const char *text)
{
  std::string result(text);
  for (char &c : result)
    c = (char)tolower((unsigned char)c);
  return result;
}

static ATC_MiThermometer thermometers(std::vector<std::string>{
    lowercase(config::OUT_SENSOR_MAC), lowercase(config::IN_SENSOR_MAC)});

// The library sets "valid" for any packet from a known address, even when it
// cannot decode it. The voltage is cleared before each scan, so it stays at 0
// unless a supported packet was decoded.
static bool isDecoded(const MiThData_S &data)
{
  return data.valid && data.batt_voltage > 0 && data.batt_level <= 100 &&
         data.humidity <= 10000 && data.temperature >= -4000 &&
         data.temperature <= 8500;
}

static void bleTask(void *)
{
  static const char *const names[SENSOR_COUNT] = {"OUT", "IN"};
  esp_task_wdt_add(NULL);

  for (;;)
  {
    esp_task_wdt_reset();
    thermometers.resetData();
    for (auto &data : thermometers.data)
      data.batt_voltage = 0;

    thermometers.getData(config::BLE_SCAN_SECONDS);

    for (int i = 0; i < SENSOR_COUNT; i++)
    {
      const MiThData_S &data = thermometers.data[i];
      if (!data.valid)
        continue;
      if (!isDecoded(data))
      {
        Serial.printf("[BLE] %s: unsupported or invalid packet ignored\n", names[i]);
        continue;
      }

      xSemaphoreTake(sensorsMutex, portMAX_DELAY);
      sensors[i].reading.temperature = data.temperature;
      sensors[i].reading.humidity = data.humidity;
      sensors[i].reading.battery = data.batt_level;
      sensors[i].seen = true;
      sensors[i].lastSeenMs = millis();
      sensors[i].rssi = data.rssi;
      xSemaphoreGive(sensorsMutex);

      Serial.printf("[BLE] %s: T=%.1fC H=%.1f%% B=%d%%\n", names[i],
                    data.temperature * 0.01f, data.humidity * 0.01f, data.batt_level);
    }

    thermometers.clearScanResults();
    vTaskDelay(pdMS_TO_TICKS(config::BLE_SCAN_PAUSE_MS));
  }
}

// ---------------------------------------------------------------------------
// Fan
// ---------------------------------------------------------------------------
// Read from the PWM output, so it stays right if the power becomes variable.
static unsigned fanPowerPercent()
{
  const uint32_t maxDuty = (1UL << config::FAN_PWM_RESOLUTION_BITS) - 1;
  return (ledcRead(config::FAN_PWM_CHANNEL) * 100 + maxDuty / 2) / maxDuty;
}

static void setFan(bool on, const char *reason)
{
  if (on == fanOn)
    return;
  fanOn = on;
  ledcWrite(config::FAN_PWM_CHANNEL, on ? config::FAN_DUTY : 0);
  Serial.printf("[FAN] %s: %s\n", on ? "ON" : "OFF", reason);
}

// ---------------------------------------------------------------------------
// Display: three pages of 8 rows of 10 characters
// ---------------------------------------------------------------------------
enum Page
{
  SENSORS_PAGE = 0,
  STATUS_PAGE = 1,
  DIAGNOSTICS_PAGE = 2
};

static ScreenControl screen(config::DISPLAY_OFF_MS);
static uint8_t errorPages = 0; // one bit per page, set in loop()

// Returns true if a page has to be drawn now.
static bool updateScreen()
{
  M5.update();
  static uint8_t loggedErrors = 0;
  if (errorPages != loggedErrors)
  {
    Serial.printf("[DISPLAY] errors: sensors=%d radio=%d\n",
                  (errorPages >> SENSORS_PAGE) & 1, (errorPages >> STATUS_PAGE) & 1);
    loggedErrors = errorPages;
  }
  const bool wasOn = screen.isOn();
  if (!screen.update(M5.BtnA.wasPressed(), errorPages, millis()))
    return false;
  if (screen.isOn() != wasOn)
    Serial.printf("[DISPLAY] %s\n", wasOn ? "off" : "on");
  if (!screen.isOn())
    M5.Display.sleep(); // backlight and panel off
  else if (!wasOn)
    M5.Display.wakeup();
  return screen.isOn();
}

static void drawRow(int row, uint16_t color, const char *format, ...)
{
  char text[24];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);

  // Padding with an opaque background overwrites the old text without flicker.
  M5.Display.setTextColor(color, TFT_BLACK);
  M5.Display.setCursor(0, row * 16);
  M5.Display.printf("%-10.10s", text);
}

static void drawSensor(int row, const char *label, const SensorState &s, bool ok)
{
  if (!s.seen)
  {
    drawRow(row, TFT_RED, "%-3s    --%%", label);
    drawRow(row + 1, TFT_RED, "  --.-C");
    drawRow(row + 2, TFT_RED, "  --.-%%");
    drawRow(row + 3, TFT_RED, "   --dBm");
    return;
  }
  const bool lowBattery = s.reading.battery < config::LOW_BATTERY_PERCENT;
  drawRow(row, ok && !lowBattery ? TFT_WHITE : TFT_RED, "%-3s   %3d%%", label, s.reading.battery);
  drawRow(row + 1, ok ? TFT_YELLOW : TFT_RED, " %5.1fC", s.reading.temperature * 0.01f);
  drawRow(row + 2, ok ? TFT_CYAN : TFT_RED, " %5.1f%%", s.reading.humidity * 0.01f);
  drawRow(row + 3, ok ? TFT_GREEN : TFT_RED, " %4ddBm", s.rssi);
}

static void drawSensorsPage(const SensorState &outdoor, bool outOk,
                            const SensorState &indoor, bool inOk)
{
  drawSensor(0, "OUT", outdoor, outOk);
  drawSensor(4, "IN", indoor, inOk);
}

static void drawStatusPage(bool sensorsOk, float inHumidity, float outHumidity,
                           float outConverted, char status, uint32_t now)
{
  drawRow(0, radio.online() ? TFT_GREEN : TFT_RED, "LORA %s  %c",
          radio.online() ? "OK" : "--", status);
  drawRow(1, TFT_WHITE, "TX: %6lu", (unsigned long)(radio.sentCount() % 1000000));
  drawRow(2, radio.failedCount() ? TFT_YELLOW : TFT_WHITE, "ERR:%6lu",
          (unsigned long)(radio.failedCount() % 1000000));

  if (radio.sentCount() == 0)
  {
    drawRow(3, now < config::RECEIVER_WATCHDOG_MS ? TFT_WHITE : TFT_RED, "AGO:    --");
  }
  else
  {
    const uint32_t ageMs = now - radio.lastSentMs();
    const uint32_t ageS = ageMs / 1000;
    const bool inMinutes = ageS > 999;
    drawRow(3, ageMs < config::RECEIVER_WATCHDOG_MS ? TFT_WHITE : TFT_RED, "AGO:%5lu%c",
            (unsigned long)(inMinutes ? ageS / 60 : ageS), inMinutes ? 'm' : 's');
  }

  drawRow(4, fanOn ? TFT_GREEN : TFT_WHITE, "FAN    %3s", fanOn ? "ON" : "OFF");
  if (!sensorsOk)
  {
    drawRow(5, TFT_RED, "IN:  --.-%%");
    drawRow(6, TFT_RED, "OUT --> --");
    drawRow(7, TFT_RED, "DIF:  --.-");
    return;
  }
  // IN and DIF are green when they let the fan run. It needs both.
  drawRow(5, indoorAllowsFan(fanOn, inHumidity, fanLimits) ? TFT_GREEN : TFT_WHITE,
          "IN:  %4.1f%%", inHumidity);
  // Received value > value at the indoor temperature.
  drawRow(6, TFT_CYAN, outConverted < 99.5f ? "OUT%3.0f>%2.0f%%" : "OUT%3.0f>%3.0f",
          outHumidity, outConverted);
  const float diff = inHumidity - outConverted;
  drawRow(7, diffAllowsFan(fanOn, diff, fanLimits) ? TFT_GREEN : TFT_WHITE,
          "DIF: %+5.1f", diff);
}

static void drawResetReason()
{
  const char *name = "OTHER"; // includes the reset after flashing over USB
  bool fault = false;
  switch (esp_reset_reason())
  {
  case ESP_RST_POWERON:
    name = "POWER";
    break;
  case ESP_RST_SW:
    name = "SOFT";
    break;
  case ESP_RST_PANIC:
    name = "PANIC";
    fault = true;
    break;
  case ESP_RST_INT_WDT:
  case ESP_RST_TASK_WDT:
  case ESP_RST_WDT:
    name = "WDT";
    fault = true;
    break;
  case ESP_RST_BROWNOUT:
    name = "BROWN";
    fault = true;
    break;
  default:
    break;
  }
  drawRow(2, fault ? TFT_RED : TFT_WHITE, "RST: %5s", name);
}

static void drawAge(int row, const char *label, const SensorState &s, bool ok, uint32_t now)
{
  if (!s.seen)
    drawRow(row, TFT_RED, "%-3s    --s", label);
  else
    drawRow(row, ok ? TFT_WHITE : TFT_RED, "%-3s%6lus", label,
            (unsigned long)((now - s.lastSeenMs) / 1000 % 1000000));
}

static void drawDiagnosticsPage(const SensorState &outdoor, bool outOk,
                                const SensorState &indoor, bool inOk, uint32_t now)
{
  // esp_timer does not overflow after 49 days, unlike millis().
  char uptime[16];
  formatUptime(uptime, (uint32_t)(esp_timer_get_time() / 1000000));
  drawRow(0, TFT_WHITE, "FW %7s", config::FIRMWARE_VERSION);
  drawRow(1, TFT_WHITE, "UP %s", uptime);
  drawResetReason();
  drawAge(3, "OUT", outdoor, outOk, now);
  drawAge(4, "IN", indoor, inOk, now);
  // Fan start and stop levels, to compare with DIF, and its power now.
  drawRow(5, TFT_CYAN, "HYST %+g/%+g", config::HUM_DIFF_ON, config::HUM_DIFF_OFF);
  drawRow(6, fanOn ? TFT_GREEN : TFT_WHITE, "PWM   %3u%%", fanPowerPercent());
  // Lowest free memory since startup. It should settle, not keep falling.
  drawRow(7, TFT_WHITE, "MEM %5luk", (unsigned long)(ESP.getMinFreeHeap() / 1024));
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
// No confirmed transmission for longer than the receiver tolerates.
static bool radioFailed(uint32_t now)
{
  return now - radio.lastSentMs() >= config::RECEIVER_WATCHDOG_MS;
}

static bool isFresh(const SensorState &s, uint32_t now)
{
  return s.seen && now - s.lastSeenMs < config::SENSOR_TIMEOUT_MS;
}

void setup()
{
  // Hold the fan off before anything else.
  ledcSetup(config::FAN_PWM_CHANNEL, config::FAN_PWM_FREQ_HZ, config::FAN_PWM_RESOLUTION_BITS);
  ledcWrite(config::FAN_PWM_CHANNEL, 0);
  ledcAttachPin(config::FAN_PIN, config::FAN_PWM_CHANNEL);

  holdRadioPins();

  esp_task_wdt_init(config::WATCHDOG_SECONDS, true);
  esp_task_wdt_add(NULL);

  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  M5.begin(cfg);
  M5.Display.setBrightness(config::DISPLAY_BRIGHTNESS);
  M5.Display.setRotation(2);
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setTextSize(2);

  // The radio is configured from loop(), so a missing module blocks nothing.
  startRadioSerial();

  sensorsMutex = xSemaphoreCreateMutex();
  thermometers.begin();
  if (sensorsMutex == NULL ||
      xTaskCreate(bleTask, "bleTask", 10000, NULL, 1, NULL) != pdPASS)
  {
    Serial.println("[ERROR] Not enough memory to start BLE, restarting");
    delay(2000);
    ESP.restart();
  }
}

void loop()
{
  static uint32_t lastControlMs = 0;
  static uint32_t lastTxMs = 0;
  static bool firstTx = true;

  esp_task_wdt_reset();
  updateRadio();
  const bool drawNow = updateScreen();
  delay(5); // also the time the panel needs after waking up

  if (!drawNow && millis() - lastControlMs < config::CONTROL_INTERVAL_MS)
    return;
  lastControlMs = millis();

  xSemaphoreTake(sensorsMutex, portMAX_DELAY);
  const SensorState outdoor = sensors[OUTDOOR];
  const SensorState indoor = sensors[INDOOR];
  xSemaphoreGive(sensorsMutex);

  // Read the clock after the copy, so that no reading is newer than "now".
  const uint32_t now = millis();
  const bool outOk = isFresh(outdoor, now);
  const bool inOk = isFresh(indoor, now);

  const float inHumidity = indoor.reading.humidity * 0.01f;
  const float outHumidity = outdoor.reading.humidity * 0.01f;
  const float outConverted = outdoorHumidityIndoors(
      outdoor.reading.temperature * 0.01f, outHumidity, indoor.reading.temperature * 0.01f);
  if (outOk && inOk)
    setFan(fanShouldRun(fanOn, inHumidity, outConverted, fanLimits), "humidity");
  else
    setFan(false, "missing sensor data");

  const char status = statusCode(outOk, inOk, fanOn);

  // Sensors get the same time after startup as when they stop being heard.
  errorPages = 0;
  if (now >= config::SENSOR_TIMEOUT_MS && !(outOk && inOk))
    errorPages |= 1 << SENSORS_PAGE;
  if (radioFailed(now))
    errorPages |= 1 << STATUS_PAGE;

  if (screen.isOn())
  {
    if (screen.page() == SENSORS_PAGE)
      drawSensorsPage(outdoor, outOk, indoor, inOk);
    else if (screen.page() == STATUS_PAGE)
      drawStatusPage(outOk && inOk, inHumidity, outHumidity, outConverted, status, now);
    else
      drawDiagnosticsPage(outdoor, outOk, indoor, inOk, now);
  }

  // If the radio is not ready, the frame waits and is built with fresh data.
  const uint32_t txWait = firstTx ? config::FIRST_TX_DELAY_MS : config::TX_INTERVAL_MS;
  if (now - lastTxMs < txWait || !radio.ready())
    return;

  char frame[FRAME_LEN + 1];
  if (!buildFrame(frame, outdoor.reading, indoor.reading, status))
  {
    Serial.println("[ERROR] Frame has an unexpected length, not sent");
  }
  else
  {
    Serial.printf("[LORA] sending %s\n", frame);
    radio.send(frame, now);
  }
  lastTxMs = now;
  firstTx = false;
}
