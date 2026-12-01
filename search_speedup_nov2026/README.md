# PyOccam search: two memory leaks, and a search that is 50 to 100 times faster

Written November 26, 2026, in the Wildfire project chat, for the PyOccam project.
Source checked: the files in `D:\projects\occam` as they were that evening (setup.py says version 0.9.5).

Nothing in `cpp`, `include` or `pyoccam` was changed. This folder holds the changes as patches and as
patched copies, a test script, and this note.

## In short

A full-up search of 7 levels and width 9 on a wildfire file (36 variables) looks at about 2,000 models.
With PyOccam 0.9.5 that takes 47 seconds on 1,000 data lines and almost 8 minutes on 4,000, and the
process grows by about 80 bytes for every data line and every model. Three things cause this, and each
has its own patch here:

| patch | file | what it does | result |
|---|---|---|---|
| `01_leaks.patch` | `cpp/VBMManager.cpp`, `cpp/ManagerBase.cpp` | deletes two tables that were never deleted | memory stays flat during a search |
| `02_search_loop.patch` | `pyoccam/pyoccam_pybind11.cpp` | the search no longer fits every model three times | about 3 times faster |
| `03_projected_fit.patch` | `cpp/ManagerBase.cpp`, `include/ManagerBase.h`, `pyoccam/pyoccam_pybind11.cpp` | IPF runs on the model's own variables, not on the full table | another 17 to 42 times faster |

Measured in Claude's workspace (Linux, one process), full-up 7x9 on lines of one real wildfire search
file (18 ring classes of 7 to 8 states, 18 covariates of 4 states, 375 test lines). "+MB" is how much the
process grew during the search.

| data lines | models looked at | 0.9.5 as it is | with patch 01 | with 01 and 02 | with all three |
|---|---|---|---|---|---|
| 1,000 | 2,007 | 46.8 s, +148 MB | 46.2 s, +3 MB | 16.1 s, +2 MB | 0.9 s, +2 MB |
| 2,000 | 1,986 | 177.1 s, +321 MB | 175.5 s, +3 MB | 58.9 s, +2 MB | 2.1 s, +2 MB |
| 4,000 | 1,985 | 464.5 s, +673 MB | not run | 164.8 s | 3.9 s, +3 MB |
| 20,393, weighted | 1,993 | not run (see below) | not run | not run | 16.8 s, +7 MB |

The search reports of the patched builds are the same text as the report of 0.9.5 in every run of
this table where both exist (1,000, 2,000 and 4,000 lines). By the first three rows, 0.9.5 would need
about 3.4 GB and well over half an hour for the last file, so it was not run.

All of this was built and tested on Linux only (g++ 13, Python 3.13). The Windows build with MinGW has
not been tried. The code added is plain C++11.

**Do not rebuild or reinstall PyOccam while a wildfire run is going.** On the evening this was written,
`allfires_runs.py` was running in the `py39` environment. Wait for "All done" in its log.

## 1. Memory: two tables that are never deleted (patch 01)

`VBMManager::computePercentCorrect`, `cpp/VBMManager.cpp` line 869:

```cpp
    delete maxTable;
    delete predModelTable, predInputTable;
```

The comma is the comma operator, so only `predModelTable` is deleted. `predInputTable` is made a few
lines above with room for as many tuples as the fit table has, and the constructor of `Table` fills that
room with zeros, so the memory is really used. In a directed file where nearly every data line has its own
state of the independent variables, the fit table has two tuples per data line (one per state of a
two-state dependent variable). A tuple is 8 bytes plus the key, and a key segment (`unsigned long`) is 8
bytes on Linux and macOS and 4 bytes on Windows. For a 36-variable wildfire file that makes roughly 80
bytes per data line on Linux for every call, and by the tuple size roughly 50 on Windows (not measured).

`ManagerBase::makeMaxProjection`, `cpp/ManagerBase.cpp` line 432:

```cpp
    Table *maxqt = new Table(keysize, count);
    Table *dvt = new Table(keysize, count);
```

`maxqt` is deleted at the end of the function, `dvt` is not. It has one tuple per cell of the model's
predicting variables, and the function is called twice per model (data and test).

The fix is two lines:

```cpp
    delete maxTable;
    delete predModelTable;
    delete predInputTable;
```

