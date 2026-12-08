#!/usr/bin/env python3
"""Card sky visibility and the `_rvaos` mask (lanes SKYVIS1127 / SKYVIS1127B, bungo 11-27).

  python card_skyvis.py bake --objects <ws Objects dir> --sheet 512x512 --kernel <card_skyvis_rays.exe>
         --encoder <card_mask_bc7.exe> --stage <dir> --work <dir> [--rays 256] [--layers 0,3] [--red const1]
  python card_skyvis.py pack --objects <dir> --gsaos <the _gsaos before> --sheet 512x512 --sky <a _gsaos whose
         A holds sky> --encoder <exe> --stage <dir> --work <dir>
  python card_skyvis.py gate --dds <_rvaos.dds> --orig <_gsaos before> --sky <sky sheet> --bins <bins.npz> [--d <_d>]

bake: for each layer of the card array (the `.lodm` beside the sheets) the source model's triangle soup
(tools/card_skyvis_assets.py) and the layer's `_d` coverage + `_n` normal/height go to the ray kernel
(tools/card_skyvis_rays.cpp), which returns sky visibility per covered texel. Uncovered texels are
flooded from their covered neighbours inside the frame and the mips are coverage-weighted 2x2 means (a
frame is a multiple of 16 texels, so no mip mixes two frames). finish() then writes, into --stage only:
`<set>_rvaos.DDS`, UNCOMPRESSED RGBA8 (DXGI 28, linear, full mip chain, DX10 header; bungo 11-27: BC7 could not
hold four independent channels on sheets with a subsurface mask) with R = roughness (255 - gloss on
legacy), G = sky, B = AO, A = subsurface, every mip taken from the decoded `_gsaos` and the sky; and
the `.lodm` with the mask key and path -> `rvaos` / `_rvaos`, array.maskLayout "rvaos" and array.specular (one value a
layer: the coverage-weighted mean of the source G). Spec: docs/LODGEN_LODM_FORMAT.md 4.2.

Layout v3 input (lane IMPOSTORSSS3, docs 4.3): a set whose .lodm says array.maskLayout "rmaos"/"gsaos" has one
RGBA8 mask sheet PER FAMILY (`_rmaos` pbr, `_gsaos` legacy), each holding only its family's layers, indexed by the
layer's `familyLayer`. compose_v3() first assembles them into one RGBA8 sheet of every layer in rvaos order
(R roughness: legacy 255 - gloss, pbr as baked; G the old spec/metal, overwritten by the sky; B AO; A
subsurface) in --work, and finish() reads that as an already-rvaos source, keeping the .lodm's array.specular.

gate: per-channel max / mean read-back error against the decoded inputs: every max must be 0 (compared texel
count printed, > 0 required; `--red R|G|B|A` gates a copy off by 1 and must FAIL), the header (RGBA8, same
size / mips / slices), an END line, and the sky per layer: covered mean/min/max, the spread and
the inner-crown vs outer/top means (bins fixed at bake time from the surface points: see BINS).
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

HDR = 148


def lodm(p):
    b = open(p, 'rb').read()
    if b[:4] == b'LODM':   # 'LODM', u32 version, u32 length, JSON: the length word itself can hold a '{' byte
        n = struct.unpack_from('<I', b, 8)[0]
        return json.loads(b[12:12 + n].decode('utf-8').rstrip('\x00'))
    i = b.find(b'{')
    return json.loads(b[i:].decode('utf-8').rstrip('\x00'))


def dds_info(p):
    h = open(p, 'rb').read(HDR)
    assert h[:4] == b'DDS ' and h[84:88] == b'DX10', p
    hh, ww = struct.unpack_from('<II', h, 12)
    mips = max(1, struct.unpack_from('<I', h, 28)[0])
    fmt, _dim, _misc, arr = struct.unpack_from('<IIII', h, 128)
    return ww, hh, mips, fmt, arr


RGBA8 = 28          # DXGI_FORMAT_R8G8B8A8_UNORM: the `_rvaos` sheet (uncompressed, lossless; bungo 11-27)


def mip_sizes(w, h, mips, fmt=77):
    """(width, height, bytes) per mip: block formats (BC3/BC7, 16 B a 4x4) or RGBA8 (4 B a texel)."""
    out = []
    for m in range(mips):
        mw, mh = max(1, w >> m), max(1, h >> m)
        out.append((mw, mh, mw * mh * 4 if fmt == RGBA8 else ((mw + 3) // 4) * ((mh + 3) // 4) * 16))
    return out


def layer_span(w, h, mips, fmt=77):
    return sum(s for _w, _h, s in mip_sizes(w, h, mips, fmt))


def decode(raw, w, h, n):
    return np.asarray(Image.frombytes('RGBA', (w, h), raw, 'bcn', n))


def decode_any(raw, w, h, fmt):
    if fmt == RGBA8:
        return np.frombuffer(raw, np.uint8).reshape(h, w, 4)
    return decode(raw, w, h, 7 if fmt in (98, 99) else 3)


def mip0(path, layer):
    w, h, mips, fmt, _arr = dds_info(path)
    span = layer_span(w, h, mips, fmt)
    with open(path, 'rb') as f:
        f.seek(HDR + layer * span)
        raw = f.read(mip_sizes(w, h, mips, fmt)[0][2])
    return decode_any(raw, w, h, fmt)


# ---- the _rvaos sheet (RGBA8): R roughness, G sky visibility, B AO, A subsurface ----------------------

def sheet_mips(path, layer):
    """Every mip of one layer, decoded RGBA. Block sources are padded to whole 4x4 blocks; RGBA8 is exact size."""
    w, h, mips, fmt, _arr = dds_info(path)
    out = []
    with open(path, 'rb') as f:
        f.seek(HDR + layer * layer_span(w, h, mips, fmt))
        for mw, mh, size in mip_sizes(w, h, mips, fmt):
            pw, ph = (mw, mh) if fmt == RGBA8 else (mw + (-mw) % 4, mh + (-mh) % 4)
            out.append(decode_any(f.read(size), pw, ph, fmt))
    return out


def mask_a(path, layer):
    """A of every mip of one layer of a sheet whose A holds the subsurface mask (None without a path)."""
    return [m[..., 3].copy() for m in sheet_mips(path, layer)] if path else None


def rvaos_layer(g_path, layer, sky, sub=None, already_rvaos=False):
    """The values meant for one layer: R = roughness (255 - gloss when source is legacy _gsaos, kept as-is when
    source is already _rvaos), G = sky (list of padded uint8 mips), B AO, A subsurface."""
    out = []
    for k, (m, s) in enumerate(zip(sheet_mips(g_path, layer), sky)):
        v = m.copy()
        if not already_rvaos:
            v[..., 0] = 255 - m[..., 0]
        v[..., 1] = s
        if sub is not None:
            v[..., 3] = sub[k]
        out.append(v)
    return out


def write_rvaos(g_path, sky_by_layer, dst, work=None, sub_path='', already_rvaos=False):
    """RGBA8 (DXGI 28, linear, full mip chain, DX10 header) copy of `g_path` with the rvaos channels, written
    losslessly; returns (max error, mean error, texel count) of the read-back against the values meant."""
    W, H, mips, fmt, nl = dds_info(g_path)
    meant = []
    for li in range(nl):
        meant += rvaos_layer(g_path, li, sky_by_layer[li], mask_a(sub_path, li), already_rvaos=already_rvaos)
    hdr = bytearray(open(g_path, 'rb').read(HDR))
    struct.pack_into('<I', hdr, 128, RGBA8)
    flags = struct.unpack_from('<I', hdr, 8)[0]
    struct.pack_into('<I', hdr, 8, (flags & ~0x80000) | 0x8)      # DDSD_PITCH in place of DDSD_LINEARSIZE
    struct.pack_into('<I', hdr, 20, W * 4)                         # pitch of mip 0
    sizes = mip_sizes(W, H, mips, RGBA8)
    parts = [bytes(hdr)]
    k = 0
    for li in range(nl):
        for mw, mh, _s in sizes:
            parts.append(np.ascontiguousarray(meant[k][:mh, :mw], np.uint8).tobytes())
            k += 1
    body = b''.join(parts[1:])
    assert len(body) == nl * layer_span(W, H, mips, RGBA8), (len(body), nl * layer_span(W, H, mips, RGBA8))
    open(dst, 'wb').write(parts[0] + body)
    return channel_error(dst, meant)


def channel_error(dst, meant):
    """Decode `dst` back; max and mean |got - meant| per channel over every mip of every layer, and the count."""
    W, H, mips, fmt, nl = dds_info(dst)
    mx = np.zeros(4, int)
    over = np.zeros(4, int)
    tot = np.zeros(4)
    cnt = 0
    k = 0
    sizes = mip_sizes(W, H, mips, fmt)
    for li in range(nl):
        for (mw, mh, _s), got in zip(sizes, sheet_mips(dst, li)):
            d = np.abs(got[:mh, :mw].astype(int) - meant[k][:mh, :mw].astype(int))
            mx = np.maximum(mx, d.reshape(-1, 4).max(0))
            tot += d.reshape(-1, 4).sum(0)
            over += (d.reshape(-1, 4) > 0).sum(0)
            cnt += mw * mh
            k += 1
    print('    texels with error > 0: R %d G %d B %d A %d of %d compared' % (*over, cnt))
    return mx, tot / max(cnt, 1), cnt


def card_specular(g_path, d_path, layers):
    """Per layer: the coverage-weighted mean of the source G (specular, or metallic on pbr) at mip 0, 0..1."""
    out = []
    for li, L in enumerate(layers):
        g = mip0(g_path, li)[..., 1].astype(np.float64)
        cov = mip0(d_path, li)[..., 3].astype(np.float64)
        wgt = np.where(cov >= int(L.get('coverage', {}).get('test', 128)), cov, 0.0)
        out.append(round(float((g * wgt).sum() / wgt.sum()) / 255.0, 4) if wgt.sum() > 0 else 0.0)
    return out


def write_lodm(src, dst, specular):
    """The card .lodm with the mask under key `rvaos` -> `_rvaos`, array.maskLayout "rvaos" and array.specular per layer."""
    j = lodm(src)
    arr = j['array']
    assert len(specular) == len(arr['layers'])
    arr['maskLayout'] = 'rvaos'
    arr['specular'] = specular
    for fam in ('legacy', 'pbr'):
        t = j['textures'].get(fam, {})
        for key in ('gsaos', 'rmaos'):
            if key in t:
                t['rvaos'] = t.pop(key).replace('_gsaos.', '_rvaos.').replace('_rmaos.', '_rvaos.')
    body = json.dumps(j, separators=(',', ':'), sort_keys=True, ensure_ascii=False).encode('utf-8')
    head = open(src, 'rb').read(8)
    open(dst, 'wb').write(head + struct.pack('<I', len(body)) + body)


def report_error(name, mx, mean, cnt):
    flag = [c for c, v in zip('RGBA', mx) if v > 0]
    print('  rgba8 %s compared %d texels | max R %d G %d B %d A %d | mean R %.4f G %.4f B %.4f A %.4f%s'
          % (name, cnt, mx[0], mx[1], mx[2], mx[3], mean[0], mean[1], mean[2], mean[3],
             ' | ERROR in: ' + ','.join(flag) if flag else ''))
    return len(flag)


# ---- flood + mips ----------------------------------------------------------------------------------

def flood(v, covered, fw, fh):
    """Fill uncovered texels from covered neighbours, never across a frame border."""
    from scipy import ndimage
    v = v.astype(np.float32).copy()
    H, W = v.shape
    for j in range(H // fh):
        for i in range(W // fw):
            sl = (slice(j * fh, (j + 1) * fh), slice(i * fw, (i + 1) * fw))
            c = covered[sl]
            if c.all():
                continue
            if not c.any():                # nothing covered in the frame: open sky
                v[sl] = 255.0
                continue
            _d, (iy, ix) = ndimage.distance_transform_edt(~c, return_indices=True)
            f = v[sl]
            v[sl] = f[iy, ix]              # each texel takes its nearest covered texel's value
    return v


def mip_chain(v0, w0, mips):
    """v0 flooded float (H, W); w0 coverage weight 0/1. Coverage-weighted 2x2 means."""
    out = [v0]
    v, w = v0, w0.astype(np.float32)
    for _m in range(1, mips):
        H, W = v.shape
        vb = v.reshape(H // 2, 2, W // 2, 2)
        wb = w.reshape(H // 2, 2, W // 2, 2)
        num = (vb * wb).sum((1, 3))
        den = wb.sum((1, 3))
        nv = np.where(den > 0, num / np.maximum(den, 1e-9), vb.mean((1, 3)))
        v, w = nv, (den > 0).astype(np.float32)
        out.append(v)
    return out


# ---- bins (fixed before the first run, lane SKYVIS1127) ----------------------------------------------
# Over a layer's covered texels with a primary-ray surface point: r = distance from the layer's vertical
# axis (centre x, y), z = height. R = 95th percentile of r, z0/z1 = 5th/95th percentile of z, zr = (z-z0)/(z1-z0).
#   inner = r <= 0.35 R and 0.35 <= zr <= 0.75      (inside the crown, above the trunk)
#   outer = r >= 0.75 R and zr >= 0.35, or zr >= 0.90 (the crown's skin and its top)
BIN_INNER, BIN_OUTER = 1, 2


def bins_of(pos, state, centre):
    b = np.zeros(state.shape, np.uint8)
    m = state == 1
    if m.sum() < 32:
        return b
    x, y, z = pos[..., 0], pos[..., 1], pos[..., 2]
    r = np.hypot(x - centre[0], y - centre[1])
    R = np.percentile(r[m], 95)
    z0, z1 = np.percentile(z[m], 5), np.percentile(z[m], 95)
    zr = (z - z0) / max(z1 - z0, 1e-6)
    inner = m & (r <= 0.35 * R) & (zr >= 0.35) & (zr <= 0.75)
    outer = m & (((r >= 0.75 * R) & (zr >= 0.35)) | (zr >= 0.90))
    b[inner] = BIN_INNER
    b[outer] = BIN_OUTER
    return b


# ---- bake ---------------------------------------------------------------------------------------------

def write_job(path, W, H, oct_n, conv, half, centre, span, off, cov_test, cov, nrm, tris, maps):
    with open(path, 'wb') as f:
        f.write(struct.pack('<I7i', 0x31564B53, W, H, oct_n, oct_n, oct_n, 0, conv))
        f.write(struct.pack('<2f3ff', half[0], half[1], centre[0], centre[1], centre[2], span))
        f.write(struct.pack('<%df' % len(off), *off))
        f.write(struct.pack('<i', cov_test))
        f.write(cov.astype(np.uint8).tobytes())
        f.write(nrm.astype(np.uint8).tobytes())
        f.write(struct.pack('<i', len(tris)))
        buf = bytearray()
        for p, m, thr, uv in tris:
            buf += struct.pack('<9fii6f', *p, m, thr, *uv)
        f.write(buf)
        f.write(struct.pack('<i', len(maps)))
        for w, h, a in maps:
            f.write(struct.pack('<ii', w, h))
            f.write(a)


def compose_v3(base, arr, work):
    """Layout v3 (per-family RGBA8 masks, docs 4.3) -> one RGBA8 sheet of every layer in rvaos channel order, in
    `work`. Refuses a layer whose family sheet is missing, not RGBA8, too short, or not the set's size and mips."""
    layers = arr['layers']
    nl = len(layers)
    srcs = {}
    for fam, sfx in (('legacy', '_gsaos.DDS'), ('pbr', '_rmaos.DDS')):
        if any(L.get('family') == fam for L in layers):
            p = base + sfx
            if not os.path.isfile(p):
                raise SystemExit('v3 compose: %s layers but no %s' % (fam, p))
            srcs[fam] = (p, dds_info(p))
    shapes = {(w, h, m) for _p, (w, h, m, _f, _n) in srcs.values()}
    if len(shapes) != 1:
        raise SystemExit('v3 compose: family masks differ in size/mips %s' % sorted(shapes))
    W, H, mips = shapes.pop()
    for fam, (p, (_w, _h, _m, fmt, n)) in srcs.items():
        if fmt != RGBA8:
            raise SystemExit('v3 compose: %s is DXGI %d, not RGBA8' % (p, fmt))
        need = 1 + max(int(L['familyLayer']) for L in layers if L.get('family') == fam)
        if n < need:
            raise SystemExit('v3 compose: %s holds %d slices, its layers need %d' % (p, n, need))
    sizes = mip_sizes(W, H, mips, RGBA8)
    parts = []
    for L in layers:
        p = srcs[L['family']][0]
        for (mw, mh, _s), m in zip(sizes, sheet_mips(p, int(L['familyLayer']))):
            v = m[:mh, :mw].copy()
            if L['family'] == 'legacy':
                v[..., 0] = 255 - v[..., 0]
            parts.append(np.ascontiguousarray(v, np.uint8).tobytes())
    first = next(iter(srcs.values()))[0]
    hdr = bytearray(open(first, 'rb').read(HDR))
    struct.pack_into('<I', hdr, 140, nl)                           # DX10 arraySize: every layer of the set
    body = b''.join(parts)
    assert len(body) == nl * layer_span(W, H, mips, RGBA8), (len(body), nl * layer_span(W, H, mips, RGBA8))
    os.makedirs(work, exist_ok=True)
    dst = os.path.join(work, os.path.basename(base) + '_v3mask.DDS')
    open(dst, 'wb').write(bytes(hdr) + body)
    print('  v3 compose: %d layers (%s) -> %s' % (nl, ', '.join('%s %s' % (f, os.path.basename(s[0]))
          for f, s in srcs.items()), os.path.basename(dst)))
    return dst


