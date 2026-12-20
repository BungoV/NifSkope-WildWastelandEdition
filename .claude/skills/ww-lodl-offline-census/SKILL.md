---
name: ww-lodl-offline-census
description: Measure a whole worldspace OFFLINE in Python — every level-0 height sample of a .lodl, its per-cell table, the matching CELL/WRLD/WATR records out of Fallout4.esm, and connected-component labels over the result — without building NifSkope, without running the exe, and without writing a second format reader. Use for any per-texel or per-cell census of terrain, water, AO or blend over a worldspace (bodies of water, flooded cells, shore length, coverage), and before writing any new .lodl analysis script in the NifSkope Wild Wasteland tree.
---

# Measuring a `.lodl` worldspace offline

Repo `E:\Projects\NifskopeWildWastelandEdition`. Written from lane WATER1
(2026-09-09), which measured 37.7 M height samples and 36,864 cells of the
Commonwealth in about four seconds a run and never touched `src/` or the exe.

**The whole point: a census does not need a build.** The `.lodl` and
`Fallout4.esm` are both readable from Python, both already have a validated
reader in this tree, and a lane that builds to count something has spent four
minutes and a lock on bungo's window for nothing.

## READ FIRST: paths and facts below that have moved (lane TCONF1, 2026-12-20)

* The readers are now in **`tests/features/far-lod/`**, not `tests/spells/`:
  `lodl_open_authority.py` (class `Lodt`, `.plane_word(gx, gy, plane)`,
  `._block(i)`, `.blocks_x(L)`, `.blocks_y(L)`, `.cellsX/.cellsY/.spc/.levels/
  .blockEdge/.quantum/.minX/.minY`) and `lodgen_native_decode.py` (`read_lodi`,
  `read_lodo`). `sys.path.insert` that folder.
* **`scratchpad/water_20260909/lodl_bulk.py` is GONE.** Its replacement is TRACKED:
  `tests/features/far-lod/lodl_lodi_bulk.py` -- `bulk_heights(t)` (raises unless
  every sample is written once and 400 spot checks match `Lodt.plane_word`),
  `heights()`, `lodi_positions()`, `surface_tri()` (the drawn level-L triangles,
  FO4CS checker diagonal) and `surface_bilinear()`. Import it; never copy a
  reader out of `notes/` (untracked, never staged).
* **The level-0 grid is `cellsX*spc` by `cellsY*spc`, with NO `+1` edge.** A grid
  sized `+1` leaves exactly `2*(n+1)-1` samples unwritten (12,289 on the
  Commonwealth), and the once-only gate is what catches it.
* `read_lodi` refuses `.lodi` v14 and above ("this reader knows 3 to 13"). For
  instance POSITIONS only, the chunk table (32 B rows at `offChunks`, 0x68) and
  the 24-byte instance records (`px,py,pz` u16 at `offInstances`, 0x78) are the
  same in v3..v15: `lodi_positions()` in that module, with a tiling
  check. Do not assume `instanceFirst` is cumulative over empty chunks; test
  coverage per instance instead.
* scipy IS installed now (cKDTree used 2026-12-19); numpy too.
* A lattice known-answer must use points that are lattice points of EVERY level
  tested: stride-8 points are not lattice points past level 3 (TCONF1's first
  control printed 2,992 u for that reason). Use stride 2^maxLevel.
* Placement-on-terrain control: the median `|origin z - h_0|` is ~182 u reading
  row 0 as south and ~1,464 u mirrored. Print both, so a mapping mistake shows up
  in the output.
* This project copy is SHORTER than `E:\Tools\AISkills\ww-lodl-offline-census`
  (which adds the water-plane, sky-byte and AO-plane sections). Read that one too.

## Do not write a second reader — there are already two

| what | where | note |
|---|---|---|
| `.lodl` decoder, INDEPENDENT of `src/lodtfile.cpp` | `tests/spells/lodl_open_authority.py` | class `Lodt`: header, per-cell table, AO, overview, and the progressive pyramid. One sample per call, by design |
| `.esm`/`.esp` structural reader | `scratchpad/mountains_20260907/fo4esm.py` | lane ESPWRITE's; asserts every GRUP's children consume exactly its size, handles the `XXXX` oversize escape and compressed CELLs |
| the format contract | `docs/LODGEN_BTD_FORMAT.md` | read it before believing any offset |

Import them. `sys.path.insert` to `tests/spells` and to
`scratchpad/mountains_20260907`. A third decoder is a third thing to be wrong.

## The bulk path the authority decoder does not have

`Lodt.plane_word` answers ONE sample; 37.7 M calls is not a census. Walk the
blocks once instead and scatter:

* levels run **coarsest first**; the directory index base for level `j` is the
  running sum of `blocks_x(k) * blocks_y(k)` for `k` from `levels-1` down to
  `j+1` — the same `first` the authority decoder computes;
