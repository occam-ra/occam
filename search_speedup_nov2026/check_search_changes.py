#!/usr/bin/env python
"""
check_search_changes.py - checks for the three PyOccam changes of November 2026
(two memory leaks, the search loop, the projected fit).  See README.md in this folder.

    python check_search_changes.py              the pyoccam that "import pyoccam" finds (about a minute)
    python check_search_changes.py --dev        the pyoccam folder of the repository this script sits in
    python check_search_changes.py --big        adds one search on 20,000 lines of 30 variables

What it checks
  1. where pyoccam was loaded from, so that you test the build you think you are testing
  2. memory: the statistics of one model are computed 300 times; the process must not grow
  3. same results: search reports and fit reports must be the same text with the projected fit on and off
  4. speed: the seconds of one search with the projected fit on and off (printed, not judged)

It needs pyoccam and the Python standard library, nothing else.  The lines that matter start with
"CHECK" and "RESULT"; they are also written to check_search_changes_result.txt in the current folder.
OCCAM prints confusion matrices to the console while it writes fit reports; that is normal.
Exit code 0 = every check passed.
"""
import os
import sys
import re
import time
import math
import random
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if "--dev" in sys.argv:
    sys.path.insert(0, os.path.dirname(HERE))
import pyoccam                                                          # noqa: E402

LINES = []


def say(text):
    print(text, flush=True)
    LINES.append(text)


# ------------------------------------------------------------------ memory of this process, in MB
def memory_mb():
    try:
        import psutil
        return psutil.Process().memory_info().rss / 1048576.0
    except Exception:
        pass
    if sys.platform.startswith("linux"):
        try:
            with open("/proc/self/status") as f:
                for line in f:
                    if line.startswith("VmRSS:"):
                        return int(line.split()[1]) / 1024.0
        except Exception:
            return None
    if sys.platform == "win32":
        try:
            import ctypes
            from ctypes import wintypes

            class Counters(ctypes.Structure):
                _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD),
                            ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                            ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t),
                            ("PrivateUsage", ctypes.c_size_t)]
            kernel32 = ctypes.WinDLL("kernel32")
            psapi = ctypes.WinDLL("psapi")
            kernel32.GetCurrentProcess.restype = wintypes.HANDLE
            psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
            psapi.GetProcessMemoryInfo.restype = wintypes.BOOL
            c = Counters()
            c.cb = ctypes.sizeof(Counters)
            if psapi.GetProcessMemoryInfo(kernel32.GetCurrentProcess(), ctypes.byref(c), c.cb):
                return c.PrivateUsage / 1048576.0
        except Exception:
            return None
    try:
        import resource
        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        return peak / (1048576.0 if sys.platform == "darwin" else 1024.0)
    except Exception:
        return None


