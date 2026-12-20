"""Bulk numpy readers for a whole worldspace: every level-0 .lodl height sample, and every .lodi
placement's position and per-instance bytes. Lane TCONF1, 2026-12-20.

Not a third format reader: both decode through the layouts lodl_open_authority.py and
lodgen_native_decode.py already validate, and bulk_heights() checks itself against
lodl_open_authority.Lodt.plane_word before it returns. Use these for censuses; use the two
authority readers for anything per-sample or for the full .lodi tables.

    from lodl_open_authority import Lodt
    import lodl_lodi_bulk as B
    t = Lodt(path_lodl)
    words = B.bulk_heights(t)              # (rows, cols) u16, row 0 SOUTH, raises on a bad scatter
    h0 = B.heights(t, words)               # game units
    P = B.lodi_positions(path_lodi)        # dict of numpy arrays: x y z seed baseId scaleF flags chunk
    h = B.surface_tri(h0, gx, gy, L)       # the drawn level-L mesh at fractional sample coords
"""
import struct
import numpy as np

LODI_MAGIC = b'LODI'
CHUNK_UNITS = 4 * 4096.0


def bulk_heights(t, spot_checks=400, seed=7, verbose=True):
    """Every level-0 height word, scattered once from the progressive pyramid.

    Levels run coarsest first; the coarsest block is a full blockEdge^2 grid, every finer block
    holds (be/2)^2 * 3 words, sub 0 right, 1 below, 2 below-right. The grid is cellsX*spc by
    cellsY*spc with NO +1 edge (a +1 grid leaves 2*(n+1)-1 samples unwritten). Gates: every
    sample written exactly once, and `spot_checks` random samples equal Lodt.plane_word."""
    W = t.cellsX * t.spc
    H = t.cellsY * t.spc
    out = np.zeros((H, W), np.uint16)
    seen = np.zeros((H, W), np.uint8)
    be = t.blockEdge
    coarsest = t.levels - 1
    first = 0
    for L in range(coarsest, -1, -1):
        bx, by = t.blocks_x(L), t.blocks_y(L)
        for bj in range(by):
            for bi in range(bx):
                raw = t._block(first + bj * bx + bi)
                if L == coarsest:
                    n = be * be
                    w = np.frombuffer(raw, '<u2', n, 0)
                    k = np.arange(n)
                    wx, wy = k % be, k // be
                else:
                    half = be // 2
                    n = half * half * 3
                    w = np.frombuffer(raw, '<u2', n, 0)
                    k = np.arange(n)
                    sub = k % 3
                    p = k // 3
                    wx = 2 * (p % half) + (sub != 1)
                    wy = 2 * (p // half) + (sub != 0)
                gx = (bi * be + wx) << L
                gy = (bj * be + wy) << L
                ok = (gx < W) & (gy < H)
                out[gy[ok], gx[ok]] = w[ok]
                np.add.at(seen, (gy[ok], gx[ok]), 1)
        first += bx * by
    once, never, more = int((seen == 1).sum()), int((seen == 0).sum()), int((seen > 1).sum())
    rng = np.random.default_rng(seed)
    mism = 0
    for _ in range(spot_checks):
        x, y = int(rng.integers(0, W)), int(rng.integers(0, H))
        mism += int(out[y, x] != t.plane_word(x, y, 0))
    if verbose:
        print('CONTROL scatter: samples %d, written once %d, never %d, more than once %d' % (seen.size, once, never, more))
        print('CONTROL authority: %d random samples, %d mismatches' % (spot_checks, mism))
    if never or more or mism:
        raise ValueError('bulk_heights: scatter control failed')
    return out


def heights(t, words):
    return (words.astype(np.float64) - 32767.0) * t.quantum


def lodi_positions(path, verbose=True):
    """Instance origins and bytes from the chunk table (32 B rows at offChunks, header 0x68) and
    the 24-byte instance records (offInstances, 0x78): the part every .lodi v3..v15 shares
    (lodgen_native_decode.read_lodi stops at v13; same math as its lines 925-971).
    Coverage is checked per instance; instanceFirst is not assumed cumulative."""
    b = open(path, 'rb').read()
    if b[:4] != LODI_MAGIC:
        raise ValueError('not a .lodi')
    ver = struct.unpack_from('<I', b, 4)[0]
    cw, cs, ce, cn, cells, stride, nChunks, nInst = struct.unpack_from('<hhhhHHII', b, 0x48)
    offChunks, _, offInst = struct.unpack_from('<QQQ', b, 0x68)
    if cells != 4 or stride != 24:
        raise ValueError('chunkCells %d / instanceStride %d' % (cells, stride))
    ch = np.frombuffer(b, np.dtype([('first', '<u4'), ('count', '<u4'), ('zMin', '<f4'), ('zExt', '<f4'),
                                    ('r', '<f4'), ('cro', '<u4'), ('crc', '<u4'), ('res', '<u4')]), nChunks, offChunks)
    ins = np.frombuffer(b, np.dtype([('px', '<u2'), ('py', '<u2'), ('pz', '<u2'), ('r0', '<u2'), ('r1', '<u2'),
                                     ('r2', '<u2'), ('scale', '<u2'), ('baseId', '<u2'), ('ao', 'u1'), ('sky', 'u1'),
                                     ('ground', 'u1'), ('seed', 'u1'), ('flags', '<u2'), ('drawKey', '<u2')]),
                        nInst, offInst)
    ci = np.full(nInst, -1, np.int64)
    cover = np.zeros(nInst, np.int32)
    for k in np.flatnonzero(ch['count']):
        f, n = int(ch['first'][k]), int(ch['count'][k])
        ci[f:f + n] = k
        cover[f:f + n] += 1
    if verbose:
        print('lodi v%d: %d chunks (%d hold instances), %d instances; covered once %d, never %d, twice+ %d' % (
            ver, nChunks, int((ch['count'] > 0).sum()), nInst, int((cover == 1).sum()), int((cover == 0).sum()),
            int((cover > 1).sum())))
    if (cover != 1).any():
        raise ValueError('chunk table does not tile the instance table')
    w = ce - cw + 1
    cx = cw + ci % w
    cy = cn - ci // w
    return {
        'version': ver,
        'x': cx * CHUNK_UNITS + ins['px'] / 65535.0 * CHUNK_UNITS,
        'y': cy * CHUNK_UNITS + ins['py'] / 65535.0 * CHUNK_UNITS,
        'z': ch['zMin'][ci] + ins['pz'] / 65535.0 * ch['zExt'][ci],
        'seed': ins['seed'].astype(np.int64),
        'baseId': ins['baseId'].astype(np.int64),
        'flags': ins['flags'].astype(np.int64),
        'scaleF': ins['scale'] / 8192.0 + np.where(ins['flags'] & 0x80, 8.0, 0.0),
        'chunk': ci,
    }


def _corners(h0, x, y, L):
    s = 1 << L
    H, W = h0.shape
    x0 = np.clip(np.floor(x / s).astype(np.int64) * s, 0, W - 1 - s)
    y0 = np.clip(np.floor(y / s).astype(np.int64) * s, 0, H - 1 - s)
    fx = (x - x0) / s
    fy = (y - y0) / s
    return s, x0, y0, fx, fy, h0[y0, x0], h0[y0, x0 + s], h0[y0 + s, x0], h0[y0 + s, x0 + s]


def surface_bilinear(h0, x, y, L):
    """Level L as a bilinear patch between the stride-2^L samples (x east, y north, sample units)."""
    s, x0, y0, fx, fy, a, b, c, d = _corners(h0, x, y, L)
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def surface_tri(h0, x, y, L):
    """Level L as the drawn triangles. Diagonal per FO4CS FarTerrainQuadtree.hlsli QtCoarseHeight: a
    stride-s quad whose index (x>>L)+(y>>L) is odd splits on the anti-diagonal (x0+s,y0)-(x0,y0+s),
    otherwise on (x0,y0)-(x0+s,y0+s). a=(x0,y0) b=(x0+s,y0) c=(x0,y0+s) d=(x0+s,y0+s)."""
    s, x0, y0, fx, fy, a, b, c, d = _corners(h0, x, y, L)
    anti = (((x0 >> L) + (y0 >> L)) & 1) == 1
    # main diagonal a-d: below (fx >= fy) triangle a,b,d; above triangle a,c,d
    main = np.where(fx >= fy, a + (b - a) * fx + (d - b) * fy, a + (c - a) * fy + (d - c) * fx)
    # anti-diagonal b-c: fx + fy <= 1 triangle a,b,c; else b,c,d
    lo = a + (b - a) * fx + (c - a) * fy
    hi = d + (c - d) * (1 - fx) + (b - d) * (1 - fy)
    antiv = np.where(fx + fy <= 1, lo, hi)
    return np.where(anti, antiv, main)
