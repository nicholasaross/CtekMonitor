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

class ChargeLog {
 public:
  void add(const char *line);   // one line of /ctek/changes.jsonl, in order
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
  void close(Charge &c);        // works out the lengths of a charge's stages

  int lines_ = 0, charges_ = 0, boot_ = 0;
  bool finished_ = false;
  long prevUptime_ = -1;
  bool haveLastTimed_ = false, lastOn_ = false;
  int lastBoot_ = 0;
  bool haveCur_ = false;
  Charge cur_;
  std::vector<Length> lengths_[9];   // by step, oldest first
};

}  // namespace ctek