# ------------------------------------------------------------------ test files
def abbrev(i):
    return chr(65 + i // 25) + "abcdefghijklmnopqrstuvwxy"[i % 25]          # Aa, Ab, ...; never Z


def write_file(path, rows, nv, ntest, card_z=2, dv_pos=-1, weights=False, seed=1, cards=(2, 3, 4)):
    """A directed OCCAM file: nv independent variables, a dependent variable Z of card_z states at position
    dv_pos (-1 = last), optionally a frequency column with non-integer values, and test cases."""
    rnd = random.Random(seed)
    card = [cards[i % len(cards)] for i in range(nv)]
    if dv_pos < 0:
        dv_pos = nv

    def case():
        x = [rnd.randrange(c) for c in card]
        if nv > 5 and rnd.random() < 0.8:
            x[5] = x[0] % card[5]                                       # a nearly redundant variable
        s = [0.8 * (x[0] % card_z == z) + 0.5 * ((x[1] + x[2]) % card_z == z) + 0.4 * (x[min(3, nv - 1)] == 0 and z == 0) + 0.2 * z
             for z in range(card_z)]
        top = max(s)
        p = [math.exp(v - top) for v in s]
        u, z = rnd.random() * sum(p), 0
        while u > p[z]:
            u -= p[z]
            z += 1
        line = " ".join(map(str, x[:dv_pos] + [z] + x[dv_pos:]))
        if weights:
            line += " %s" % rnd.choice([1, 1, 1, 0.5, 2.25, 0.3333333333])
        return line

    with open(path, "w") as f:
        f.write(":nominal\n")
        decl = ["v%02d,%d,1,%s" % (i, card[i], abbrev(i)) for i in range(nv)]
        decl.insert(dv_pos, "dv,%d,2,Z" % card_z)
        f.write("\n".join(decl) + "\n")
        if not weights:
            f.write(":no-frequency\n")
        f.write(":data\n")
        for _ in range(rows):
            f.write(case() + "\n")
        if ntest:
            f.write(":test\n")
            for _ in range(ntest):
                f.write(case() + "\n")


def manager(path, projected=None):
    m = pyoccam.VBMManager()
    if projected is not None:
        m.set_projected_fit(projected)
    m.init_from_command_line(["pyoccam", path])
    m.set_ref_model("bottom")
    return m


def models_in(report):
    names = re.findall(r"^\s*\d+\*?\s+(IV\S*)\s", report, re.M)
    return list(dict.fromkeys(names))


def models_looked_at(report):
    return sum(int(x) for x in re.findall(r"(\d+) new models", report)) + 1


def search_and_fits(path, search_type, levels, width, nfit, projected):
    m = manager(path, projected)
    t0 = time.time()
    report = str(m.generate_search_report(search_type, levels, width))
    seconds = time.time() - t0
    fits = []
    for name in models_in(report)[:nfit]:
        fits.append(name + "\n" + str(m.generate_fit_report(name, "0")) + "\n" + repr(sorted(dict(m.get_confusion_matrix(name, "0")).items())))
    return report, "\n".join(fits), seconds


# ------------------------------------------------------------------ the checks
def check_memory(tmp):
    path = os.path.join(tmp, "mem.txt")
    rows = 4000
    write_file(path, rows, 12, 500, seed=21)
    m = manager(path)
    name = "IV:AaAbZ:AcZ"
    m.get_model_statistics(name)                                       # work tables are made on the first call
    before = memory_mb()
    if before is None:
        say("CHECK memory: SKIPPED, the memory of the process cannot be read on this system")
        return True
    times = 300
    for _ in range(times):
        m.get_model_statistics(name)
    growth = memory_mb() - before
    ok = growth < 8.0
    say("CHECK memory: %s  the process grew by %.1f MB while one model's statistics were computed %d times on %d lines"
        % ("passed" if ok else "FAILED", growth, times, rows)
        + ("" if ok else "  (with the leak in VBMManager::computePercentCorrect it grows by tens of MB)"))
    return ok


def check_same_results(tmp):
    probe = pyoccam.VBMManager()
    if not hasattr(probe, "set_projected_fit"):
        say("CHECK same results: SKIPPED, this build has no set_projected_fit (the projected fit is not in it)")
        return True, False
    files = {}
    for tag, kw in (("two_states", dict(rows=1500, nv=14, ntest=300, weights=True, seed=12, cards=(2, 3, 4, 7))),
                    ("three_states_dv_in_the_middle", dict(rows=1500, nv=12, ntest=300, card_z=3, dv_pos=4, seed=11)),
                    ("four_states_dv_first_no_test", dict(rows=1200, nv=10, ntest=0, card_z=4, dv_pos=0, seed=13)),
                    ("small", dict(rows=60, nv=5, ntest=20, seed=14, cards=(2, 2, 3))),
                    ("weights_no_test", dict(rows=800, nv=9, ntest=0, dv_pos=2, weights=True, seed=15))):
        files[tag] = os.path.join(tmp, tag + ".txt")
        write_file(files[tag], **kw)
    for packaged in ("dementia05.txt", "landslides.txt"):
        p = os.path.join(os.path.dirname(pyoccam.__file__), packaged)
        if os.path.exists(p):
            files[packaged] = p
    cases = [("two_states", "full-up", 5, 6, 8), ("two_states", "disjoint-up", 4, 5, 6), ("two_states", "loopless-up", 5, 7, 6),
             ("three_states_dv_in_the_middle", "full-up", 4, 5, 8), ("three_states_dv_in_the_middle", "loopless-up", 5, 7, 6),
             ("four_states_dv_first_no_test", "full-up", 4, 4, 8), ("small", "full-up", 4, 6, 25), ("small", "full-down", 3, 4, 2),
             ("weights_no_test", "full-up", 5, 6, 12), ("dementia05.txt", "full-up", 4, 6, 8), ("dementia05.txt", "loopless-up", 5, 5, 6),
             ("landslides.txt", "full-up", 5, 7, 8), ("landslides.txt", "loopless-up", 7, 3, 6)]
    all_ok = True
    for tag, search_type, levels, width, nfit in cases:
        if tag not in files:
            continue
        rep_on, fit_on, t_on = search_and_fits(files[tag], search_type, levels, width, nfit, True)
        rep_off, fit_off, t_off = search_and_fits(files[tag], search_type, levels, width, nfit, False)
        ok = rep_on == rep_off and fit_on == fit_off
        all_ok &= ok
        say("CHECK same results: %s  %-30s %-12s %dx%d  %4d models looked at, %2d fit reports   full table %6.2f s, projected %6.2f s"
            % ("passed" if ok else "FAILED", tag, search_type, levels, width, models_looked_at(rep_on), min(nfit, len(models_in(rep_on))), t_off, t_on))
        if not ok:
            for a, b in list(zip((rep_on + "\n" + fit_on).splitlines(), (rep_off + "\n" + fit_off).splitlines())):
                if a != b:
                    say("      projected : " + a[:200])
                    say("      full table: " + b[:200])
                    break
    pyoccam.VBMManager().set_projected_fit(True)
    return all_ok, True


def speed(tmp, has_switch, big):
    path = os.path.join(tmp, "speed.txt")
    write_file(path, 3000, 20, 600, seed=31, cards=(4, 4, 4, 7))
    for projected in ((True, False) if has_switch else (None,)):
        m = manager(path, projected)
        before, t0 = memory_mb(), time.time()
        report = str(m.generate_search_report("full-up", 5, 7))
        seconds, after = time.time() - t0, memory_mb()
        say("SPEED 3,000 lines of 20 variables, full-up 5x7, %d models looked at: %7.2f s%s   (%s)"
            % (models_looked_at(report), seconds, "" if before is None else ", memory +%.0f MB" % (after - before),
               "this build" if projected is None else "projected fit" if projected else "full-table fit"))
    if big:
        path = os.path.join(tmp, "big.txt")
        write_file(path, 20000, 30, 2000, seed=32, cards=(4, 4, 4, 7))
        m = manager(path, True if has_switch else None)
        before, t0 = memory_mb(), time.time()
        report = str(m.generate_search_report("full-up", 7, 9))
        seconds, after = time.time() - t0, memory_mb()
        say("SPEED 20,000 lines of 30 variables, full-up 7x9, %d models looked at: %7.2f s%s"
            % (models_looked_at(report), seconds, "" if before is None else ", memory +%.0f MB" % (after - before)))


def main():
    say("pyoccam %s loaded from %s" % (getattr(pyoccam, "__version__", "?"), os.path.dirname(os.path.abspath(pyoccam.__file__))))
    say("Python %s on %s" % (sys.version.split()[0], sys.platform))
    with tempfile.TemporaryDirectory() as tmp:
        ok_mem = check_memory(tmp)
        ok_same, has_switch = check_same_results(tmp)
        speed(tmp, has_switch, "--big" in sys.argv)
    ok = ok_mem and ok_same
    say("RESULT: " + ("every check passed" if ok else "at least one check FAILED, see the CHECK lines above"))
    try:
        with open("check_search_changes_result.txt", "w") as f:
            f.write("\n".join(LINES) + "\n")
    except Exception:
        pass
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