* at the coarsest level a block holds a full `blockEdge²` grid, `k = wy*be+wx`;
* at every finer level it holds `(be/2)² * 3` entries and
  `k = (py*half+px)*3 + sub`, `sub` = 0 right, 1 below, 2 below-right, so the
  inverse is `wx = 2*px + (sub != 1)`, `wy = 2*py + (sub != 0)`;
* a level-`L` sample at `(lx, ly)` is the global sample `(lx << L, ly << L)`;
* plane 0 is height; the payload carries `2 + colour + groundcover` planes,
  from the section-flag word, so plane 0 is always at byte 0.

**The gate on the scatter, and it is not optional:** keep a `seen` array and
assert every level-0 sample was written **exactly once** (the pyramid's own
invariant), then compare a few hundred random samples against
`Lodt.plane_word`. Lane WATER1: 0 mismatches on 400 samples, 1.7 s for the
Commonwealth. A scatter that is wrong is plausible everywhere and correct
nowhere — the same failure mode the format document warns about for the Y
mirror.

`scratchpad/water_20260909/lodl_bulk.py` is that module: `bulk_height_words`,
`heights`, `cell_table` (a numpy structured view over the flat 16-byte records),
`watr_table`, `default_water`. Copy it; do not retype it.

## There is no scipy on this machine

Checked 2026-09-09: `import scipy` fails. Anything needing connected components,
a distance transform or a label pass is written out:

* **connected components**: run-length per row (vectorised with
  `flatnonzero` + a break mask), union-find over RUNS not texels, vertical
  union by walking two rows' run lists in step. 6144² in ~1 s.
  `scratchpad/water_20260909/ccl.py`, with an optional per-texel KEY that two
  texels must share to join — which is how "same height" or "same type"
  segmentation is expressed without a second pass.
* **distance transform**: two-pass 3-4 chamfer, rows vectorised, the horizontal
  sweep a plain loop. `water_model.chamfer_distance`.
* every such routine ships a `selftest()` of hand-computed answers (a U shape is
  one component; two diagonally-touching blobs are two; a keyed bar splits) and
  it is RUN before the real data, per `ww-control-calibration` step 1.

## Reading the ESM beside the file

The `.lodl` carries RESOLVED values (a cell's water height is already the
`XCLW`-or-`DNAM` answer). Go to the master for what the file deliberately does
not intern:

* `WRLD` `DNAM` = default land height + default water height, `NAM3` = LOD water
  WATR form, `NAM4` = LOD water height, `MNAM` = the **usable cell extent**
  (NW then SE, as `s16 x2` pairs) — the Commonwealth is 62×62 usable cells
  inside a 192×192 rectangle, and a census that forgets this counts the filler
  ring;
* `CELL` `DATA` is **u16** (bit1 Has Water, bit3 No LOD Water), `XCLW` is a raw
  float whose no-water sentinels are `0xFF7FFFFF`, `0x7F7FFFFF`, `0x4F7FFFC9`;
* `WATR` `DNAM` is 201 bytes and its field order is in xEdit's
  `wbDefinitionsFO4.pas` (`wbRecord(WATR, 'Water'`): fog block first (depth,
  shallow/deep colour as byte RGBA at +4 and +8), physical at +52, specular at
  +100, noise at +128, silt at +188, SSR byte at +200. Two of Fallout4.esm's 42
  records stop at 188 (`SetOptionalFrom(4)`);
* `WATR` `NAM0`/`NAM1` are Linear and Angular Velocity, `vec3` each — vanilla's
  only flow, and it is per FORM, not per body.

Fetch the definitions with
`curl -sL https://raw.githubusercontent.com/TES5Edit/TES5Edit/HEAD/Core/wbDefinitionsFO4.pas`
when a layout is needed; it is 465 KB and grep answers in one call.

