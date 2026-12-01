#!/usr/bin/env python
"""
baseline_compare.py - run the same searches before and after the November 2026 patches and compare.

    python search_speedup_nov2026\\baseline_compare.py baseline      before the patches
    python search_speedup_nov2026\\baseline_compare.py patched       after; compares with "baseline" itself

It always uses the pyoccam folder of this repository (never site-packages) and says where it loaded from.
Reports go to search_speedup_nov2026\\reports_<label>.txt.  Add --full-up for a full-up search on WTNSY
(slow on 0.9.5: several minutes).
"""
import os
import sys
import time
import json

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import pyoccam                                                          # noqa: E402

WTNSY = r"C:\projects\spatial_ra\landslides_RA\WTNSY_data\preprocessed\WTNSY_for_occam.txt"
PKG = os.path.dirname(os.path.abspath(pyoccam.__file__))

CASES = [
    ("landslides loopless-up 7x3", os.path.join(PKG, "landslides.txt"), "loopless-up", 7, 3),
    ("landslides full-up 5x5", os.path.join(PKG, "landslides.txt"), "full-up", 5, 5),
    ("dementia full-up 4x4", os.path.join(PKG, "dementia05.txt"), "full-up", 4, 4),
    ("WTNSY loopless-up 7x3", WTNSY, "loopless-up", 7, 3),
]
if "--full-up" in sys.argv:
    CASES.append(("WTNSY full-up 3x3", WTNSY, "full-up", 3, 3))


def run(path, search_type, levels, width):
    m = pyoccam.VBMManager()                                            # a fresh manager for every search
    m.init_from_command_line(["pyoccam", path])
    m.set_ref_model("bottom")
    t0 = time.time()
    report = str(m.generate_search_report(search_type, levels, width))
    seconds = time.time() - t0
    best = "best BIC: %s   best AIC: %s" % (m.get_best_model_by_bic(), m.get_best_model_by_aic())
    return report + "\n" + best + "\n", seconds


def main():
    labels = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(labels) != 1:
        print(__doc__)
        return 2
    label = labels[0]
    print("pyoccam %s loaded from %s" % (getattr(pyoccam, "__version__", "?"), PKG), flush=True)
    results, times = {}, {}
    for name, path, search_type, levels, width in CASES:
        if not os.path.exists(path):
            print("SKIPPED %-28s (file not found: %s)" % (name, path), flush=True)
            continue
        print("running %s ..." % name, flush=True)
        results[name], times[name] = run(path, search_type, levels, width)
        print("   done in %.1f s   %s" % (times[name], results[name].strip().splitlines()[-1]), flush=True)
    with open(os.path.join(HERE, "reports_%s.txt" % label), "w") as f:
        for name in results:
            f.write("=" * 20 + " " + name + " " + "=" * 20 + "\n" + results[name] + "\n")
    with open(os.path.join(HERE, "reports_%s.json" % label), "w") as f:
        json.dump({"results": results, "times": times}, f)
    print("\nwritten: " + os.path.join(HERE, "reports_%s.txt" % label))

    base_file = os.path.join(HERE, "reports_baseline.json")
    if label == "baseline" or not os.path.exists(base_file):
        return 0
    with open(base_file) as f:
        base = json.load(f)
    print("\n%-28s %-10s %12s %12s %8s" % ("search", "report", "baseline s", label + " s", "faster"))
    all_same = True
    for name in results:
        if name not in base["results"]:
            print("%-28s not in the baseline run" % name)
            continue
        same = results[name] == base["results"][name]
        all_same &= same
        t_old, t_new = base["times"][name], times[name]
        print("%-28s %-10s %12.1f %12.1f %7.1fx" % (name, "same" if same else "DIFFERENT", t_old, t_new, t_old / max(t_new, 1e-9)))
        if not same:
            for a, b in zip(base["results"][name].splitlines(), results[name].splitlines()):
                if a != b:
                    print("      baseline: " + a[:160])
                    print("      %-8s: %s" % (label, b[:160]))
                    break
    print("\nRESULT: " + ("every report is the same text as the baseline" if all_same else "at least one report DIFFERS, see above"))
    return 0 if all_same else 1


if __name__ == "__main__":
    sys.exit(main())
