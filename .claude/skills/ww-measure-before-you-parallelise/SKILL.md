---
name: ww-measure-before-you-parallelise
description: Use before parallelising or speeding up any generator stage: measure the launch exe on two regions that differ in one property, split the dominant stage, and let the table decide where the work goes. PERF1 found the texture pass had nothing to parallelise and the prize was the serial library build.
---

# ww-measure-before-you-parallelise

Written by lane PERF1, 2026-09-17; placed by the director at landing.

*The brief said "parallel object and texture passes". The measurement said the
texture pass had nothing to parallelise and the prize was somewhere else. This
is how to find that out before writing the code, and how to ship the finding.*

## The steps

1. **Measure the exe AT LAUNCH, before one source line changes.** Two regions
   that differ in exactly one property (PERF1: 9 chunks and 16, same worldspace,
   same origin), each arm repeated warm, wall clock and the stage line and the
   peak working set and the census's bound-by word. Anything measured after a
   change is a measurement of a different program.
2. **Split the stage that dominates, and SHIP the split.** Put wall-clock reads
   at the internal boundaries and append them to the census line that already
   exists. A scratch build measures a binary nobody will ever run; a shipped
   split is read by every lane after you for free. Ride INSIDE an existing
   volatile field so the count of volatile things does not move, and check BOTH
   normalisers mask it.
3. **Count the workers, do not ask for them.** Record the distinct thread ids
   that actually ran a job, per fan-out, and put the counts in the census. This
   is what lets a gate call a run VACUOUS: a bake that permitted 16 threads and
   ran 1 reports 1, and a floor that only checks wall clock cannot tell those
   apart.
4. **Let the split choose the work.** PERF1's split said: models 30 %, ladder
   45 %, textures 0.0 s inside the library, region-dependence 4 % of a bake. So
   the lane spent itself on the object library, wrote step 3 up as a measured
   statement rather than a rewrite, and found the real prize (not rebuilding the
   library at all) in the same table.
5. **Sweep the worker count per fan-out, not per program.** PERF1 measured the
   model stage getting SLOWER past four workers while the ladder stage over the
   same bakes wanted all sixteen. One number for both throws one of them away;
   a per-fan-out ceiling is a ceiling, never a floor and never a way past
   `--threads`.
6. **Write the negative result up with all its numbers.** "There is nothing to
   parallelise here" is a deliverable when it carries the table that says so.
   The next lane must not have to re-measure it to disbelieve it.

## The trap

Never trust a wall clock without looking at what else is running. Two runs in
PERF1's sweep came back three to twelve times slow because an unrelated
`find.exe /` from another session was walking the filesystem. They were re-run
and named as outliers in the report rather than averaged in.
## Wall time with no CPU is WAITING -- tell disk, cache and idle apart (autorun1219, 2026-12-21)

A stage line `t 77 s cpu 15 s` says the process spent ~60 s doing neither. Before blaming the disk, sample it:

* the process's own `GetProcessIoCounters` (read bytes, read ops) and `TotalProcessorTime` every 2 s;
* `\PhysicalDisk(*)\Disk Read Bytes/sec` over the same window, per drive.

Measured on the FSLOD region bake: 1.4 GB read in ~16 KB ops at ~27 MB/s, ~5 % of one core, and the physical
disks IDLE -- every byte came from the file cache. So it was not the HDD and not compute: the thread waited
between cached reads (still unexplained; antivirus counters read 0 but may be hidden). Copies of the samplers:
`iosample.ps1` / `disksample.ps1` beside this file in E:\Tools\AISkills. Also: a harness that copies the exe
to a NEW name per run pays an 8 s 0-CPU start (a fresh exe gets scanned); the real bake does not, so do not count it.

**Explained, Wave 317e (62cba42b): the ~16 KB ops were QCryptographicHash::addData(QIODevice*).** That overload
reads in 16 KB pieces, and every piece of a 1.4 GB card set pays a syscall plus the antivirus's per-read check even
when the data is cached. Read 4 MB at a time into a buffer and hash that (`lodgenHashFile`, src/lodgen.cpp), and
hash the card files on up to 8 threads, folding the digests back in sorted order so the result is unchanged
(card-set digest identical, tree 272/272 equal). The road-walk wait went from t 123.1 to 63.7 s and the region
bake from 518 to 458 s. The read size is the first number to check when the op count is high and the disk is idle.
The thing measured and NOT done: loading the plugins once for every stage would save about 1.5 s, at the cost
of evicting cached data and a thread-safety risk.
