#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// Always 7 characters up to 999 days: "  4h07m" or "  1d04h".
inline void formatUptime(char (&out)[16], uint32_t seconds)
{
  const unsigned long minutes = seconds / 60, hours = minutes / 60;
  if (hours < 24)
    snprintf(out, sizeof(out), "%3luh%02lum", hours, minutes % 60);
  else
    snprintf(out, sizeof(out), "%3lud%02luh", hours / 24, hours % 24);
}

// Page shown and automatic switch-off, driven by the button and by errors.
// It has no Arduino dependency, so it can be tested on a PC.
class ScreenControl
{
public:
  static constexpr uint8_t PAGE_COUNT = 3;

  // offAfterMs = 0 keeps the display always on.
  explicit ScreenControl(uint32_t offAfterMs) : _offAfterMs(offAfterMs) {}

  bool isOn() const { return _on; }
  uint8_t page() const { return _page; }

  // Call often. Bit n of errorPages means that page n shows an error.
  // - A new error turns the display on at its page. It stays on until
  //   offAfterMs after the last error is solved. If the user leaves another
  //   page open for offAfterMs, it goes back to the error.
  // - If a solved error comes back for a moment before the display goes off,
  //   its page is shown again but the time is not restarted. Otherwise an
  //   intermittent error would keep the display on forever.
  // - A press shows the next page. If the display is off, it turns it on at
  //   the page with an error, or at the first one.
  // Returns true when the page or the power changes.
  bool update(bool buttonPressed, uint8_t errorPages, uint32_t now)
  {
    const uint8_t newErrors = errorPages & (uint8_t)~_errorPages;
    if (newErrors != 0)
    {
      const bool known = (newErrors & (uint8_t)~_shownErrors) == 0;
      _relapse = known && (_errorPages == 0 || _relapse);
      _shownErrors |= newErrors;
    }
    if (buttonPressed)
      _relapse = false;
    if (_errorPages != 0 && errorPages == 0 && !_relapse)
      _lastEventMs = now; // all solved
    _errorPages = errorPages;
    if (newErrors != 0 || buttonPressed)
    {
      if (newErrors != 0)
        _page = firstPage(newErrors);
      else
        _page = _on ? (uint8_t)((_page + 1) % PAGE_COUNT) : firstPage(errorPages);
      if (!_relapse)
        _lastEventMs = now;
      _on = true;
      return true;
    }
    if (_on && _offAfterMs != 0 && now - _lastEventMs >= _offAfterMs)
    {
      if (errorPages == 0)
      {
        _on = false;
        _shownErrors = 0;
        return true;
      }
      _relapse = false; // it lasts: count again from when it is solved
      if (!(errorPages & (1u << _page)))
      {
        _page = firstPage(errorPages);
        return true;
      }
    }
    return false;
  }

private:
  // Lowest page in the mask, or 0 if it is empty.
  static uint8_t firstPage(uint8_t pages)
  {
    for (uint8_t i = 0; i < PAGE_COUNT; i++)
      if (pages & (1u << i))
        return i;
    return 0;
  }

  uint32_t _offAfterMs;
  uint32_t _lastEventMs = 0;
  uint8_t _errorPages = 0;
  uint8_t _shownErrors = 0; // errors seen since the display was last off
  bool _relapse = false;    // the current error was solved a moment ago
  uint8_t _page = 0;
  bool _on = true;
};
