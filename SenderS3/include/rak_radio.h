#pragma once

// Non-blocking, transmit-only driver for a RAK3172 in LoRa P2P mode.
// It has no Arduino dependency, so it can be tested on a PC: feed it the
// received lines with onLine() and call tick() often.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct RadioSettings
{
  uint32_t freqHz;
  int sf;
  int bwKhz;
  int codingRate;
  int preamble;
  int powerDbm;
  uint8_t maxTxFailures;
};

class RakRadio
{
public:
  using TextFn = void (*)(const char *);

  static constexpr uint32_t BOOT_WAIT_MS = 2000;
  static constexpr uint32_t REPLY_TIMEOUT_MS = 3000;
  static constexpr uint32_t TX_DONE_TIMEOUT_MS = 3000;
  static constexpr uint32_t RETRY_WAIT_MS = 10000;
  static constexpr uint32_t RESTART_WAIT_MS = 3000;
  static constexpr uint8_t INIT_FAILURES_BEFORE_RESET = 3;

  // writeCommand must append the line ending.
  RakRadio(const RadioSettings &settings, TextFn writeCommand, TextFn log)
      : _cfg(settings), _write(writeCommand), _log(log) {}

  // Configured and idle.
  bool ready() const { return _step == Step::Ready; }
  // Configured, idle or transmitting.
  bool online() const { return _step >= Step::Ready; }

  // Totals since startup. "Sent" means that the module confirmed the
  // transmission, not that the receiver got it.
  uint32_t sentCount() const { return _sentCount; }
  uint32_t failedCount() const { return _failedCount; }
  // Time of the last confirmed transmission. 0 if there was none.
  uint32_t lastSentMs() const { return _lastSentMs; }

  // Starts a transmission. Returns false if the radio is not ready.
  bool send(const char *payload, uint32_t now)
  {
    char cmd[96] = "AT+PSEND=";
    size_t pos = strlen(cmd);
    const size_t len = strlen(payload);
    if (!ready() || len == 0 || pos + 2 * len >= sizeof(cmd))
      return false;
    for (size_t i = 0; i < len; i++, pos += 2)
      snprintf(cmd + pos, sizeof(cmd) - pos, "%02x", (unsigned)(uint8_t)payload[i]);
    _txDone = false;
    _step = Step::Send;
    issue(cmd, now);
    return true;
  }

  // One line from the module, without line ending.
  void onLine(const char *line)
  {
    if (*line == '\0')
      return;
    if (strncmp(line, "+EVT:TXP2P", 10) == 0)
      _txDone = true;
    if (!_awaiting || _reply != Reply::None || strncmp(line, "+EVT:", 5) == 0)
      return;
    if (strcmp(line, "OK") == 0)
    {
      _reply = Reply::Ok;
      return;
    }
    const bool wrongMode = strcmp(line, "AT_MODE_NO_SUPPORT") == 0 ||
                           strcmp(line, "AT_MODE_ERROR") == 0;
    if (wrongMode)
      _reply = Reply::WrongMode;
    else if (strstr(line, "ERROR") != nullptr)
      _reply = Reply::Error;
    // Errors and answers to the queries (firmware version, active settings).
    logf("module: %s", line);
  }

  void tick(uint32_t now)
  {
    const uint32_t elapsed = now - _since;
    if (_step == Step::Ready)
      return;
    if (_step == Step::WaitDone)
    {
      if (_txDone)
      {
        _txFailures = 0;
        _sentCount++;
        _lastSentMs = now;
        _step = Step::Ready;
        _log("frame transmitted");
      }
      else if (elapsed >= TX_DONE_TIMEOUT_MS)
        txFailed("no transmission confirmation", now);
      return;
    }
    if (!_awaiting)
    {
      if (elapsed >= _wait)
        issueStep(now);
      return;
    }
    if (_reply == Reply::None && elapsed < REPLY_TIMEOUT_MS)
      return;
    _awaiting = false;
    handleReply(_reply, now);
  }

private:
  enum class Step : uint8_t
  {
    Probe,
    StopRx,
    P2pMode,
    Version,
    ConfigKhz,
    ConfigIndex,
    Query,
    Ready,
    Send,
    WaitDone
  };
  enum class Reply : uint8_t
  {
    None,
    Ok,
    WrongMode,
    Error
  };

