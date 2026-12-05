#!/usr/bin/env python3
"""Fit a photographed impostor card into a card array whose frame is smaller than the photo (lane IMPNRM1, 12-05).

  python card_fit.py survey --objects <Objects> --cards <photo dir> --work <dir> [--json f] [--min-med 35 --min-nbr 20]
  python card_fit.py refit --set <Objects>/<ws>.LodgenCards.<WxH> --cards <photo dir> [--layers resized|1,2]
         --stage <dir> --work <dir>        (all sheets: _n, _bc/_d, _rvaos with G kept; lane IMPNRM2)
  python card_fit.py fit --set <Objects>/<ws>.LodgenCards.<WxH> --cards <photo dir> --layers 1,2,3,4
         --stage <dir> --work <dir> [--texconv <texconv.exe>]      (`_n` only, the IMPNRM1 first cut)
  python card_fit.py selftest

The repack (impostorsss1 pack_cw_16.py) imports fit_plain / fit_sheet from here since IMPNRM2.

WHY. A card set keeps its (set, layer) -> form mapping between bakes, so a re-photographed tree whose new frame
is larger than its set's frame has to come down to the set's frame (Commonwealth 11-27: 29 of 79 layers, e.g.
TreeMaple02 photographed at 224x256 into the 112x128 set). The repack that did it resized every channel of the
whole sheet with a plain bilinear filter BEFORE the frame dilation: the flat background (normal xy = 0, "faces
the camera") was averaged into every leaf edge and neighbouring leaves into each other, and the encoded xy was
averaged without renormalising. Measured on the shipped sheet: leaf normals 25-32 deg from the view axis
(median) against 38-42 deg on the native photos, half the texel-to-texel detail.

THE LAW, the photographer's own (src/nifskope_ui.cpp, the offscreen arm's box filter): per target texel, an
AREA box over its footprint in the photo, frame by frame (no texel ever reads another frame), weighted by the
photo's coverage: the normal as the weighted sum of the DECODED 3-vectors, renormalised; the height (B) as the
weighted mean. The photo is first dilated frame-locally (so a texel with no coverage at all inherits its
neighbours' values, never the background). The fitted slice is then dilated and height-repaired against the
set's own coverage (its `_bc` alpha) exactly as the repack does for every layer, and encoded BC7 with the
repack's texconv command. Layers not named keep their BC7 bytes verbatim.

fit writes `<set>_n.DDS` into --stage only. Gate it with `selftest` (which must also FAIL the old path).
"""
import argparse
import json
import os
import struct
import subprocess
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

TEXCONV = r"E:\Tools\Fallout 4\BatchTextureConverter\texconv.exe"
NOWIN = 0x08000000      # CREATE_NO_WINDOW: nothing a gate runs may open a window
HDR = 148


# ---- the resampler -------------------------------------------------------------------------------------------

def box_matrix(n_out, n_in):
    """Area weights: row i = the overlap of target texel i's footprint [i*s, (i+1)*s) with each source texel."""
    s = n_in / n_out
    m = np.zeros((n_out, n_in), np.float64)
    for i in range(n_out):
        a, b = i * s, (i + 1) * s
        for j in range(int(np.floor(a)), min(n_in, int(np.ceil(b)))):
            m[i, j] = max(0.0, min(b, j + 1) - max(a, j))
    return m


def decode_n(nrm):
    x = nrm[..., 0].astype(np.float64) / 255.0 * 2.0 - 1.0
    y = nrm[..., 1].astype(np.float64) / 255.0 * 2.0 - 1.0
    z = np.sqrt(np.clip(1.0 - x * x - y * y, 0.0, 1.0))
    return x, y, z


def dilate_frames(arr, cov_alpha, fw, fh, keep_alpha=False):
    """Frame-local nearest flood of the texels under 16/255 coverage (the repack's dilation, unchanged)."""
    out = arr.copy()
    H, W = arr.shape[:2]
    for fy in range(0, H, fh):
        for fx in range(0, W, fw):
            sl = (slice(fy, fy + fh), slice(fx, fx + fw))
            c = cov_alpha[sl] >= 16
            if c.all() or not c.any():
                continue
            _, (iy, ix) = ndimage.distance_transform_edt(~c, return_indices=True)
            f = out[sl]
            if keep_alpha:
                f[~c, :3] = f[iy[~c], ix[~c], :3]
            else:
                f[~c] = f[iy[~c], ix[~c]]
            out[sl] = f
    return out


