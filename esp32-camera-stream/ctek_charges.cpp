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

void civilFromDays(int64_t z, int &y, int &m, int &d) {   // the inverse of daysFromCivil
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)((int64_t)yoe + era * 400 + (m <= 2));
}

// Seconds since 1970 (UTC) as a log time in the zone of `like` ("...+01:00", "...Z" or none).
std::string formatTime(int64_t t, const std::string &like) {
  std::string zone;
  int oh = 0, om = 0;
  if (like.size() >= 25 && (like[19] == '+' || like[19] == '-') && sscanf(like.c_str() + 20, "%2d:%2d", &oh, &om) == 2) {
    zone = like.substr(19, 6);
    t += (like[19] == '-' ? -1 : 1) * (oh * 3600 + om * 60);
  } else if (like.size() >= 20 && like[19] == 'Z') {
    zone = "Z";
  }
  int64_t days = t / 86400, secs = t % 86400;
  if (secs < 0) {
    secs += 86400;
    days--;
  }
  int y, m, d;
  civilFromDays(days, y, m, d);
  char out[32];
  snprintf(out, sizeof out, "%04d-%02d-%02dT%02d:%02d:%02d%s", y, m, d, (int)(secs / 3600), (int)(secs / 60 % 60),
           (int)(secs % 60), zone.c_str());
  return out;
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
  long up = -1, seq = -1;
  const bool hasUp = number(line, "uptime", up), hasSeq = number(line, "seq", seq);
  // The ESP32 restarted: its uptime went back, or its count of changes started again (two
  // restarts each logged at uptime 1).
  if ((hasUp && prevUptime_ >= 0 && up < prevUptime_) || (hasSeq && prevSeq_ >= 0 && seq <= prevSeq_)) {
    boot_++;
    pending_.clear();   // changes from before its clock was set that can't be placed now
  }
  if (hasUp) prevUptime_ = up;
  if (hasSeq) prevSeq_ = seq;
  std::string time;
  int64_t t = 0;
  const bool timed = text(line, "time", time) && parseTime(time, t);
  if (timed && hasUp && !pending_.empty()) placePending(t - up, time);   // the clock is set now
  if (!isTrue(line, "valid")) return;
  Reading r;
  long step = 0;
  number(line, "step", step);
  r.step = (int)step;
  std::string power;
  text(line, "power", power);
  r.on = step >= 1 && power != "off";
  text(line, "stage", r.stage);
  text(line, "mode", r.mode);
  r.uptime = hasUp ? up : -1;
  if (!timed) {   // no clock yet: kept until a time for this boot is known
    if (!hasUp) return;
    if (pending_.size() >= kMaxPending) pending_.erase(pending_.begin());
    pending_.push_back(r);
    return;
  }
  place(r, time, t);
}

void ChargeLog::anchor(const std::string &time, long uptime) {
  int64_t t;
  if (!pending_.empty() && parseTime(time, t) && uptime >= pending_.back().uptime) placePending(t - uptime, time);
}

void ChargeLog::placePending(int64_t offset, const std::string &zoneFrom) {
  std::vector<Reading> p;
  p.swap(pending_);
  for (const Reading &r : p) {
    const int64_t t = offset + r.uptime;
    place(r, formatTime(t, zoneFrom), t);
  }
}

void ChargeLog::place(const Reading &r, const std::string &time, int64_t t) {
  const int step = r.step;
  const bool on = r.on;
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
    if (!haveCur_) {
      const bool seen = haveLastTimed_ && lastBoot_ == boot_ && (!lastOn_ || dropped);
      cur_ = Charge();
      cur_.step = step;
      cur_.stages.push_back({step, r.stage, time, t, seen && step <= 2});
      haveCur_ = true;
    } else if (step > cur_.step) {
      cur_.stages.push_back({step, r.stage, time, t, cur_.boot == boot_});
      cur_.step = step;
    }
    cur_.boot = boot_;
    cur_.mode = r.mode;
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