```cpp
    delete[] key;
    delete maxqt;
    delete dvt;
    return true;
```

How it was found and checked: valgrind on a small search plus fit reports listed 893,230 bytes lost in
OCCAM's own code, all but about 1,700 at these two places. With the patch, 1,742 bytes are left. On the
real file with 2,000 lines the process grew by 321 MB during the search before and by 3 MB after, with
the same report.

Three small leaks are left and were not touched: the list of models returned by `SearchFullUp::search`
(`cpp/Search.cpp` line 345, up to a few kB per expanded model), strings in `Report::setAttributes`
(`cpp/Report.cpp` line 80), and 16 bytes per fit in `Report::printConditional_DV`.

The public repository (github.com/occam-ra/occam, last commit May 28, 2025) has both leaks too:
`cpp/VBMManager.cpp` line 842 and `dvt` in `cpp/ManagerBase.cpp` line 434.

## 2. Time, part one: the search fits every model three times (patch 02)

`generate_search_report` in `pyoccam/pyoccam_pybind11.cpp` calls `computeModelStatistics` for every model
the search generates (line 379). That function (line 89) does this:

```cpp
        manager.makeFitTable(model);                  // fit 1: the result is not used
        manager.computeL2Statistics(model);           // fit 2 for a model with loops (computeH)
        manager.computeDependentStatistics(model);
        manager.computeInformationStatistics(model);
        manager.computePercentCorrect(model);         // fit 3: it calls makeFitTable itself
```

A profile of the 2,000-line search: 1,986 models, 1,940 of them with loops, 5,912 calls of
`makeFitTableIPF` with 56,849 iterations in all, 174.3 of the 177.1 seconds inside `makeFitTableIPF`.
So the fit is nearly all of the time, and it is done three times per model.

Classic OCCAM does less. In `py/ocutils.py`, `processModel` computes only the statistic the search sorts
by for a generated model, and `doSearch` computes percent correct only for the models kept at each level,
and only when the user asked for it. Only kept models are in the report.

The patch does the same in PyOccam's loop:

- the `makeFitTable` call at the top of `computeModelStatistics` is gone. `computeH` and
  `computePercentCorrect` make the fit table themselves, so nothing used it.
- `computeModelStatistics` has a third argument, `percentCorrect` (default true). The search passes
  false for generated models and calls `computePercentCorrect` for the models it keeps at each level.
  In debug mode it still computes it for every model, because debug mode prints it.
- `make_model` and `get_model_statistics` are unchanged (they still compute everything).

The candidates are sorted by dBIC, which does not depend on percent correct, so the same models are
kept. Models that were generated and not kept no longer have `pct_correct_data`, `pct_coverage`,
`pct_correct_test` and `pct_missed_test`. Nothing reads them: reports, `get_kept_models` and the
best-model functions use kept models only.

Result: the same search and fit reports as 0.9.5 on every file tried, and about a third of the time
(58.9 s against 177.1 s on 2,000 lines).

## 3. Time, part two: the fit iterates over the full table (patch 03)

### What the fit does now

`ManagerBase::makeFitTable` sends every model of a directed system to `makeFitTableIPF`, loops or not.
For a model like `IV:AZ:BCZ`, `makeFitTableIPF` starts from the expansion of the relation `IV`: one
tuple for every observed state of all independent variables and every state of Z. With 36 variables
nearly every data line has its own state, so that is two tuples per data line. Every iteration then
goes through every relation, and for each relation it builds the projection of the whole table (a
binary search and sometimes an insert per tuple) and rescales the whole table (two more binary searches
per tuple). A search model with loops needs about 10 iterations. The model itself may have three
variables and a few dozen cells.

### The idea

Let U be the independent variables that occur in the model's other relations (A, B, C above), and u
the U state of an IV state. After every pass of the iteration the fit table still has the form

```
q(iv, z) = p(iv) / p(u) * r(u, z)        r = the projection of q onto U and Z
```