def mask_source(a, base, arr):
    """The mask sheet the bake reads: an existing `_rvaos`, else a v3 compose, else the old `_gsaos`."""
    if os.path.isfile(base + '_rvaos.DDS'):
        return base + '_rvaos.DDS'
    if arr.get('maskLayout') in ('rmaos', 'gsaos'):
        return compose_v3(base, arr, a.work)
    return base + '_gsaos.DDS'


def bake(a):
    import card_skyvis_assets as assets
    base = os.path.join(a.objects, a.ws + '.LodgenCards.' + a.sheet)
    j = lodm(base + '.lodm')
    arr = j['array']
    oct_n = int(arr['oct'])
    d_path = base + '_d.DDS' if os.path.isfile(base + '_d.DDS') else base + '_bc.DDS'
    n_path = base + '_n.DDS'
    g_path = mask_source(a, base, arr)
    a._mask_src = g_path
    W, H, mips, fmt, nl = dds_info(g_path)
    assert fmt in (77, RGBA8) and dds_info(d_path)[:2] == (W, H) and dds_info(n_path)[:2] == (W, H), 'sheet layout'
    assert nl == len(arr['layers']), (nl, len(arr['layers']))
    fw, fh = W // oct_n, H // oct_n
    span = layer_span(W, H, mips)
    os.makedirs(a.stage, exist_ok=True)
    os.makedirs(a.work, exist_ok=True)
    store = getattr(a, '_store', None)
    soups = {}
    want = [int(x) for x in a.layers.split(',')] if a.layers else range(nl)
    binsave = {}
    sky = {}
    t_all = time.time()
    for li in want:
        L = arr['layers'][li]
        src = L['source']
        if src not in soups:
            hits = store.find_by_basename(src.lower())
            if not hits:
                raise SystemExit('source not found: ' + src)
            tris, maps, notes = assets.soup(store, hits[0][0])
            soups[src] = (tris, maps, hits[0])
            print('  soup %s <- %s (%s): %d tris, %d maps; %s' % (src, hits[0][0], os.path.basename(hits[0][1]),
                  len(tris), len(maps), '; '.join(n for n in notes if not n.startswith('shape'))))
        tris, maps, _hit = soups[src]
        d0 = mip0(d_path, li)
        n0 = mip0(n_path, li)
        test = int(L.get('coverage', {}).get('test', 128))
        cov = d0[..., 3]
        conv = 0 if L.get('conv') == 'legacyBake' else 1
        job = os.path.join(a.work, 'job.bin')
        out = os.path.join(a.work, 'out.bin')
        write_job(job, W, H, oct_n, conv, L['half'], L['center'], float(L['depthSpan']), L['frameOffset'], test,
                  cov, n0[..., :3], tris, maps)
        cmd = [a.kernel, job, out, str(a.rays)] + (['--red', a.red] if a.red else [])
        t0 = time.time()
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            raise SystemExit('kernel rc %d %s' % (r.returncode, r.stderr))
        print('  layer %d %s: %s (wall %.1f s)' % (li, src, r.stdout.strip(), time.time() - t0))
        raw = open(out, 'rb').read()
        vis = np.frombuffer(raw, np.uint8, W * H).reshape(H, W)
        state = np.frombuffer(raw, np.uint8, W * H, W * H).reshape(H, W)
        pos = np.frombuffer(raw, np.float32, W * H * 3, 2 * W * H).reshape(H, W, 3)
        covered = state > 0
        binsave['layer%d' % li] = bins_of(pos, state, L['center'])
        v0 = flood(vis, covered, fw, fh)
        chain = mip_chain(v0, covered, mips)
        sky[li] = [np.pad(np.clip(np.rint(v), 0, 255).astype(np.uint8), ((0, (-v.shape[0]) % 4), (0, (-v.shape[1]) % 4)),
                          mode='edge') for v in chain]
    np.savez_compressed(os.path.join(a.stage, os.path.basename(base) + '_rvaos.DDS.bins.npz'), **binsave)
    finish(a, base, sky)
    print('BAKE %s layers %d rays %d wall %.1f s' % (a.sheet, len(list(want)), a.rays, time.time() - t_all))


