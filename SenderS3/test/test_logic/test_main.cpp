#include <math.h>
#include <stdlib.h>
#include <string>
#include <vector>
#include <unity.h>

#include "config.h"
#include "frame.h"
#include "humidity.h"
#include "rak_radio.h"
#include "screen.h"

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------------------
// Frame. receiverAccepts() repeats the checks in BLE-Lora-Bridge.yaml.
// ---------------------------------------------------------------------------
static bool receiverAccepts(const std::string &p)
{
  if (p.size() != 23)
    return false;
  uint16_t crc = 0xFFFF;
  for (int i = 0; i < 19; i++)
  {
    crc ^= uint16_t(uint8_t(p[i])) << 8;
    for (int j = 0; j < 8; j++)
      crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
  }
  if (strtoul(p.substr(19).c_str(), nullptr, 16) != crc)
    return false;
  if (p[0] != '1' || p[9] != '2')
    return false;
  for (int i = 0; i < 18; i++)
  {
    if ((i == 1 || i == 10) && p[i] == '-')
      continue;
    if (p[i] < '0' || p[i] > '9')
      return false;
  }
  return std::string("RSIOD").find(p[18]) != std::string::npos;
}

static Reading reading(int t, int h, int b)
{
  Reading r;
  r.temperature = t;
  r.humidity = h;
  r.battery = b;
  return r;
}

static std::string frameOf(const Reading &o, const Reading &i, char status)
{
  char out[FRAME_LEN + 1];
  TEST_ASSERT_TRUE(buildFrame(out, o, i, status));
  return out;
}

static void test_crc_reference_value()
{
  TEST_ASSERT_EQUAL_HEX16(0x29B1, crc16("123456789", 9));
}

static void test_frame_matches_previous_firmware()
{
  // Same formatting code as the v0.1 sender.
  for (int t = -994; t <= 6000; t += 7)
  {
    const int h = (t + 994) % 9990, b = (t + 994) % 101;
    char old[32];
    const int b1 = b == 100 ? 99 : b;
    int len = snprintf(old, sizeof(old), "%1d%03d%03d%02d%1d%03d%03d%02d%c", 1,
                       (int)round(t * 0.1f), (int)round(h * 0.1f), b1, 2,
                       (int)round(2150 * 0.1f), (int)round(5520 * 0.1f), 80, 'R');
    snprintf(old + len, sizeof(old) - len, "%04X", crc16(old, len));
    TEST_ASSERT_EQUAL_STRING(old, frameOf(reading(t, h, b), reading(2150, 5520, 80), 'R').c_str());
  }
}

static void test_extreme_values_are_accepted_by_receiver()
{
  const int temps[] = {-32768, -4000, -1000, -995, -990, -4, 0, 9994, 32767};
  const int hums[] = {0, 5, 9990, 9995, 10000, 65535};
  const int batts[] = {0, 9, 99, 100, 255};
  for (int t : temps)
    for (int h : hums)
      for (int b : batts)
        for (char s : std::string("RSIOD"))
          TEST_ASSERT_TRUE(receiverAccepts(frameOf(reading(t, h, b), reading(t, h, b), s)));
}

static void test_full_humidity_is_limited()
{
  const std::string f = frameOf(reading(1000, 10000, 100), reading(2000, 5000, 80), 'S');
  TEST_ASSERT_EQUAL_STRING("1100999992200500" "80S", f.substr(0, 19).c_str());
}

static void test_status_codes()
{
  TEST_ASSERT_EQUAL('R', statusCode(true, true, true));
  TEST_ASSERT_EQUAL('S', statusCode(true, true, false));
  TEST_ASSERT_EQUAL('I', statusCode(true, false, false));
  TEST_ASSERT_EQUAL('O', statusCode(false, true, false));
  TEST_ASSERT_EQUAL('D', statusCode(false, false, false));
}

// ---------------------------------------------------------------------------
// Fan
// ---------------------------------------------------------------------------
static void test_outdoor_humidity_conversion()
{
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 60, outdoorHumidityIndoors(18, 60, 18));
  // Reference vapour pressures: 26.4 hPa at 22 C and 20.6 hPa at 18 C.
  TEST_ASSERT_FLOAT_WITHIN(0.3f, 76.9f, outdoorHumidityIndoors(22, 60, 18));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0, outdoorHumidityIndoors(5, 0, 18));
}

static const FanLimits LIMITS = {5, 3, 50};

static bool fanStartsWith(float ti, float hi, float to, float ho)
{
  return fanShouldRun(false, hi, outdoorHumidityIndoors(to, ho, ti), LIMITS);
}