def repair_oct_height(nrm, alb, fw, fh):
    """The repack's lodgenRepairOctHeight twin: seed a >= 250, flood partial, ramp outside to 128 over 16 rings."""
    out = nrm.copy()
    H, W = nrm.shape[:2]
    for fy in range(0, H, fh):
        for fx in range(0, W, fw):
            sl = (slice(fy, fy + fh), slice(fx, fx + fw))
            a = alb[sl]
            full = a >= 250
            if not full.any():
                continue
            dist, (iy, ix) = ndimage.distance_transform_edt(~full, return_indices=True)
            hb = out[sl][..., 2].copy()
            nearest_h = hb[iy, ix].astype(np.float32)
            part = (a >= 16) & (~full)
            hb[part] = np.clip(np.rint(nearest_h[part]), 0, 255).astype(np.uint8)
            outside = a < 16
            t = np.clip(dist[outside] / 16.0, 0.0, 1.0)
            hb[outside] = np.clip(np.rint(nearest_h[outside] * (1.0 - t) + 128.0 * t), 0, 255).astype(np.uint8)
            out[sl][..., 2] = hb
    return out


def fit_sheet(nrm, alpha, tw, th, fw, fh):
    """nrm (rows*th, cols*tw, 4) uint8 photo normal sheet, alpha its coverage -> (rows*fh, cols*fw, 4) uint8."""
    H, W = nrm.shape[:2]
    cols, rows = W // tw, H // th
    assert cols * tw == W and rows * th == H, 'photo sheet %dx%d is not a whole grid of %dx%d frames' % (W, H, tw, th)
    nrm = dilate_frames(nrm, alpha, tw, th)
    Ax, Ay = box_matrix(fw, tw), box_matrix(fh, th)
    out = np.zeros((rows * fh, cols * fw, 4), np.uint8)
    for j in range(rows):
        for i in range(cols):
            src = nrm[j * th:(j + 1) * th, i * tw:(i + 1) * tw]
            w = alpha[j * th:(j + 1) * th, i * tw:(i + 1) * tw].astype(np.float64) / 255.0 + 1e-4
            x, y, z = decode_n(src)

            def rs(c):
                return Ay @ c @ Ax.T
            den = rs(w)
            vx, vy, vz = rs(w * x) / den, rs(w * y) / den, rs(w * z) / den
            ln = np.sqrt(vx * vx + vy * vy + vz * vz)
            ln = np.where(ln > 1e-8, ln, 1.0)
            vx, vy = vx / ln, vy / ln
            hgt = rs(w * src[..., 2].astype(np.float64)) / den
            aa = rs(src[..., 3].astype(np.float64)) / rs(np.ones_like(w))
            f = np.stack([(vx + 1.0) * 0.5 * 255.0, (vy + 1.0) * 0.5 * 255.0, hgt, aa], -1)
            out[j * fh:(j + 1) * fh, i * fw:(i + 1) * fw] = np.clip(np.rint(f), 0, 255).astype(np.uint8)
    return out


def fit_plain(img, alpha, tw, th, fw, fh, alpha_is_coverage):
    """Colour-like channels (albedo, the mask photo) by the same frame-local area box, weighted by coverage.
    alpha_is_coverage: channel 3 is the coverage itself (albedo) and comes down as its plain area mean (the
    photographer's AA box); otherwise channel 3 is data and is weighted like the rest."""
    H, W = img.shape[:2]
    cols, rows = W // tw, H // th
    assert cols * tw == W and rows * th == H
    img = dilate_frames(img, alpha, tw, th, keep_alpha=alpha_is_coverage)
    Ax, Ay = box_matrix(fw, tw), box_matrix(fh, th)
    out = np.zeros((rows * fh, cols * fw, 4), np.uint8)
    for j in range(rows):
        for i in range(cols):
            src = img[j * th:(j + 1) * th, i * tw:(i + 1) * tw].astype(np.float64)
            w = alpha[j * th:(j + 1) * th, i * tw:(i + 1) * tw].astype(np.float64) / 255.0 + 1e-4

            def rs(c):
                return Ay @ c @ Ax.T
            den = rs(w)
            ch = [rs(w * src[..., c]) / den for c in range(3)]
            ch.append(rs(src[..., 3]) / rs(np.ones_like(w)) if alpha_is_coverage else rs(w * src[..., 3]) / den)
            out[j * fh:(j + 1) * fh, i * fw:(i + 1) * fw] = np.clip(np.rint(np.stack(ch, -1)), 0, 255).astype(np.uint8)
    return out