def finish(a, base, sky):
    """Write `<set>_rvaos.DDS` (RGBA8) and the `.lodm` that names it into --stage; layers without a sky value
    (a --layers run) read open sky (255)."""
    d_path = base + '_d.DDS' if os.path.isfile(base + '_d.DDS') else base + '_bc.DDS'
    default_g = getattr(a, '_mask_src', '') or (base + '_rvaos.DDS' if os.path.isfile(base + '_rvaos.DDS') else base + '_gsaos.DDS')
    g_path = getattr(a, 'gsaos', '') or default_g
    W, H, mips, fmt, nl = dds_info(g_path)
    already_rvaos = (fmt == RGBA8)
    for li in range(nl):
        if li not in sky:
            sky[li] = [np.full((mh + (-mh) % 4, mw + (-mw) % 4), 255, np.uint8) for mw, mh, _s in mip_sizes(W, H, mips)]
    dst = os.path.join(a.stage, os.path.basename(base) + '_rvaos.DDS')
    mx, mean, cnt = write_rvaos(g_path, sky, dst, sub_path=getattr(a, 'mask_a', ''), already_rvaos=already_rvaos)
    report_error(os.path.basename(dst), mx, mean, cnt)
    j = lodm(base + '.lodm')
    if already_rvaos and 'specular' in j['array'] and len(j['array']['specular']) == nl:
        spec = j['array']['specular']
    else:
        spec = card_specular(g_path, d_path, j['array']['layers'])
    write_lodm(base + '.lodm', os.path.join(a.stage, os.path.basename(base) + '.lodm'), spec)
    print('  specular per layer', spec)
    print('WROTE', dst)