- It starts that way: q = p(iv) / |Z|, so r = p(u) / |Z|.
- A pass over a relation other than IV multiplies every q(iv, z) by (data value of the relation's cell)
  / (projection of q onto that cell). The cell depends only on (u, z), and the projection of q onto it is
  the projection of r onto it. So the pass multiplies r(u, z) by the same factor.
- A pass over IV multiplies q(iv, z) by p(iv) / sum over z of q(iv, z), which is p(u) / sum over z of
  r(u, z). Again a factor that depends only on u.

So the whole iteration can be run on r, which has one cell per observed U state and state of Z, and the
full table is written once at the end with the formula above. Nothing else in OCCAM has to change,
because `fitTable1` holds the same table afterwards.

The stopping rule carries over as well. The largest deviation in a pass over IV,
max |p(iv) - sum over z of q(iv, z)|, equals (the largest p(iv) inside u) * |1 - sum over z of r(u, z) / p(u)|,
so the new code keeps the largest p(iv) of every U state and stops at the same iteration.

`makeFitTableIPF` drops a tuple when its value falls to `DBL_EPSILON` or below. A tuple is dropped
either because its relation's data value or its projection is that small (the new code makes the same
test on r), or because the product became that small for this one IV state. The second case cannot be
seen on r. So the new code watches the smallest value any tuple would have, and if one comes within
1e-13 of zero for that reason it gives up, returns false, and `makeFitTableIPF` does the fit over the
full table as before. In the searches tried here that never happened (0 of about 2,000 fits per search).

### What the patch changes

- New function `ManagerBase::makeFitTableProjected` in `cpp/ManagerBase.cpp` (about 200 lines with
  comments), declared in `include/ManagerBase.h`.
- `makeFitTableIPF` calls it after it has chosen the start relation and read `ipf-maxdev` and
  `ipf-maxit`. If it returns true the fit table is ready. If not, the old code runs unchanged.
- The two work tables `fitTable2` and `projTable` (up to a million tuples each) are now made only when the
  old code runs, so a search that never needs it does not allocate them.
- A switch: `manager.set_projected_fit(False)` in Python (and `get_projected_fit()`), or the environment
  variable `OCCAM_FULL_IPF` set before Python starts. With the switch off every model goes through the
  old code. It is there to compare the two on any data.

The projected fit is used when the system is directed, the model is variable-based, the model has the
relation with all independent variables, that relation is the one `makeFitTableIPF` would start from,
and some relation contains the dependent variable. Everything else goes through the old code:
neutral systems, state-based models, models without the IV relation, and models so close to saturated
that another relation has the smaller expansion.

### What it gives

With the search loop of patch 02 in both, on the real file: 16.1 s against 0.9 s on 1,000 lines, 58.9 s
against 2.1 s on 2,000, 164.8 s against 3.9 s on 4,000. Per data line and model the search now costs
about half a microsecond (0.4 to 0.5), where 0.9.5 needs 23 at 1,000 lines and 58 at 4,000.

## 4. What was tested

Builds: your source unchanged, with patch 01, with 01 and 02, with all three. The unchanged build gives
the same search report as the PyOccam 0.9.5 wheel from PyPI on a first test, so the builds here stand for
0.9.5.

- **Against the unchanged build**, search report plus fit reports and confusion matrices of the best
  models by BIC, AIC and information: `dementia05.txt` (full-up 3x3, loopless-up 5x5), `landslides.txt`
  (full-up 4x5, loopless-up 5x9), six synthetic files, and the wildfire file (full-up 3x4 on 1,000
  lines; full 7x9 on 1,000, 2,000 and 4,000 lines, search report only). All the same text.
- **Projected fit on against off in one build**, search report plus fit reports of 164 kept models on
  small files and of 6 to 8 per case on the others: two, three and four states of Z, Z first, in the
  middle and last, non-integer frequencies, files without test lines, a 60-line file, full-up,
  loopless-up, disjoint-up, full-down and loopless-down, and the full 7x9 search on 1,000 and 4,000
  wildfire lines. All the same text.
- **Giving up part-way**: a test build with the near-zero limit set to 2e-4, so that the projected fit
  gives up on nearly every model, part-way through the iteration. Same reports as the unchanged build.
- **The wildfire pipeline end to end**: the ladder test stage (`paper_cv_ladder.py`, short search) run
  with the patched build gives the same tables, chosen models and predictions as the results made with
  0.9.5 in 15 of 15 folds, and the stage's own check of its numpy fits against the search report agrees
  for 195 of 195 models.
- **Memory**: valgrind before and after patch 01 (above), and the growth of the process in every timed
  run.

What was not tested, or is not covered:

