#!/usr/bin/env python3
"""Fit a photographed impostor card into a card array whose frame is smaller than the photo (lane IMPNRM1, 12-05).

  python card_fit.py fit --set <Objects>/<ws>.LodgenCards.<WxH> --cards <photo dir> --layers 1,2,3,4
         --stage <dir> --work <dir> [--texconv <texconv.exe>]
  python card_fit.py selftest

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
        """The layer's coverage sheet and slice. A mixed set holds `_bc` for its pbr layers only (indexed by
        familyLayer) and `_d` for all N or for its legacy layers: decide by each file's own slice count."""
        L = j['layers'][li]
        fam = L.get('family', 'pbr')
        path = a.set + ('_bc.DDS' if fam == 'pbr' and os.path.isfile(a.set + '_bc.DDS') else '_d.DDS')
        n_slices = dds_layout(open(path, 'rb').read())[4]
        if n_slices == arr:
            return path, li
        if n_slices == sum(1 for x in j['layers'] if x.get('family', 'pbr') == fam):
            return path, int(L['familyLayer'])
        raise SystemExit('layer %d: %s has %d slices, neither %d layers nor the %s family count' % (
            li, path, n_slices, arr, fam))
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
    sub.add_parser('selftest')
    a = ap.parse_args()
    return cmd_fit(a) if a.cmd == 'fit' else selftest()


if __name__ == '__main__':
    sys.exit(main())