def pack(a):
    """The rvaos sheet from a sheet set that already has its sky (the 11-27 SKYVIS `_gsaos` A): no rays."""
    base = os.path.join(a.objects, a.ws + '.LodgenCards.' + a.sheet)
    W, H, mips, fmt, nl = dds_info(a.sky)
    sky = {li: [m[..., 3].copy() for m in sheet_mips(a.sky, li)] for li in range(nl)}
    finish(a, base, sky)


# ---- gate ---------------------------------------------------------------------------------------------

def gate(a):
    """--dds the `_rvaos` sheet, --orig the `_gsaos` it came from, --sky the sheet whose A held the sky."""
    if a.red:
        # the red: a copy of the sheet with ONE channel of one texel row off by 1 (mip 0, layer 0); it must FAIL
        raw = bytearray(open(a.dds, 'rb').read())
        ch = 'RGBA'.index(a.red)
        W0 = dds_info(a.dds)[0]
        for x in range(min(W0, 64)):
            i = HDR + x * 4 + ch
            raw[i] = raw[i] - 1 if raw[i] == 255 else raw[i] + 1
        red_path = os.path.join(os.path.dirname(os.path.abspath(a.bins)), 'red_%s.DDS' % a.red)
        open(red_path, 'wb').write(bytes(raw))
        print('RED: %s channel %s +-1 on 64 texels of mip 0 layer 0 -> %s' % (a.red, a.red, red_path))
        a.dds = red_path
    W, H, mips, fmt, nl = dds_info(a.dds)
    oW, oH, omips, ofmt, onl = dds_info(a.orig)
    fails = 0
    size_ok = os.path.getsize(a.dds) == HDR + nl * layer_span(W, H, mips, fmt)
    hdr_ok = fmt == RGBA8 and (W, H, mips, nl) == (oW, oH, omips, onl) and size_ok
    print('GATE %s dxgi %d (28 = R8G8B8A8_UNORM), %dx%d mips %d layers %d, source %dx%d mips %d layers %d, size ok %s'
          % (os.path.basename(a.dds), fmt, W, H, mips, nl, oW, oH, omips, onl, size_ok))
    fails += not hdr_ok
    meant = []
    for li in range(nl):
        sky = [m[..., 3] for m in sheet_mips(a.sky, li)]
        meant += rvaos_layer(a.orig, li, sky, mask_a(a.mask_a, li))
    mx, mean, cnt = channel_error(a.dds, meant)
    flags = report_error('read-back vs decoded inputs (R 255-gloss, G sky = old A, B AO, A subsurface)', mx, mean, cnt)
    exact = cnt > 0 and flags == 0
    fails += not exact
    crown_fails = 0
    bins = np.load(a.bins)
    d_path = a.d or a.orig.replace('_gsaos', '_d')
    sheet = []
    for li in range(nl):
        key = 'layer%d' % li
        if key not in bins:
            continue
        G = sheet_mips(a.dds, li)[0][:H, :W, 1].astype(np.float32) / 255.0
        cov = mip0(d_path, li)[..., 3] >= 128
        b = bins[key]
        c = G[cov]
        sd = float(c.std()) if c.size else 0.0
        mi = float(G[b == BIN_INNER].mean()) if (b == BIN_INNER).any() else float('nan')
        mo = float(G[b == BIN_OUTER].mean()) if (b == BIN_OUTER).any() else float('nan')
        judged = (b == BIN_INNER).sum() >= 16 and (b == BIN_OUTER).sum() >= 16
        bad = sd < 0.03 or (judged and not mi < mo)
        crown_fails += bad
        sheet.append(c)
        print('  layer %d sky (G) covered %d mean %.3f min %.3f max %.3f sd %.3f | inner %d %.3f outer %d %.3f %s'
              % (li, c.size, c.mean(), c.min(), c.max(), sd, (b == BIN_INNER).sum(), mi, (b == BIN_OUTER).sum(), mo,
                 ('FAIL' if bad else 'ok') + ('' if judged else ' (inner/outer not judged: too few)')))
    allc = np.concatenate(sheet) if sheet else np.zeros(1)
    print('SHEET %s covered %d sky mean %.3f min %.3f max %.3f layers %d crown-fail layers %d (reported by name, not '
          'part of the exactness result) channels with error %d'
          % (os.path.basename(a.dds), allc.size, allc.mean(), allc.min(), allc.max(), len(sheet), crown_fails, flags))
    print('END %s exact %s header %s compared %d max R %d G %d B %d A %d crown_fail_layers %d'
          % ('PASS' if fails == 0 else 'FAIL', exact, hdr_ok, cnt, *mx, crown_fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest='cmd', required=True)
    b = sp.add_parser('bake')
    b.add_argument('--objects', required=True)
    b.add_argument('--ws', default='Commonwealth')
    b.add_argument('--sheet', required=True, help='comma list of WxH, or all')
    b.add_argument('--kernel', required=True)
    b.add_argument('--stage', required=True)
    b.add_argument('--work', required=True)
    b.add_argument('--rays', type=int, default=256)
    b.add_argument('--layers', default='')
    b.add_argument('--red', default='')
    b.add_argument('--data', default=r'X:/Programs/Steam/steamapps/common/Fallout 4/Data')
    b.add_argument('--mod-archive', action='append', default=[])
    b.add_argument('--encoder', default='', help='unused since the RGBA8 ruling (kept so old command lines run)')
    k = sp.add_parser('pack')
    k.add_argument('--objects', required=True, help='the card set: .lodm, _d')
    k.add_argument('--gsaos', required=True, help='the _gsaos before any sky pass')
    k.add_argument('--ws', default='Commonwealth')
    k.add_argument('--sheet', required=True)
    k.add_argument('--sky', required=True, help='a _gsaos whose A holds sky visibility')
    k.add_argument('--stage', required=True)
    k.add_argument('--work', required=True)
    k.add_argument('--encoder', default='', help='unused since the RGBA8 ruling')
    k.add_argument('--mask-a', default='', help='a sheet whose A holds the subsurface mask (when --gsaos A was overwritten by the sky)')
    g = sp.add_parser('gate')
    g.add_argument('--dds', required=True)
    g.add_argument('--orig', required=True)
    g.add_argument('--sky', required=True)
    g.add_argument('--bins', required=True)
    g.add_argument('--d', default='')
    g.add_argument('--mask-a', default='', help='the same --mask-a the pack used')
    g.add_argument('--red', default='', choices=['', 'R', 'G', 'B', 'A'], help='gate a copy with that channel off by 1: must FAIL')
    a = ap.parse_args()
    if a.cmd == 'gate':
        return gate(a)
    if a.cmd == 'pack':
        os.makedirs(a.stage, exist_ok=True)
        os.makedirs(a.work, exist_ok=True)
        return pack(a)
    import card_skyvis_assets as assets
    t0 = time.time()
    a._store = assets.Store(a.data, mod_archives=a.mod_archive)
    print('archives %d indexed in %.1f s' % (len(a._store.archives), time.time() - t0))
    sheets = a.sheet.split(',')
    if sheets == ['all']:
        sheets = sorted(f.split('.LodgenCards.')[1][:-5] for f in os.listdir(a.objects)
                        if '.LodgenCards.' in f and f.startswith(a.ws + '.') and f.endswith('.lodm'))
    for s in sheets:
        a.sheet = s
        bake(a)
    return 0


if __name__ == '__main__':
    sys.exit(main())