**The corpus path is `X:\Programs\Steam\steamapps\common\Fallout 4\Data\`.**
`E:\Tools\Fallout 4\DataUnpacked\Data\` holds no plugin (it is Materials,
Meshes, Textures, LODSettings). `ls` every input path in the first call.

## Cache the walk, not the numbers

The ESM walk is ~20 s and the bulk decode ~3 s; both go to a pickle / `.npy`
beside the script so the tenth analysis pass costs nothing. Everything derived
(labels, masks) is recomputed, because a cached DERIVED array outlives the rule
that produced it and that is how a stale number gets into a report.

Deliverables live under `scratchpad/<topic>_<date>/` in the repo, never only in
`%TEMP%` (CONSTITUTION rule 8).

## What a census report owes

Per CONSTITUTION rule 4: the controls printed above the real numbers, the
population beside every count (a count that cannot be checked against its own
total is not reportable — lane WATER1 printed 73,728 land cells in a 36,864-cell
worldspace by summing a bit VALUE), and the discriminator measured before
anything is segmented on it.

## World edges, the playable map, and what the eye can reach (lane HRING1, 2026-12-20)

* **The ESM reader path above is stale**: `scratchpad/mountains_20260907/fo4esm.py` is gone. The
  tracked field walker is `tools/cellexport/esm_cells.py` (`_fields`, `_cstr`).
  `notes/autorun1219/fold/wrld.py` (local) uses it to read the Commonwealth WRLD and to list the
  cells with a LAND record. It takes about 20 s.
* **The Commonwealth WRLD, measured**:
  * MNAM is 16 bytes: usable dimensions 0 x 0 (unused), NW cell (-33, 25), SE cell (28, -36).
    So the playable map is cells x -33..28 and y -36..25.
  * DNAM: default land 0, default water 450.
  * NAM0/NAM9: +-393,216 u, which is the whole 192-cell `.lodl`.
  * **All 36,864 cells carry a LAND record.** So a flat value in the outer rings (-352 u in rings
    0-16 on all four sides) is authored, not a default fill. Check this before calling anything
    a default.
* **The `.lodl` per-cell table** sits at `oCell`, 16 bytes a cell, `<3f2H`: low, high, water
  height, water type, flags. The low and high must bracket their own cell's samples; that check is
  a cheap control on any scatter.
* **Take vantages from MNAM, never from the `.lodi` placements.** The placement box is about
  74 x 86 cells and reaches into the border mountains. A "seen from the ground" result taken from
  placements was wrong in both directions, and had to be withdrawn (item 8, 14e5badf ->
  dc6b49e4).
* **The line-of-sight march** (`notes/autorun1219/fold/edgevis2.py`, local):
  * the surface is max(height, water), stepped at 512 u over 720 azimuths;
  * a sample is visible when its angle from the eye is >= every angle before it on the ray.
  * Two known-answer controls run FIRST: a flat plane must show every sample (8,060 of 8,060),
    and a ring wall above the eye must hide everything beyond it (0 of 6,439). Without them a
    visibility count means nothing.
  * "Seen" is line of sight only. FO4CS draws its terrain at every distance, so fog (weather) is
    the only limit, and the march does not know it. Say so beside every count.

## Mesh-to-mesh error between two `.lodo` libraries (lane COLLAPSE1, 2026-12-20)

Item 6 (collapse maps) compared every base's full model (a `--library near`
bake) with its first MNAM slot (a `--library mnam` bake) and re-derived these:

* **`notes/autorun1219/fold/lodderr.py` is the reader** (local, untracked): class
  `Lodo` (v9 header, 32-byte base rows, variant rows where `r[10] != 0` skipped,
  level-0 cluster triangles) and `deviation(ta, tb, rng, target, cap)` → p50, p99,
  max, spacing, p99 A→B, p99 B→A. `collapse.py` beside it is the census driver,
  and `collapse_table.py <csv> [focalPx]` prints the tables.
* **The sampling floor decides whether the answer is in pixels at all.** At
  `cap=40000` a mesh against ITSELF read p99 7.6 u, about 1.4 px at 7,168 u. That
  is the size of the effect being measured. At `cap=100000` it reads 4.82 u
  (spacing 4.20 u). Print the self and moved-10 u controls first and quote
  "resolved" (p99 > 2 × spacing) beside every count.
* **Report both directions.** A projection morph (slide fine vertices onto the
  coarse surface) removes the fine → coarse half only. Coarse → fine is what it
  leaves, and on authored tree LOD4 → LOD8 pairs that was about the whole pop.
* **Filter frame mismatches, don't drop them.** 1,222 of 2,964 bases had a
  bounding-box centre shift ≥ 5 % of the half-diagonal between the two libraries.
  Report ALIGNED and ALL side by side.
* **Trees are `.lodi` `seed != 0`** (`lodl_lodi_bulk.lodi_positions`; its
  `baseId` is the `.lodo` row index, mapped to formId through the base table).
  Check it against the model path: 22 of 22 said `Trees`.
* **Use the focal length item 7 used**, 1,371 px (1080p, 70° horizontal at
  16:9), so that two records' pixel figures can be compared. A first draft used
  1,029 px and every number in it had to be rescaled.
* **On alpha-tested card meshes a surface distance measures the QUADS, not the
  leaves.** Tree LOD4 (12 to 114 tris) against LOD8 (2 to 6) read 41 px on an elm
  whose rendered silhouette moves 2.4 px. Render both slots under one pinned ortho
  camera (`notes/autorun1219/fold/treeshot.ps1`, `treemask.py`: boundary p99 with
  a shifted-mask known answer) before quoting any card mesh's pop. Pull the NIFs
  from the archives with `lodgen <esm> --resource <ba2> --probe <rel> --probe-out <file>`.
* **PowerShell variables ignore case.** `$d` (output folder) and `$D` (game Data)
  in one command are ONE variable: `--probe-out "$d\x.nif"` wrote four NIFs into the
  game's Data root. Never use two names that differ only by case.
* The full census took 1,974 s for 2,964 bases. Run it in the background and
  write the CSV as rows land.
