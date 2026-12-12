// ctek_charges.cpp - splits the card's change log into charges (see ctek_charges.h).
#include "ctek_charges.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ctek {

namespace {

// After "key": in a log line, or nullptr. The log's lines are the firmware's own flat JSON.
const char *after(const char *line, const char *key) {
  char pat[24];
  snprintf(pat, sizeof pat, "\"%s\":", key);
  const char *p = strstr(line, pat);
  return p ? p + strlen(pat) : nullptr;
}

bool text(const char *line, const char *key, std::string &out) {
  const char *p = after(line, key);
  if (!p || *p != '"') return false;
  const char *e = strchr(p + 1, '"');
  if (!e) return false;
  out.assign(p + 1, e);
  return true;
}

bool number(const char *line, const char *key, long &out) {
  const char *p = after(line, key);
  if (!p) return false;
  char *e;
  out = strtol(p, &e, 10);
  return e != p;
}

bool isTrue(const char *line, const char *key) {
  const char *p = after(line, key);
  return p && strncmp(p, "true", 4) == 0;
}

int64_t daysFromCivil(int y, int m, int d) {   // days since 1970-01-01 (Howard Hinnant's method)
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = (int)(y - era * 400);
  const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

// "2026-12-12T17:32:47+00:00" (or with "Z", or no zone) to seconds since 1970, UTC.
bool parseTime(const std::string &s, int64_t &out) {
  int y, mo, d, h, mi, se;
  if (sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6) return false;
  int64_t t = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
  int oh = 0, om = 0;
  if (s.size() >= 25 && (s[19] == '+' || s[19] == '-') && sscanf(s.c_str() + 20, "%2d:%2d", &oh, &om) == 2)
    t -= (s[19] == '-' ? -1 : 1) * (oh * 3600 + om * 60);
  out = t;
  return true;
}

std::string esc(const std::string &s) {
  std::string o;
  for (char ch : s) {
    if (ch == '"' || ch == '\\') o += '\\';
    if ((unsigned char)ch >= 0x20) o += ch;
  }
  return o;
}

}  // namespace

void ChargeLog::add(const char *line) {
  lines_++;
  long up;
  if (number(line, "uptime", up)) {
    if (prevUptime_ >= 0 && up < prevUptime_) boot_++;   // the ESP32 restarted
    prevUptime_ = up;
  }
  std::string time;
  int64_t t;
  if (!isTrue(line, "valid") || !text(line, "time", time) || !parseTime(time, t)) return;   // no clock yet
  long step = 0;
  number(line, "step", step);
  std::string power;
  text(line, "power", power);
  const bool on = step >= 1 && power != "off";

  bool dropped = false;
  if (haveCur_ && (!on || step < cur_.step)) {
    dropped = on;
    cur_.end = t;
    cur_.ended = true;
    cur_.endExact = cur_.boot == boot_;
    close(cur_);
    charges_++;
    haveCur_ = false;
  }
  if (on) {
    std::string stage, mode;
    text(line, "stage", stage);
    text(line, "mode", mode);
    if (!haveCur_) {
      const bool seen = haveLastTimed_ && lastBoot_ == boot_ && (!lastOn_ || dropped);
      cur_ = Charge();
      cur_.step = (int)step;
      cur_.stages.push_back({(int)step, stage, time, t, seen && step <= 2});
      haveCur_ = true;
    } else if (step > cur_.step) {
      cur_.stages.push_back({(int)step, stage, time, t, cur_.boot == boot_});
      cur_.step = (int)step;
    }
    cur_.boot = boot_;
    cur_.mode = mode;
    cur_.last = time;
  }
  haveLastTimed_ = true;
  lastOn_ = on;
  lastBoot_ = boot_;
}

void ChargeLog::close(Charge &c) {
  // Steps light cumulatively, so one can light a moment before the next: not a stage of its own.
  std::vector<ChargeStage> kept;
  for (size_t i = 0; i < c.stages.size(); i++)
    if (!(i + 1 < c.stages.size() && c.stages[i + 1].start - c.stages[i].start < 15)) kept.push_back(c.stages[i]);
  c.stages.swap(kept);
  // A length counts only if the stage was seen to begin and to end, and the next stage ended it:
  // the last stage ends with the charge, often by unplugging, which says nothing about the charger.
  for (size_t i = 0; i + 1 < c.stages.size(); i++) {
    const ChargeStage &s = c.stages[i], &n = c.stages[i + 1];
    if (s.exact && n.exact && s.step >= 1 && s.step <= 8) lengths_[s.step].push_back({s.time, c.mode, n.start - s.start});
  }
}

void ChargeLog::finish() {
  if (finished_) return;
  finished_ = true;
  if (haveCur_) {   // still charging at the end of the log: its finished stages count too
    charges_++;
    close(cur_);
  }
}

std::string ChargeLog::json(size_t perStep) const {
  std::string o = "{\"lines\":" + std::to_string(lines_) + ",\"charges\":" + std::to_string(charges_) + ",\"lengths\":{";
  bool first = true;
  for (int s = 1; s <= 8; s++) {
    const std::vector<Length> &v = lengths_[s];
    if (v.empty()) continue;
    if (!first) o += ",";
    first = false;
    o += "\"" + std::to_string(s) + "\":[";
    const size_t from = v.size() > perStep ? v.size() - perStep : 0;
    for (size_t i = from; i < v.size(); i++) {
      if (i > from) o += ",";
      o += "[\"" + esc(v[i].time) + "\"," + std::to_string((long long)v[i].seconds) + ",\"" + esc(v[i].mode) + "\"]";
    }
    o += "]";
  }
  o += "},\"current\":";
  if (haveCur_) {
    o += "{\"mode\":\"" + esc(cur_.mode) + "\",\"last\":\"" + esc(cur_.last) + "\",\"stages\":[";
    for (size_t i = 0; i < cur_.stages.size(); i++) {
      const ChargeStage &s = cur_.stages[i];
      if (i) o += ",";
      o += "{\"step\":" + std::to_string(s.step) + ",\"stage\":\"" + esc(s.stage) + "\",\"time\":\"" + esc(s.time) +
           "\",\"exact\":" + (s.exact ? "true" : "false") + "}";
    }
    o += "]}";
  } else {
    o += "null";
  }
  return o + "}";
}

}  // namespace ctek