// The table in README.md: same readings, except for the outdoor temperature.
static void test_fan_readme_examples()
{
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 53, outdoorHumidityIndoors(16, 60, 18));
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 77, outdoorHumidityIndoors(22, 60, 18));
  TEST_ASSERT_TRUE(fanStartsWith(18, 70, 18, 60));
  TEST_ASSERT_TRUE(fanStartsWith(18, 70, 16, 60));
  TEST_ASSERT_FALSE(fanStartsWith(18, 70, 22, 60)); // would bring water in
}

static void test_fan_difference_hysteresis()
{
  TEST_ASSERT_FALSE(fanShouldRun(false, 70, 65.1f, LIMITS));
  TEST_ASSERT_TRUE(fanShouldRun(false, 70, 65, LIMITS));
  TEST_ASSERT_TRUE(fanShouldRun(true, 70, 66.9f, LIMITS));
  TEST_ASSERT_FALSE(fanShouldRun(true, 70, 67, LIMITS));
}

static void test_fan_indoor_minimum()
{
  TEST_ASSERT_FALSE(fanShouldRun(false, 51.9f, 30, LIMITS));
  TEST_ASSERT_TRUE(fanShouldRun(false, 52, 30, LIMITS));
  TEST_ASSERT_TRUE(fanShouldRun(true, 50.1f, 30, LIMITS));
  TEST_ASSERT_FALSE(fanShouldRun(true, 50, 30, LIMITS));

  const FanLimits noMinimum = {5, 3, 0};
  TEST_ASSERT_TRUE(fanShouldRun(false, 20, 10, noMinimum));
}

// ---------------------------------------------------------------------------
// Radio, against a simulated RAK3172
// ---------------------------------------------------------------------------
static std::vector<std::string> sent;
static void record(const char *cmd) { sent.push_back(cmd); }
static void quiet(const char *) {}

struct Sim
{
  RakRadio radio;
  uint32_t now;
  size_t handled = 0;
  bool alive = true, p2p = true, acceptsKhz = true, confirmsTx = true;

  explicit Sim(uint32_t start = 0)
      : radio(RadioSettings{868000000, 10, 250, 1, 8, 20, 3}, record, quiet), now(start)
  {
    sent.clear();
  }

  void answer(const std::string &cmd)
  {
    if (!alive || cmd == "ATZ")
      return;
    if (cmd == "AT+PRECV=0" && !p2p)
      return radio.onLine("AT_MODE_NO_SUPPORT");
    if (cmd == "AT+NWM=0")
      p2p = true;
    if (cmd.find("AT+P2P=868000000:10:250:") == 0 && !acceptsKhz)
      return radio.onLine("AT_PARAM_ERROR");
    if (cmd == "AT+P2P=?")
      radio.onLine("AT+P2P=868000000:10:1:1:8:20");
    radio.onLine("");
    radio.onLine("OK");
    if (cmd.find("AT+PSEND=") == 0 && confirmsTx)
      radio.onLine("+EVT:TXP2P DONE"); // may arrive before the next tick
  }

  void run(uint32_t ms)
  {
    for (const uint32_t end = now + ms; now != end; now++)
    {
      radio.tick(now);
      while (handled < sent.size())
        answer(std::string(sent[handled++]));
    }
  }

  bool did(const std::string &cmd) const
  {
    for (const auto &s : sent)
      if (s == cmd)
        return true;
    return false;
  }
};

static void test_radio_setup_and_send()
{
  Sim s;
  s.run(10000);
  TEST_ASSERT_TRUE(s.radio.ready());
  TEST_ASSERT_TRUE(s.did("AT+PRECV=0"));
  TEST_ASSERT_TRUE(s.did("AT+P2P=868000000:10:250:1:8:20"));
  TEST_ASSERT_FALSE(s.did("AT+NWM=0"));
  TEST_ASSERT_TRUE(s.radio.send("1-5A", s.now));
  TEST_ASSERT_FALSE(s.radio.send("1-5A", s.now)); // busy
  s.run(100);
  TEST_ASSERT_TRUE(s.radio.ready());
  TEST_ASSERT_TRUE(s.did("AT+PSEND=312d3541"));
}

static void test_radio_switches_from_lorawan_mode()
{
  Sim s;
  s.p2p = false;
  s.run(10000);
  TEST_ASSERT_TRUE(s.did("AT+NWM=0"));
  TEST_ASSERT_TRUE(s.radio.ready());
}

static void test_radio_falls_back_to_bandwidth_index()
{
  Sim s;
  s.acceptsKhz = false;
  s.run(10000);
  TEST_ASSERT_TRUE(s.did("AT+P2P=868000000:10:1:1:8:20"));
  TEST_ASSERT_TRUE(s.radio.ready());
}

