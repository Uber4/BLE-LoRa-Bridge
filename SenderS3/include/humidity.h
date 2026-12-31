#pragma once

#include <math.h>

// Highest water vapour pressure that air can hold at a temperature (C), in
// hPa, using the Magnus formula.
inline float saturationPressure(float tempC)
{
  return 6.112f * expf(17.62f * tempC / (243.12f + tempC));
}

// Relative humidity (%) that the outdoor air would have at the indoor
// temperature. Its water does not change, but warmer air can hold more.
// It is above 100 if part of the water would condense.
inline float outdoorHumidityIndoors(float outTempC, float outHumidity, float inTempC)
{
  return outHumidity * saturationPressure(outTempC) / saturationPressure(inTempC);
}

struct FanLimits
{
  float diffOn, diffOff; // indoor minus converted outdoor humidity, in points
  float inMin;           // indoor humidity, in %, 0 to ignore it
};

// Whether each value lets the fan run, given its current state.
inline bool diffAllowsFan(bool running, float diff, const FanLimits &l)
{
  return running ? diff > l.diffOff : diff >= l.diffOn;
}

inline bool indoorAllowsFan(bool running, float inHumidity, const FanLimits &l)
{
  if (l.inMin <= 0)
    return true;
  return running ? inHumidity > l.inMin : inHumidity >= l.inMin + (l.diffOn - l.diffOff);
}

// Next fan state. Both values must allow it.
inline bool fanShouldRun(bool running, float inHumidity, float outConverted, const FanLimits &l)
{
  return diffAllowsFan(running, inHumidity - outConverted, l) &&
         indoorAllowsFan(running, inHumidity, l);
}
