# ctek_stages.py - when each charging stage began, and when the next might (the CYD display).
#
# Stages follows this charge from the ESP32's /charges.json (or /history) and /status;
# Durations keeps how long each step has taken (seeds from the PC's logs, plus what the CYD
# sees, in flash), for an estimate of when the next stage starts. Part of ctek_client.py, split
# out to keep each module small enough to compile on the board without starving the WiFi
# driver of memory.

import json
import time

try:
    from ctek_config import DEMO
except ImportError:
    DEMO = False

HISTORY_RETRY_MS = 60000  # after a failed /history, wait this long before asking again


def _clock(iso, n=8):
    """'2026-12-12T17:32:05+00:00' -> '17:32:05' (n=8) or '17:32' (n=5); '' if none."""
    return iso[11:11 + n] if iso and len(iso) >= 19 else ""


# --- When each stage began, and when the next might ---

# The step that follows each step. After 5 (Analyse) it's 6 (Recond) only with the Recond option.
NEXT_STEP = {1: 2, 2: 3, 3: 4, 4: 5, 5: 7, 6: 7, 7: 8}
FOLLOWS = {1: (2,), 2: (3,), 3: (4,), 4: (5,), 5: (6, 7), 6: (7,), 7: (8,)}

# How long stages took before the CYD kept its own record, in minutes: from the PC's logs
# (README "The CYD display"). Bulk: 12 Dec, began 17:15-17:20, ended 17:32:47. Absorption:
# 11-12 Dec, ~20:50 to 00:45:43. Analyse: 12 Dec, 00:45:43 to 00:48:44, readings a minute apart.
SEED_MINUTES = {3: (15,), 4: (235,), 5: (3,)}
LEARNED_FILE = "/ctek/learned.json"   # what the CYD has seen since: {step: [[start, seconds]]}
KEEP_LEARNED = 10                     # per step, the newest


def _epoch(iso):
    """'2026-12-12T17:32:47+00:00' -> seconds on MicroPython's clock (local time, as given);
    None without a time."""
    if not iso or len(iso) < 19:
        return None
    try:
        return time.mktime((int(iso[0:4]), int(iso[5:7]), int(iso[8:10]), int(iso[11:13]),
                            int(iso[14:16]), int(iso[17:19]), 0, 0))
    except (ValueError, OverflowError):
        return None


def _hhmm(epoch):
    t = time.localtime(epoch)
    return "%02d:%02d" % (t[3], t[4])


class Durations:
    """How long each step has taken: the seeds above plus what the CYD has seen, kept in flash."""

    def __init__(self):
        try:
            with open(LEARNED_FILE) as f:
                self.learned = json.load(f)
        except (OSError, ValueError):
            self.learned = {}

    def add(self, step, start, seconds):
        seen = self.learned.setdefault(str(step), [])
        if any(s == start for s, _ in seen):
            return
        seen.append([start, seconds])
        del seen[:-KEEP_LEARNED]
        print("learned: step %d took %d min" % (step, seconds // 60))
        try:
            with open(LEARNED_FILE, "w") as f:
                json.dump(self.learned, f)
        except OSError as exc:
            print("can't save durations:", exc)

    def typical(self, step):
        """The median of what's been seen for this step, in seconds; None if nothing has."""
        seen = [m * 60 for m in SEED_MINUTES.get(step, ())] + \
               [s for _, s in self.learned.get(str(step), ())]
        if not seen:
            return None
        seen.sort()
        return seen[len(seen) // 2]


class Stages:
    """When each charging stage began in this charge, oldest first:
    [(step, "HH:MM", exact, start in seconds or None, program, power on)].

    Built from the ESP32's /charges.json, which it works out from its card's log, so it
    outlasts the ESP32's restarts. Failing that (no card, an older firmware, or a reply that
    disagrees with /status), from its /history: its last 100 changes, since it last started.
    Kept up to date from /status in between. A new charge starts when the step goes to 0 or
    drops. `exact` is False for a stage already under way when the record begins: it began by
    that time, not at it.

    A stage seen to begin and end, with the power on and the same program throughout (so not
    the ESP32 reading a bench), teaches `durations` how long that step takes.
    """

    def __init__(self, durations):
        self.durations = durations
        self.list = []
        self._last = None          # the last step /status gave
        self.wanted = True         # /history would help: at start, and at each new stage
        self._next_try = time.ticks_ms()   # not to ask /history again before this

    def _add(self, stages, step, iso, exact, d):
        if step == 0:
            stages.clear()
            return
        if stages and step < stages[-1][0]:
            stages.clear()
        if not stages or step > stages[-1][0]:
            stages.append((step, _clock(iso, 5), exact, _epoch(iso), d.get("mode", "none"),
                           d.get("power") == "on"))

    def _learn(self):
        if DEMO:
            return                  # made-up readings teach nothing
        for a, b in zip(self.list, self.list[1:]):
            if a[2] and b[2] and a[3] and b[3] and b[0] in FOLLOWS.get(a[0], ()) and \
                    a[5] and b[5] and a[4] == b[4] != "none" and b[3] - a[3] >= 60:
                self.durations.add(a[0], a[3], b[3] - a[3])

    def from_status(self, d):
        if not d.get("valid"):
            return
        step = d.get("step") or 0
        if step != self._last:
            # Provisional: `since` is the last change, which is normally this step lighting up.
            self._add(self.list, step, d.get("since"), self._last is not None, d)
            self._last = step
            self.wanted = True
            self._next_try = time.ticks_ms()   # (ticks wrap after ~6 days: don't trust old ones)
            self._learn()

    def want_history(self):
        return self.wanted and time.ticks_diff(time.ticks_ms(), self._next_try) >= 0

    def history_failed(self):
        self._next_try = time.ticks_add(time.ticks_ms(), HISTORY_RETRY_MS)

    def begin_history(self):
        self._new, self._prev = [], None

    def history_entry(self, e):
        # The first seconds after the ESP32 starts can show a reading with nothing lit.
        if not e.get("valid") or (e.get("uptime") or 0) < 10:
            return
        step = e.get("step") or 0
        self._add(self._new, step, e.get("time"), self._prev is not None, e)
        self._prev = step

    def end_history(self):
        self.list, self._new = self._new, None
        self.wanted = False
        self._learn()

    def from_charges(self, current):
        """Takes this charge's stages from /charges.json's `current`: {"mode", "stages":
        [{"step", "time", "exact"}, ...]}. Its charges need the power on, and it leaves out a
        step lit for under 15 s before the next. Returns False, changing nothing, if it has no
        charge or its last stage isn't the step /status gives now."""
        stages = current.get("stages") if current else None
        if not stages or stages[-1].get("step") != self._last:
            return False
        d = {"mode": current.get("mode", "none"), "power": "on"}
        new = []
        for s in stages:
            self._add(new, s.get("step") or 0, s.get("time"), bool(s.get("exact")), d)
        self.list = new
        self.wanted = False
        self._learn()
        return True

    def eta(self, now_iso):
        """The next stage and its estimated start: (step, "~21:27") or (step, "due") once that
        has passed; None if the step has no next, or no duration has been seen for it."""
        if not self.list:
            return None
        step, _, _, start, mode, _ = self.list[-1]
        nxt = 6 if step == 5 and "recond" in mode else NEXT_STEP.get(step)
        typical = self.durations.typical(step)
        if not nxt or start is None or typical is None:
            return None
        at = start + typical
        now = _epoch(now_iso)
        return nxt, "due" if now is not None and now >= at else "~" + _hhmm(at)