- Windows and macOS builds.
- The reports are equal as text, which is what was compared. The fitted values themselves can differ in
  the last binary digits, because the same numbers are multiplied in a different order. Two models whose
  dBIC is equal to the last digit (exact duplicates among the variables, say) could in principle be
  ordered differently. That did not happen in any test, and the switch is there to check on your data.
- State-based searches and neutral systems only go through the old code, so they were not tested
  beyond building.
- `chain-up` fails in the unchanged build too (`std::bad_alloc` on one file, no return within two
  minutes on `dementia05.txt`). Not looked into.
- A fit report of a model in the 36-variable wildfire file still does not come back within two minutes.
  The fit itself is fast now, so the time goes somewhere in the report. Not looked into.

## 5. How to put it in

1. Wait until no run uses PyOccam.
2. In `D:\projects\occam`, either apply the patches in order

   ```
   git apply --check search_speedup_nov2026\01_leaks.patch
   git apply search_speedup_nov2026\01_leaks.patch
   git apply search_speedup_nov2026\02_search_loop.patch
   git apply search_speedup_nov2026\03_projected_fit.patch
   ```

   or copy the four files from `search_speedup_nov2026\patched\` over `cpp\ManagerBase.cpp`,
   `cpp\VBMManager.cpp`, `include\ManagerBase.h` and `pyoccam\pyoccam_pybind11.cpp`. Copy only if
   your files are still the ones the copies were made from:

   | file | bytes | SHA-1 |
   |---|---|---|
   | `cpp/ManagerBase.cpp` | 63,370 | `7e70bfacbe24921d76d944dc923fe8c3fcaeac9d` |
   | `cpp/VBMManager.cpp` | 43,451 | `297b59ad2ebfdcaa8beff2f96b24a16ea65bf86e` |
   | `include/ManagerBase.h` | 16,128 | `982458006b0b04138003c69e9ef7eddfc73afbf2` |
   | `pyoccam/pyoccam_pybind11.cpp` | 45,304 | `93d71c788eda39222e20e678537ea3744f4f76fe` |

   The patches stand on their own in that order: 01 alone fixes the memory, 01 and 02 give the factor
   of three without touching the fit.
3. Rebuild the way you usually do (`rebuild_and_test.bat` builds in place with
   `python setup.py build_ext --compiler=mingw32 --inplace`).
4. Run the test with the Python that has the new build:

   ```
   python search_speedup_nov2026\check_search_changes.py --dev
   ```

   `--dev` takes the `pyoccam` folder of this repository; without it the script tests whatever
   `import pyoccam` finds. The first line it prints is where pyoccam was loaded from. It should end
   with `RESULT: every check passed`. It takes about half a minute. With 0.9.5 as it is, the memory
   check fails and the comparison is skipped, which is how you can tell an old build.
5. The wildfire runs use the `py39` environment. Find out which pyoccam it loads
   (`python -c "import pyoccam; print(pyoccam.__file__)"` in that environment) and put the new build
   there. Then `python ablation_nov2026\ladder_runs.py 12 test` in `wildfires_RA` compares a short
   ladder run with results made with 0.9.5.

If the projected fit ever gives a different report on some data, `manager.set_projected_fit(False)`
brings the old fit back without a rebuild, and that data set is worth keeping as a test.

## 6. What could come next

None of this is needed for the numbers above.

- Percent correct still projects the full fit table back onto the model's variables. It could use r
  directly. Since patch 02 it is computed for kept models only, so there is little left to gain in a
  search; fit reports would gain more.
- `Table::sumTuple` inserts into a sorted array, which moves the rest of the array. For a relation with
  many cells that is quadratic. It did not show up in the timings here (the cost per line stays flat up
  to 20,000 lines), but it is the next thing to look at if very wide relations get slow.
- `makeFitTableIPF` still starts `fitTable1` with room for a million tuples (24 to 48 MB per process,
  whatever the data). It could start at the size of the data.
- The fit report in files with many variables, and `chain-up` (both under "not covered" above).
- A rewrite in another language is not needed for any of this. The time was in what the code did.

## Files in this folder

- `README.md`: this note
- `01_leaks.patch`, `02_search_loop.patch`, `03_projected_fit.patch`: the changes, to apply in this order
- `patched\`: the four source files with all three patches applied
- `check_search_changes.py`: the test (memory, same results with the projected fit on and off, speed)