def finish_slice(fitted, set_alpha, fw, fh):
    """What the repack does to every layer at the set's size: dilate against the set's coverage, repair height."""
    n = dilate_frames(fitted, set_alpha, fw, fh)
    return repair_oct_height(n, set_alpha, fw, fh)


def bilinear_old(arr, size):
    """The 11-27 repack's resize (kept ONLY for the self-test's red): every channel, whole sheet, plain bilinear."""
    im = Image.fromarray(arr, 'RGBA')
    return np.asarray(Image.merge('RGBA', [c.resize(size, Image.Resampling.BILINEAR) for c in im.split()]))


# ---- files ---------------------------------------------------------------------------------------------------

def read_lodm(path):
    raw = open(path, 'rb').read()
    return json.loads(raw[raw.index(b'{'):].decode('utf-8').rstrip('\x00'))


def dds_layout(raw):
    assert raw[:4] == b'DDS ' and raw[84:88] == b'DX10'
    h, w = struct.unpack_from('<II', raw, 12)
    mips = max(1, struct.unpack_from('<I', raw, 28)[0])
    dxgi, _dim, _misc, arr = struct.unpack_from('<IIII', raw, 128)
    blk = {98: 16, 77: 16, 71: 8}[dxgi]
    sizes = [max(1, (max(1, w >> m) + 3) // 4) * max(1, (max(1, h >> m) + 3) // 4) * blk for m in range(mips)]
    per = sum(sizes)
    assert len(raw) == HDR + per * arr, 'DDS size %d != %d' % (len(raw), HDR + per * arr)
    return w, h, mips, dxgi, arr, sizes, per


def decode_slice_mip0(path, s, work, texconv):
    raw = open(path, 'rb').read()
    w, h, mips, dxgi, arr, sizes, per = dds_layout(raw)
    hdr = bytearray(raw[:HDR])
    struct.pack_into('<I', hdr, 28, 1)
    struct.pack_into('<I', hdr, 140, 1)
    one = os.path.join(work, 'dec_%s_s%d.dds' % (os.path.basename(path).replace('.', '_'), s))
    with open(one, 'wb') as f:
        f.write(bytes(hdr) + raw[HDR + s * per:HDR + s * per + sizes[0]])
    subprocess.run([texconv, '-nologo', '-y', '-ft', 'png', '-f', 'R8G8B8A8_UNORM', '-o', work, one],
                   check=True, stdout=subprocess.DEVNULL, creationflags=NOWIN)
    return np.asarray(Image.open(one[:-4] + '.png').convert('RGBA'))


def encode_bc7(arr, work, tag, mips, texconv):
    """The repack's BC7 command, byte for byte the same switches."""
    png = os.path.join(work, tag + '.png')
    dds = os.path.join(work, tag + '.dds')
    Image.fromarray(arr, 'RGBA').save(png)
    r = subprocess.run([texconv, '-f', 'BC7_UNORM', '-m', str(mips), '-bc', 'q', '-o', work, '-y', '-nologo', png],
                       capture_output=True, text=True, creationflags=NOWIN)
    assert r.returncode == 0 and os.path.isfile(dds), 'texconv failed %s: %s %s' % (tag, r.stdout, r.stderr)
    b = open(dds, 'rb').read()
    return b[148 if b[84:88] == b'DX10' else 128:]


def photo_frame(sidecar):
    for line in open(sidecar, encoding='utf-8'):
        t = line.split()
        if t and t[0] == 'oct':
            return int(t[2]), int(t[3])
    raise SystemExit('no oct line in ' + sidecar)


def coverage_slice(base, j, li):
    """The layer's coverage sheet and slice. A mixed set holds `_bc` for its pbr layers only (indexed by
    familyLayer) and `_d` for all N or for its legacy layers: decide by each file's own slice count."""
    arr = len(j['layers'])
    L = j['layers'][li]
    fam = L.get('family', 'pbr')
    path = base + ('_bc.DDS' if fam == 'pbr' and os.path.isfile(base + '_bc.DDS') else '_d.DDS')
    if not os.path.isfile(path):
        path = base + ('_d.DDS' if path.endswith('_bc.DDS') else '_bc.DDS')
    n_slices = dds_layout(open(path, 'rb').read())[4]
    if n_slices == arr:
        return path, li
    if n_slices == sum(1 for x in j['layers'] if x.get('family', 'pbr') == fam):
        return path, int(L['familyLayer'])
    raise SystemExit('layer %d: %s has %d slices, neither %d layers nor the %s family count' % (
        li, path, n_slices, arr, fam))


def sheet_stats(N, C):
    """sheetstat's metrics: over colour alpha > 0.5 the angle asin|xy| median / p90 and the mean horizontal
    texel-neighbour angle; the halo (alpha 16..128) and background (alpha < 16) medians."""
    N = N.astype(np.float64) / 255.0
    a = C[..., 3].astype(np.float64) / 255.0
    cov = a > 0.5
    xy = N[..., :2] * 2 - 1
    r = np.linalg.norm(xy, axis=-1)
    allang = np.degrees(np.arcsin(np.clip(r, 0, 1)))
    z = np.sqrt(np.clip(1 - r ** 2, 0, 1))
    n = np.dstack([xy, z])
    dn = np.degrees(np.arccos(np.clip((n[:, 1:] * n[:, :-1]).sum(-1), -1, 1)))[cov[:, 1:] & cov[:, :-1]]
    halo = (a >= 16 / 255.0) & (a <= 0.5)
    bg = a < 16 / 255.0
    nan = float('nan')
    return dict(med=float(np.median(allang[cov])) if cov.any() else nan,
                p90=float(np.percentile(allang[cov], 90)) if cov.any() else nan,
                nbr=float(dn.mean()) if dn.size else nan,
                halo=float(np.median(allang[halo])) if halo.any() else nan,
                bg=float(np.median(allang[bg])) if bg.any() else nan,
                cov=float(cov.mean()))


def cmd_survey(a):
    """Every layer of every `<ws>.LodgenCards.*` set under --objects: the shipped `_n` slice's stats against its
    coverage, the native photo's stats (if --cards has it) and whether the layer was resized into its slot."""
    os.makedirs(a.work, exist_ok=True)
    sets = sorted(f[:-5] for f in os.listdir(a.objects) if '.LodgenCards.' in f and f.endswith('.lodm'))
    rows = []
    print('%-22s %2s %-9s %-34s %-17s %-6s | %5s %5s %5s %5s | %-11s | %s' % (
        'set', 'L', 'id', 'source', 'photo->frame', 'fam', 'med', 'nbr', 'halo', 'bg', 'photo med/nb', 'verdict'))
    for s in sets:
        base = os.path.join(a.objects, s)
        j = read_lodm(base + '.lodm')['array']
        fw, fh = j['frame']
        for li, L in enumerate(j['layers']):
            cid = L['id'].lower()
            N = decode_slice_mip0(base + '_n.DDS', li, a.work, a.texconv)
            cpath, cs = coverage_slice(base, j, li)
            C = decode_slice_mip0(cpath, cs, a.work, a.texconv)
            st = sheet_stats(N, C)
            side = os.path.join(a.cards, cid + '.txt')
            pm = pn = float('nan')
            tw, th = fw, fh
            if os.path.isfile(side):
                tw, th = photo_frame(side)
                pst = sheet_stats(np.asarray(Image.open(os.path.join(a.cards, cid + '_oct_normal.png')).convert('RGBA')),
                                  np.asarray(Image.open(os.path.join(a.cards, cid + '_oct_albedo.png')).convert('RGBA')))
                pm, pn = pst['med'], pst['nbr']
            resized = (tw, th) != (fw, fh)
            soft = st['med'] < a.min_med or st['nbr'] < a.min_nbr
            verdict = ('SUSPECT' if soft else 'ok') + (' resized' if resized else '')
            print('%-22s %2d %-9s %-34s %-17s %-6s | %5.1f %5.1f %5.1f %5.1f | %5.1f/%5.1f | %s' % (
                s.split('.')[-1], li, cid, os.path.basename(L.get('source', '?'))[:34], '%dx%d->%dx%d' % (tw, th, fw, fh),
                L.get('family', 'pbr'), st['med'], st['nbr'], st['halo'], st['bg'], pm, pn, verdict))
            rows.append(dict(set=s, layer=li, id=cid, source=L.get('source', '?'), photo=[tw, th], frame=[fw, fh],
                             family=L.get('family', 'pbr'), resized=resized, photo_med=pm, photo_nbr=pn, **st))
    if a.json:
        with open(a.json, 'w', encoding='utf-8') as f:
            json.dump(rows, f, indent=1)
    sus = [r for r in rows if r['med'] < a.min_med or r['nbr'] < a.min_nbr]
    print('END SURVEY sets=%d layers=%d resized=%d suspect=%d (suspect and resized %d)' % (
        len(sets), len(rows), sum(r['resized'] for r in rows), len(sus), sum(r['resized'] for r in sus)))
    return 0


def encode_bc3(arr, work, tag, mips, texconv):
    """The repack's BC3 command (encode_slice_texconv with BC3_UNORM), the same switches."""
    png = os.path.join(work, tag + '.png')
    dds = os.path.join(work, tag + '.dds')
    Image.fromarray(arr, 'RGBA').save(png)
    r = subprocess.run([texconv, '-f', 'BC3_UNORM', '-m', str(mips), '-o', work, '-y', '-nologo', png],
                       capture_output=True, text=True, creationflags=NOWIN)
    assert r.returncode == 0 and os.path.isfile(dds), 'texconv failed %s: %s %s' % (tag, r.stdout, r.stderr)
    b = open(dds, 'rb').read()
    return b[148 if b[84:88] == b'DX10' else 128:]


def rgba8_layout(raw):
    assert raw[:4] == b'DDS ' and raw[84:88] == b'DX10'
    h, w = struct.unpack_from('<II', raw, 12)
    mips = max(1, struct.unpack_from('<I', raw, 28)[0])
    dxgi, _dim, _misc, arr = struct.unpack_from('<IIII', raw, 128)
    assert dxgi == 28, 'rvaos dxgi %d' % dxgi
    sizes = [max(1, w >> m) * max(1, h >> m) * 4 for m in range(mips)]
    per = sum(sizes)
    assert len(raw) == HDR + per * arr
    return w, h, mips, arr, sizes, per


def rvaos_chain(mip0, old_blob, w, h, mips):
    """The repack's RGBA8 mip chain (2x2 box, +2 >> 2) of the new R, B, A; G (sky visibility, filled by the SKYVIS
    post-pass) is copied verbatim from the installed slice at every mip."""
    out = bytearray()
    cur = mip0.astype(np.uint16)
    off = 0
    for m in range(mips):
        mw, mh = max(1, w >> m), max(1, h >> m)
        old = np.frombuffer(old_blob, np.uint8, mw * mh * 4, off).reshape(mh, mw, 4)
        lvl = np.ascontiguousarray(cur, np.uint8).copy()
        lvl[..., 1] = old[..., 1]
        out += lvl.tobytes()
        off += mw * mh * 4
        if m + 1 < mips:
            cur = (cur[0::2, 0::2] + cur[0::2, 1::2] + cur[1::2, 0::2] + cur[1::2, 1::2] + 2) >> 2
    return bytes(out)


def refit_layer(cards, cid, legacy, fw, fh):
    """One layer at the set's frame from its photos: albedo, normal, mask, then the repack's own finish
    (dilate everything against the new coverage, repair height). Returns mip-0 albedo, normal, rvaos (G=255)."""
    side = os.path.join(cards, cid + '.txt')
    tw, th = photo_frame(side)
    alb = np.asarray(Image.open(os.path.join(cards, cid + '_oct_albedo.png')).convert('RGBA'))
    nrm = np.asarray(Image.open(os.path.join(cards, cid + '_oct_normal.png')).convert('RGBA'))
    rm = np.asarray(Image.open(os.path.join(cards, cid + ('_oct_gsaos.png' if legacy else '_oct_rmaos.png'))).convert('RGBA'))
    cov = alb[..., 3].copy()
    alb2 = fit_plain(alb, cov, tw, th, fw, fh, True)
    nrm2 = fit_sheet(nrm, cov, tw, th, fw, fh)
    rm2 = fit_plain(rm, cov, tw, th, fw, fh, False)
    ca = alb2[..., 3].copy()
    nrm2 = dilate_frames(nrm2, ca, fw, fh)
    rm2 = dilate_frames(rm2, ca, fw, fh)
    alb2 = dilate_frames(alb2, ca, fw, fh, keep_alpha=True)
    nrm2 = repair_oct_height(nrm2, alb2[..., 3], fw, fh)
    rv = rm2.copy()
    if legacy:
        rv[..., 0] = 255 - rm2[..., 0]
    rv[..., 1] = 255
    return (tw, th), alb2, nrm2, rv


def cmd_refit(a):
    """Refit the named layers (default: every layer whose photo frame differs from the set's frame) into every
    file of the set: `_n` (BC7), the colour sheet(s) `_bc` and/or `_d` (BC3; a mixed set keeps a pbr layer in
    both), `_rvaos` (RGBA8, G kept). Writes the changed files into --stage; every other slice stays verbatim."""
    j = read_lodm(a.set + '.lodm')['array']
    fw, fh = j['frame']
    N = len(j['layers'])
    if a.layers in (None, '', 'resized'):
        layers = [li for li, L in enumerate(j['layers'])
                  if photo_frame(os.path.join(a.cards, L['id'].lower() + '.txt')) != (fw, fh)]
    else:
        layers = [int(x) for x in a.layers.split(',')]
    if not layers:
        print('END REFIT %s nothing to refit' % os.path.basename(a.set))
        return 0
    os.makedirs(a.stage, exist_ok=True)
    os.makedirs(a.work, exist_ok=True)
    files = {}

    def load(suffix):
        if suffix not in files:
            raw = open(a.set + suffix, 'rb').read()
            lay = rgba8_layout(raw) if suffix == '_rvaos.DDS' else dds_layout(raw)
            per, arr = (lay[5], lay[3]) if suffix == '_rvaos.DDS' else (lay[6], lay[4])
            files[suffix] = dict(raw=raw, lay=lay, per=per, arr=arr,
                                 blobs=[raw[HDR + s * per:HDR + (s + 1) * per] for s in range(arr)], touched=set())
        return files[suffix]

    def colour_targets(li):
        """Every (file, slice) that holds layer li's colour."""
        L = j['layers'][li]
        fam = L.get('family', 'pbr')
        famn = sum(1 for x in j['layers'] if x.get('family', 'pbr') == fam)
        out = []
        for suf in ('_bc.DDS', '_d.DDS'):
            if not os.path.isfile(a.set + suf):
                continue
            f = load(suf)
            if f['arr'] == N:
                out.append((suf, li))
            elif suf == '_bc.DDS' and fam == 'pbr' and f['arr'] == famn:
                out.append((suf, int(L['familyLayer'])))
            elif suf == '_d.DDS' and fam == 'legacy' and f['arr'] == famn:
                out.append((suf, int(L['familyLayer'])))
        assert out, 'layer %d: no colour slice found' % li
        return out

    fn, fr = load('_n.DDS'), load('_rvaos.DDS')
    assert fn['arr'] == N and fr['arr'] == N
    w, h, mips = fn['lay'][0], fn['lay'][1], fn['lay'][2]
    for li in layers:
        L = j['layers'][li]
        cid = L['id'].lower()
        legacy = L.get('family', 'pbr') == 'legacy'
        (tw, th), alb, nrm, rv = refit_layer(a.cards, cid, legacy, fw, fh)
        assert alb.shape[:2] == (h, w), (alb.shape, (h, w))
        for nm, im in (('alb', alb), ('nrm', nrm), ('rvaos', rv)):
            Image.fromarray(im, 'RGBA').save(os.path.join(a.work, '%s_s%d.png' % (nm, li)))
        fn['blobs'][li] = encode_bc7(nrm, a.work, 'n_%d' % li, mips, a.texconv)
        fn['touched'].add(li)
        cblob = encode_bc3(alb, a.work, 'c_%d' % li, mips, a.texconv)
        tg = colour_targets(li)
        for suf, s in tg:
            f = files[suf]
            assert len(cblob) == f['per']
            f['blobs'][s] = cblob
            f['touched'].add(s)
        fr['blobs'][li] = rvaos_chain(rv, fr['blobs'][li], w, h, mips)
        fr['touched'].add(li)
        print('layer %d %s %s %s: photo %dx%d -> frame %dx%d; colour into %s' % (
            li, cid, os.path.basename(L.get('source', '?')), 'legacy' if legacy else 'pbr', tw, th, fw, fh,
            ' '.join('%s[%d]' % (s_, k) for s_, k in tg)))
    ok = True
    for suf, f in sorted(files.items()):
        if not f['touched']:
            continue
        new = f['raw'][:HDR] + b''.join(f['blobs'])
        assert len(new) == len(f['raw'])
        kept = [s for s in range(f['arr']) if s not in f['touched']]
        same = all(new[HDR + s * f['per']:HDR + (s + 1) * f['per']] == f['raw'][HDR + s * f['per']:HDR + (s + 1) * f['per']]
                   for s in kept)
        changed = [s for s in sorted(f['touched'])
                   if new[HDR + s * f['per']:HDR + (s + 1) * f['per']] != f['raw'][HDR + s * f['per']:HDR + (s + 1) * f['per']]]
        if suf == '_rvaos.DDS':  # G verbatim at every mip of every touched slice
            for s in f['touched']:
                o = np.frombuffer(f['raw'], np.uint8, f['per'], HDR + s * f['per']).reshape(-1, 4)
                n_ = np.frombuffer(new, np.uint8, f['per'], HDR + s * f['per']).reshape(-1, 4)
                same = same and bool((o[:, 1] == n_[:, 1]).all())
        dst = os.path.join(a.stage, os.path.basename(a.set) + suf)
        with open(dst, 'wb') as fo:
            fo.write(new)
        print('  %-10s touched %s changed %s kept_verbatim %s%s' % (
            suf, sorted(f['touched']), changed, 'ok' if same else 'FAIL', ' (G kept)' if suf == '_rvaos.DDS' else ''))
        ok = ok and same
    print('END REFIT %s layers=%s %s' % (os.path.basename(a.set), layers, 'ok' if ok else 'FAIL'))
    return 0 if ok else 1


def cmd_fit(a):
    j = read_lodm(a.set + '.lodm')['array']
    fw, fh = j['frame']
    layers = [int(x) for x in a.layers.split(',')]
    os.makedirs(a.stage, exist_ok=True)
    os.makedirs(a.work, exist_ok=True)
    src_n = a.set + '_n.DDS'
    raw = open(src_n, 'rb').read()
    w, h, mips, dxgi, arr, sizes, per = dds_layout(raw)
    assert dxgi == 98 and arr == len(j['layers']), 'expected a BC7 _n with one slice per layer'
    blobs = [raw[HDR + s * per:HDR + (s + 1) * per] for s in range(arr)]

    def color_slice(li):
        return coverage_slice(a.set, j, li)
    for li in layers:
        L = j['layers'][li]
        cid = L['id'].lower()
        tw, th = photo_frame(os.path.join(a.cards, cid + '.txt'))
        nrm = np.asarray(Image.open(os.path.join(a.cards, cid + '_oct_normal.png')).convert('RGBA'))
        alb = np.asarray(Image.open(os.path.join(a.cards, cid + '_oct_albedo.png')).convert('RGBA'))
        cpath, cslice = color_slice(li)
        set_alpha = decode_slice_mip0(cpath, cslice, a.work, a.texconv)[..., 3]
        fitted = fit_sheet(nrm, alb[..., 3].copy(), tw, th, fw, fh)
        assert fitted.shape[:2] == set_alpha.shape == (h, w), (fitted.shape, set_alpha.shape, (h, w))
        sl = finish_slice(fitted, set_alpha, fw, fh)
        Image.fromarray(sl, 'RGBA').save(os.path.join(a.work, 'fitted_s%d.png' % li))
        blobs[li] = encode_bc7(sl, a.work, 'n_%d' % li, mips, a.texconv)
        assert len(blobs[li]) == per, 'slice %d encoded %d bytes, expected %d' % (li, len(blobs[li]), per)
        print('layer %d %s %s: photo %dx%d -> frame %dx%d fitted (coverage %s slice %d)' % (
            li, cid, L.get('source', '?'), tw, th, fw, fh, '_' + os.path.basename(cpath).split('_')[-1], cslice))
    dst = os.path.join(a.stage, os.path.basename(src_n))
    with open(dst, 'wb') as f:
        f.write(raw[:HDR] + b''.join(blobs))
    new = open(dst, 'rb').read()
    assert len(new) == len(raw) and new[:HDR] == raw[:HDR]
    kept = [s for s in range(arr) if s not in layers]
    same = all(new[HDR + s * per:HDR + (s + 1) * per] == raw[HDR + s * per:HDR + (s + 1) * per] for s in kept)
    print('END FIT %s layers=%s kept_verbatim=%s %s' % (dst, layers, kept, 'ok' if same else 'FAIL'))
    return 0 if same else 1


# ---- self-test -----------------------------------------------------------------------------------------------

def _angles(nrm, cov):
    x, y, _ = decode_n(nrm)
    return np.degrees(np.arcsin(np.clip(np.sqrt(x * x + y * y), 0, 1)))[cov]


def _err(a, b, cov):
    ax, ay, az = decode_n(a)
    bx, by, bz = decode_n(b)
    d = np.clip(ax * bx + ay * by + az * bz, -1, 1)
    return np.degrees(np.arccos(d))[cov]


def selftest():
    """Known answer: leaves = 4x4 photo blocks (2x2 set texels), each one random normal tilted 30-60 deg, half the
    blocks covered, background xy 0. Two frames whose leaves lean opposite ways (+x / -x) prove frame locality.
    The truth at the set's size is each block's own normal. GREEN: the new law within 1.5 deg median of the
    truth's median, mean error < 1.5 deg, no -x texel in the +x frame. RED: the old bilinear path must miss."""
    rng = np.random.default_rng(1205)
    tw = th = 32
    fw = fh = 16
    nrm = np.zeros((th, 2 * tw, 4), np.uint8)
    nrm[..., :2] = 128
    nrm[..., 2] = 128
    nrm[..., 3] = 255
    alpha = np.zeros((th, 2 * tw), np.uint8)
    truth = np.zeros((fh, 2 * fw, 4), np.uint8)
    truth[..., 3] = 255
    tcov = np.zeros((fh, 2 * fw), bool)
    for f, sign in ((0, 1.0), (1, -1.0)):
        for by in range(th // 4):
            for bx in range(tw // 4):
                if rng.random() < 0.5:
                    continue
                tilt = np.radians(rng.uniform(30, 60))
                az = rng.uniform(-np.pi / 2, np.pi / 2)
                x, y = sign * abs(np.sin(tilt) * np.cos(az)), np.sin(tilt) * np.sin(az)
                px = [int(round((x + 1) * 0.5 * 255)), int(round((y + 1) * 0.5 * 255))]
                ys, xs = slice(by * 4, by * 4 + 4), slice(f * tw + bx * 4, f * tw + bx * 4 + 4)
                nrm[ys, xs, 0], nrm[ys, xs, 1], nrm[ys, xs, 2] = px[0], px[1], 200
                alpha[ys, xs] = 255
                tys, txs = slice(by * 2, by * 2 + 2), slice(f * fw + bx * 2, f * fw + bx * 2 + 2)
                truth[tys, txs, 0], truth[tys, txs, 1], truth[tys, txs, 2] = px[0], px[1], 200
                tcov[tys, txs] = True
    ok = True

    def verdict(name, got, want_pass):
        nonlocal ok
        med_t, med_g = np.median(_angles(truth, tcov)), np.median(_angles(got, tcov))
        err = _err(got, truth, tcov).mean()
        x0 = decode_n(got[:, :fw])[0][tcov[:, :fw]]
        leak = int((x0 < -0.05).sum())
        passed = abs(med_g - med_t) < 1.5 and err < 1.5 and leak == 0
        print('%-22s truth med %5.2f  got med %5.2f  mean err %5.2f deg  cross-frame texels %d -> %s (want %s)' % (
            name, med_t, med_g, err, leak, 'PASS' if passed else 'FAIL', 'PASS' if want_pass else 'FAIL'))
        ok = ok and (passed == want_pass)

    verdict('new law', fit_sheet(nrm, alpha, tw, th, fw, fh), True)
    old = bilinear_old(np.dstack([nrm[..., :3], alpha]), (2 * fw, fh))
    old_n = bilinear_old(nrm, (2 * fw, fh))
    old_n = dilate_frames(old_n, old[..., 3], fw, fh)
    verdict('old bilinear (red)', old_n, False)
    # a non-integer ratio (the 208 -> 112 layer's kind) must run and keep every texel a unit vector
    odd = fit_sheet(nrm, alpha, tw, th, 18, 14)
    ox, oy, _ = decode_n(odd)
    unit = bool((ox * ox + oy * oy <= 1.0 + 0.02).all()) and odd.shape == (14, 36, 4)
    print('non-integer 32->18x14 shape %s unit %s' % (odd.shape, unit))
    ok = ok and unit
    print('END SELFTEST %s' % ('PASS' if ok else 'FAIL'))
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    f = sub.add_parser('fit')
    f.add_argument('--set', required=True)
    f.add_argument('--cards', required=True)
    f.add_argument('--layers', required=True)
    f.add_argument('--stage', required=True)
    f.add_argument('--work', required=True)
    f.add_argument('--texconv', default=TEXCONV)
    v = sub.add_parser('survey')
    v.add_argument('--objects', required=True)
    v.add_argument('--cards', required=True)
    v.add_argument('--work', required=True)
    v.add_argument('--json')
    v.add_argument('--min-med', type=float, default=35.0)
    v.add_argument('--min-nbr', type=float, default=20.0)
    v.add_argument('--texconv', default=TEXCONV)
    r = sub.add_parser('refit')
    r.add_argument('--set', required=True)
    r.add_argument('--cards', required=True)
    r.add_argument('--layers', default='resized')
    r.add_argument('--stage', required=True)
    r.add_argument('--work', required=True)
    r.add_argument('--texconv', default=TEXCONV)
    sub.add_parser('selftest')
    a = ap.parse_args()
    return {'fit': cmd_fit, 'survey': cmd_survey, 'refit': cmd_refit}.get(a.cmd, lambda _a: selftest())(a)


if __name__ == '__main__':
    sys.exit(main())
