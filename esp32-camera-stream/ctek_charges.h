// ctek_charges.h - splits the card's change log into charges, for /charges.json: how long each
// stage took, and the current charge's stages. The CYD display learns stage lengths from it.
//
// The rules are the charges page's splitCharges (in the .ino, between //<charges-js> markers);
// tools/test-charges.js checks the two agree. No Arduino code here, so it also builds on a PC.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ctek {

struct ChargeStage {
  int step = 0;
  std::string stage;         // its name, e.g. "Bulk"
  std::string time;          // when it began, as in the log ("2026-12-12T17:32:47+00:00")
  int64_t start = 0;         // the same, in seconds since 1970 (UTC)
  bool exact = false;        // its change was seen; false: it began by then
};

// Changes logged before the ESP32's clock was set have no time. They are placed by their uptime,
// from the first later line of the same boot that has a time, or from anchor() for the boot still
// running.
class ChargeLog {
 public:
  void add(const char *line);   // one line of /ctek/changes.jsonl, in order
  // The ESP32's clock and uptime now ("2026-12-20T13:20:00+00:00", 690): places the log's last
  // changes still without a time, if they're from the boot still running. Call before finish().
  void anchor(const std::string &time, long uptime);
  void finish();                // after the last line
  // {"lines":..,"charges":..,"lengths":{"4":[[time,seconds,program],...]},"current":{...}|null}:
  // lengths are stages seen to begin and end, and ended by the next stage, the newest perStep for
  // each step; current is the charge still going at the end of the log, if any.
  std::string json(size_t perStep = 10) const;

 private:
  struct Charge {
    std::string mode, last;     // program (the latest), and the time of its latest reading
    int boot = 0, step = 0;
    std::vector<ChargeStage> stages;
    int64_t end = 0;
    bool ended = false, endExact = false;
  };
  struct Length {
    std::string time, mode;
    int64_t seconds;
  };
  struct Reading {              // what the splitting needs from one valid line
    int step = 0;
    bool on = false;            // a step lit and the power light on
    std::string stage, mode;
    long uptime = -1;
  };
  static constexpr size_t kMaxPending = 64;   // untimed changes kept per boot (the newest)

  void place(const Reading &r, const std::string &time, int64_t t);   // a change whose time is known
  void placePending(int64_t offset, const std::string &zoneFrom);    // at offset + uptime
  void close(Charge &c);        // works out the lengths of a charge's stages

  int lines_ = 0, charges_ = 0, boot_ = 0;
  bool finished_ = false;
  long prevUptime_ = -1, prevSeq_ = -1;
  std::vector<Reading> pending_;   // this boot's changes from before its clock was set
  bool haveLastTimed_ = false, lastOn_ = false;
  int lastBoot_ = 0;
  bool haveCur_ = false;
  Charge cur_;
  std::vector<Length> lengths_[9];   // by step, oldest first
};

}  // namespace ctek