  void logf(const char *fmt, const char *arg)
  {
    char buf[160];
    snprintf(buf, sizeof(buf), fmt, arg);
    _log(buf);
  }

  void issue(const char *cmd, uint32_t now)
  {
    _reply = Reply::None;
    _awaiting = true;
    _since = now;
    _write(cmd);
  }

  void next(Step step, uint32_t wait, uint32_t now)
  {
    _step = step;
    _wait = wait;
    _since = now;
  }

  void issueConfig(int bandwidth, uint32_t now)
  {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "AT+P2P=%lu:%d:%d:%d:%d:%d", (unsigned long)_cfg.freqHz,
             _cfg.sf, bandwidth, _cfg.codingRate, _cfg.preamble, _cfg.powerDbm);
    issue(cmd, now);
  }

  void issueStep(uint32_t now)
  {
    switch (_step)
    {
    case Step::Probe:
      issue("AT", now);
      break;
    case Step::StopRx:
      issue("AT+PRECV=0", now);
      break;
    case Step::P2pMode:
      issue("AT+NWM=0", now);
      break;
    case Step::Version:
      issue("AT+VER=?", now);
      break;
    case Step::ConfigKhz:
      issueConfig(_cfg.bwKhz, now);
      break;
    case Step::ConfigIndex:
      issueConfig(_cfg.bwKhz == 125 ? 0 : (_cfg.bwKhz == 250 ? 1 : 2), now);
      break;
    case Step::Query:
      issue("AT+P2P=?", now);
      break;
    default:
      break;
    }
  }

  void handleReply(Reply reply, uint32_t now)
  {
    const bool ok = reply == Reply::Ok;
    switch (_step)
    {
    case Step::Probe:
      ok ? next(Step::StopRx, 200, now) : initFailed(now);
      break;
    case Step::StopRx:
      // Accepted only in P2P mode, so the mode change can be skipped.
      if (ok)
        next(Step::Version, 200, now);
      else if (reply == Reply::WrongMode)
        next(Step::P2pMode, 200, now);
      else
        initFailed(now);
      break;
    case Step::P2pMode:
      // Changing the network mode may restart the module.
      ok ? next(Step::Version, RESTART_WAIT_MS, now) : initFailed(now);
      break;
    case Step::Version: // informative only
      next(Step::ConfigKhz, 200, now);
      break;
    case Step::ConfigKhz:
      // RUI3 documents the bandwidth both in kHz and as an index. Try the
      // index if this firmware rejects kHz.
      if (ok)
        next(Step::Query, 200, now);
      else if (reply == Reply::Error)
        next(Step::ConfigIndex, 200, now);
      else
        initFailed(now);
      break;
    case Step::ConfigIndex:
      ok ? next(Step::Query, 200, now) : initFailed(now);
      break;
    case Step::Query: // informative only
      _initFailures = 0;
      _txFailures = 0;
      _step = Step::Ready;
      _log("radio ready");
      break;
    case Step::Send:
      if (ok)
        next(Step::WaitDone, 0, now);
      else
        txFailed(reply == Reply::None ? "no reply to send" : "send rejected", now);
      break;
    default:
      break;
    }
  }

  void initFailed(uint32_t now)
  {
    _log("setup failed, retrying in 10 s");
    if (++_initFailures >= INIT_FAILURES_BEFORE_RESET)
    {
      _log("restarting the module");
      _initFailures = 0;
      _write("ATZ");
    }
    next(Step::Probe, RETRY_WAIT_MS, now);
  }

  void txFailed(const char *reason, uint32_t now)
  {
    logf("transmission failed: %s", reason);
    _failedCount++;
    if (++_txFailures < _cfg.maxTxFailures)
    {
      _step = Step::Ready;
      return;
    }
    _log("too many failures, configuring the radio again");
    _txFailures = 0;
    next(Step::Probe, 0, now);
  }

  RadioSettings _cfg;
  TextFn _write;
  TextFn _log;
  Step _step = Step::Probe;
  Reply _reply = Reply::None;
  bool _awaiting = false;
  bool _txDone = false;
  uint32_t _since = 0;
  uint32_t _wait = BOOT_WAIT_MS;
  uint8_t _initFailures = 0;
  uint8_t _txFailures = 0;
  uint32_t _sentCount = 0;
  uint32_t _failedCount = 0;
  uint32_t _lastSentMs = 0;
};
