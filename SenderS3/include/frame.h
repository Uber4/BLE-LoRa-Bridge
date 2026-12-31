#pragma once

// LoRa payload shared with the ESPHome receiver. Always 23 ASCII characters:
//
//   1 TTT HHH BB 2 TTT HHH BB F CCCC
//
//   1 / 2  outdoor / indoor record
//   TTT    temperature in 0.1 C ("-55" is -5.5 C)
//   HHH    relative humidity in 0.1 %
//   BB     battery in %
//   F      status: R fan running, S fan stopped, I indoor sensor failed,
//          O outdoor sensor failed, D no data
//   CCCC   CRC-16/CCITT-FALSE of the first 19 characters, in hex

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

constexpr size_t FRAME_BODY_LEN = 19;
constexpr size_t FRAME_LEN = FRAME_BODY_LEN + 4;

struct Reading
{
  int16_t temperature = 0; // 0.01 C
  uint16_t humidity = 0;   // 0.01 %
  uint8_t battery = 0;     // %
};

inline uint16_t crc16(const char *data, size_t len)
{
  uint16_t crc = 0xFFFF;
  while (len--)
  {
    crc ^= (uint16_t)((uint8_t)*data++) << 8;
    for (uint8_t i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

inline int clampInt(int value, int low, int high)
{
  return value < low ? low : (value > high ? high : value);
}

// 0.01 units to 0.1 units, rounding half away from zero.
inline int toTenths(int hundredths)
{
  return (hundredths + (hundredths < 0 ? -5 : 5)) / 10;
}

inline char statusCode(bool outOk, bool inOk, bool fanOn)
{
  if (!outOk && !inOk)
    return 'D';
  if (!inOk)
    return 'I';
  if (!outOk)
    return 'O';
  return fanOn ? 'R' : 'S';
}

// Values are limited to what three (or two) characters can hold. A longer
// field would make the receiver discard the whole frame.
inline bool buildFrame(char (&out)[FRAME_LEN + 1], const Reading &outdoor,
                       const Reading &indoor, char status)
{
  char buf[64];
  const Reading *r[2] = {&outdoor, &indoor};
  int len = 0;
  for (int i = 0; i < 2; i++)
    len += snprintf(buf + len, sizeof(buf) - len, "%d%03d%03d%02d", i + 1,
                    clampInt(toTenths(r[i]->temperature), -99, 999),
                    clampInt(toTenths(r[i]->humidity), 0, 999),
                    clampInt(r[i]->battery, 0, 99));
  buf[len++] = status;
  if (len != (int)FRAME_BODY_LEN)
    return false;
  snprintf(buf + len, sizeof(buf) - len, "%04X", (unsigned)crc16(buf, len));
  snprintf(out, sizeof(out), "%.*s", (int)FRAME_LEN, buf);
  return true;
}