static void test_radio_connected_late()
{
  Sim s;
  s.alive = false;
  s.run(60000);
  TEST_ASSERT_FALSE(s.radio.online());
  TEST_ASSERT_FALSE(s.radio.send("x", s.now));
  TEST_ASSERT_TRUE(s.did("ATZ"));
  s.alive = true;
  s.run(30000);
  TEST_ASSERT_TRUE(s.radio.ready());
}

static void test_radio_recovers_after_failed_transmissions()
{
  Sim s;
  s.run(10000);
  s.confirmsTx = false;
  for (int i = 0; i < 3; i++)
  {
    TEST_ASSERT_TRUE(s.radio.ready());
    TEST_ASSERT_TRUE(s.radio.send("x", s.now));
    s.run(3100);
  }
  TEST_ASSERT_FALSE(s.radio.online());
  s.confirmsTx = true;
  s.run(10000);
  TEST_ASSERT_TRUE(s.radio.ready());
}

static void test_radio_survives_millis_overflow()
{
  Sim s(0xFFFFFFFFu - 3000u);
  s.radio.tick(s.now);
  s.run(20000);
  TEST_ASSERT_TRUE(s.radio.ready());
}

static void test_radio_counters()
{
  Sim s;
  s.run(10000);
  TEST_ASSERT_EQUAL_UINT32(0, s.radio.sentCount());
  const uint32_t start = s.now;
  s.radio.send("x", s.now);
  s.run(100);
  TEST_ASSERT_EQUAL_UINT32(1, s.radio.sentCount());
  TEST_ASSERT_EQUAL_UINT32(0, s.radio.failedCount());
  const uint32_t lastSent = s.radio.lastSentMs();
  TEST_ASSERT_TRUE(lastSent >= start && lastSent < s.now);
  s.confirmsTx = false;
  s.radio.send("x", s.now);
  s.run(3100);
  TEST_ASSERT_EQUAL_UINT32(1, s.radio.sentCount());
  TEST_ASSERT_EQUAL_UINT32(1, s.radio.failedCount());
  TEST_ASSERT_EQUAL_UINT32(lastSent, s.radio.lastSentMs());
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------
static void test_screen_button_changes_page()
{
  ScreenControl c(300000);
  TEST_ASSERT_EQUAL(0, c.page());
  TEST_ASSERT_FALSE(c.update(false, 0, 200000)); // never changes by itself
  TEST_ASSERT_EQUAL(0, c.page());
  TEST_ASSERT_TRUE(c.update(true, 0, 200001));
  TEST_ASSERT_EQUAL(1, c.page());
  TEST_ASSERT_TRUE(c.update(true, 0, 200002));
  TEST_ASSERT_EQUAL(2, c.page());
  TEST_ASSERT_TRUE(c.update(true, 0, 200003));
  TEST_ASSERT_EQUAL(0, c.page());
}

static void test_screen_turns_off_and_wakes_up()
{
  ScreenControl c(300000);
  c.update(true, 0, 100000); // restarts the time and shows page 1
  TEST_ASSERT_FALSE(c.update(false, 0, 399999));
  TEST_ASSERT_TRUE(c.update(false, 0, 400000));
  TEST_ASSERT_FALSE(c.isOn());
  TEST_ASSERT_FALSE(c.update(false, 0, 500000)); // reported only once
  TEST_ASSERT_TRUE(c.update(true, 0, 600000));
  TEST_ASSERT_TRUE(c.isOn());
  TEST_ASSERT_EQUAL(0, c.page());
  TEST_ASSERT_FALSE(c.update(false, 0, 899999));
  TEST_ASSERT_TRUE(c.update(false, 0, 900000));
}

static void test_screen_can_stay_on()
{
  ScreenControl c(0);
  TEST_ASSERT_FALSE(c.update(false, 0, 0xFFFFFFFFu));
  TEST_ASSERT_TRUE(c.isOn());
}

static void test_screen_stays_on_during_errors()
{
  ScreenControl c(300000);
  TEST_ASSERT_TRUE(c.update(false, 0, 300000));
  TEST_ASSERT_FALSE(c.isOn());
  TEST_ASSERT_TRUE(c.update(false, 2, 400000)); // turns on at page 1
  TEST_ASSERT_TRUE(c.isOn());
  TEST_ASSERT_EQUAL(1, c.page());
  TEST_ASSERT_FALSE(c.update(false, 2, 5000000)); // stays on
  TEST_ASSERT_TRUE(c.isOn());
  TEST_ASSERT_FALSE(c.update(false, 0, 6000000)); // solved
  TEST_ASSERT_FALSE(c.update(false, 0, 6299999));
  TEST_ASSERT_TRUE(c.update(false, 0, 6300000));
  TEST_ASSERT_FALSE(c.isOn());
}

static void test_screen_turns_off_with_an_intermittent_error()
{
  ScreenControl c(300000);
  c.update(false, 1, 100000);
  c.update(false, 0, 200000); // solved: off at 500000
  c.update(false, 1, 400000); // comes back for a moment
  c.update(false, 0, 410000);
  TEST_ASSERT_FALSE(c.update(false, 0, 499999));
  TEST_ASSERT_TRUE(c.update(false, 0, 500000));
  TEST_ASSERT_FALSE(c.isOn());
  TEST_ASSERT_TRUE(c.update(false, 1, 600000)); // turns on again
  TEST_ASSERT_TRUE(c.isOn());
}

static void test_screen_waits_after_a_long_relapse()
{
  ScreenControl c(300000);
  c.update(false, 1, 100000);
  c.update(false, 0, 200000);
  c.update(false, 1, 400000);
  c.update(false, 1, 500000); // still failing: stays on
  TEST_ASSERT_TRUE(c.isOn());
  c.update(false, 0, 600000); // solved: a full wait again
  TEST_ASSERT_FALSE(c.update(false, 0, 899999));
  TEST_ASSERT_TRUE(c.update(false, 0, 900000));
  TEST_ASSERT_FALSE(c.isOn());
}

static void test_screen_different_error_or_press_restarts_the_time()
{
  ScreenControl c(300000);
  c.update(false, 1, 100000);
  c.update(false, 0, 200000);
  c.update(false, 2, 400000); // another error
  c.update(false, 0, 410000);
  TEST_ASSERT_FALSE(c.update(false, 0, 709999));
  TEST_ASSERT_TRUE(c.isOn());
  c.update(true, 0, 709999);
  TEST_ASSERT_FALSE(c.update(false, 0, 1009998));
  TEST_ASSERT_TRUE(c.update(false, 0, 1009999));
  TEST_ASSERT_FALSE(c.isOn());
}

static void test_screen_returns_to_the_error_page()
{
  ScreenControl c(300000);
  c.update(false, 2, 100000);
  TEST_ASSERT_TRUE(c.update(true, 2, 200000)); // the user looks at page 2
  TEST_ASSERT_EQUAL(2, c.page());
  TEST_ASSERT_FALSE(c.update(false, 2, 499999));
  TEST_ASSERT_TRUE(c.update(false, 2, 500000));
  TEST_ASSERT_EQUAL(1, c.page());
  TEST_ASSERT_TRUE(c.isOn());
  TEST_ASSERT_TRUE(c.update(false, 3, 600000)); // a second error is shown too
  TEST_ASSERT_EQUAL(0, c.page());
}

static std::string uptimeOf(uint32_t seconds)
{
  char out[16];
  formatUptime(out, seconds);
  return out;
}

static void test_uptime_format()
{
  TEST_ASSERT_EQUAL_STRING("  0h00m", uptimeOf(59).c_str());
  TEST_ASSERT_EQUAL_STRING(" 23h59m", uptimeOf(86399).c_str());
  TEST_ASSERT_EQUAL_STRING("  1d00h", uptimeOf(86400).c_str());
  TEST_ASSERT_EQUAL_STRING(" 99d23h", uptimeOf(8639999).c_str());
}

int main()
{
  UNITY_BEGIN();
  RUN_TEST(test_crc_reference_value);
  RUN_TEST(test_frame_matches_previous_firmware);
  RUN_TEST(test_extreme_values_are_accepted_by_receiver);
  RUN_TEST(test_full_humidity_is_limited);
  RUN_TEST(test_status_codes);
  RUN_TEST(test_outdoor_humidity_conversion);
  RUN_TEST(test_fan_readme_examples);
  RUN_TEST(test_fan_difference_hysteresis);
  RUN_TEST(test_fan_indoor_minimum);
  RUN_TEST(test_radio_setup_and_send);
  RUN_TEST(test_radio_switches_from_lorawan_mode);
  RUN_TEST(test_radio_falls_back_to_bandwidth_index);
  RUN_TEST(test_radio_connected_late);
  RUN_TEST(test_radio_recovers_after_failed_transmissions);
  RUN_TEST(test_radio_survives_millis_overflow);
  RUN_TEST(test_radio_counters);
  RUN_TEST(test_screen_button_changes_page);
  RUN_TEST(test_screen_turns_off_and_wakes_up);
  RUN_TEST(test_screen_can_stay_on);
  RUN_TEST(test_screen_stays_on_during_errors);
  RUN_TEST(test_screen_turns_off_with_an_intermittent_error);
  RUN_TEST(test_screen_waits_after_a_long_relapse);
  RUN_TEST(test_screen_different_error_or_press_restarts_the_time);
  RUN_TEST(test_screen_returns_to_the_error_page);
  RUN_TEST(test_uptime_format);
  return UNITY_END();
}
