import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD
MODELS = os.path.join(ROOT, "models")  # faces live in models/player/ (see models/README.md)

def read_png(path):
    with open(path, 'rb') as f:
        f.read(8); chunks = []
        while True:
            raw = f.read(4)
            if len(raw) < 4: break
            length = struct.unpack('>I', raw)[0]
            ctype = f.read(4); data = f.read(length); f.read(4)
            chunks.append((ctype, data))
    ihdr = chunks[0][1]
    w, h = struct.unpack('>II', ihdr[:8])
    idat = b''
    for ct, d in chunks:
        if ct == b'IDAT': idat += d
    raw = zlib.decompress(idat)
    stride = w * 4
    px = bytearray(h * stride); prev = bytearray(stride); off = 0
    for y in range(h):
        ft = raw[off]; off += 1
        cur = bytearray(raw[off:off+stride]); off += stride
        if ft == 1:
            for i in range(4, stride): cur[i] = (cur[i]+cur[i-4]) & 0xFF
        elif ft == 2:
            for i in range(stride): cur[i] = (cur[i]+prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                a = cur[i-4] if i >= 4 else 0
                cur[i] = (cur[i] + (a + prev[i]) // 2) & 0xFF
        elif ft == 4:
            for i in range(stride):
                a = cur[i-4] if i >= 4 else 0; b = prev[i]; c = prev[i-4] if i >= 4 else 0
                p = a+b-c; pa,pb,pc = abs(p-a),abs(p-b),abs(p-c)
                pr = a if pa<=pb and pa<=pc else (b if pb<=pc else c)
                cur[i] = (cur[i]+pr) & 0xFF
        px[y*stride:(y+1)*stride] = cur; prev = cur
    return w, h, px

def write_png(path, w, h, px):
    def chunk(ct, d):
        c = ct+d
        return struct.pack('>I',len(d)) + c + struct.pack('>I', zlib.crc32(c)&0xFFFFFFFF)
    raw = bytearray(); s = w*4
    for y in range(h):
        raw.append(0)
        raw.extend(px[y*s:(y+1)*s])
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)))
        f.write(chunk(b'IDAT', zlib.compress(bytes(raw), 9)))
        f.write(chunk(b'IEND', b''))

def gp(px, w, x, y):
    if 0 <= x < w and 0 <= y:
        i = (y*w+x)*4; return px[i],px[i+1],px[i+2],px[i+3]
    return 0,0,0,0

def sp(px, w, x, y, r, g, b, a):
    if 0 <= x < w and 0 <= y:
        i = (y*w+x)*4; px[i],px[i+1],px[i+2],px[i+3] = r,g,b,a

def fb_step(w, h, base, left_shrink, left_grow, right_shrink, right_grow):
    """Front/back view: independently shrink/extend each leg."""
    # Find character horizontal bounds
    min_x, max_x = w, 0
    for x in range(w):
        for y in range(h):
            if gp(base, w, x, y)[3] > 0:
                min_x = min(min_x, x); max_x = max(max_x, x); break
    cx = (min_x + max_x) // 2
    lt = int(h * 0.55)  # leg top

    me = max(left_grow, right_grow, 0)
    nh = h + me; nw = w
    np_ = bytearray(nw * nh * 4)

    for y in range(h):
        for x in range(w):
            r, g, b, a = gp(base, w, x, y)
            if a == 0: continue
            if y < lt:
                sp(np_, nw, x, y, r, g, b, a)
            else:
                lr = h - lt
                ry = y - lt
                is_left = x < cx
                shrink = left_shrink if is_left else right_shrink
                grow = left_grow if is_left else right_grow

                kept = lr - shrink
                if ry >= kept:
                    continue

                sp(np_, nw, x, y, r, g, b, a)

                if grow > 0 and ry >= lr - grow:
                    ext = grow - (lr - 1 - ry)
                    for dy in range(1, ext + 1):
                        sp(np_, nw, x, y + dy, r, g, b, a)

    return nw, nh, np_

def lr_step(w, h, base, shift_x, shift_y):
    """Left/right view: horizontal shift + vertical bob."""
    pt = max(0, -shift_y); pl = max(0, -shift_x)
    pr2 = max(0, shift_x); pb = max(0, shift_y)
    nw = w + pl + pr2; nh = h + pt + pb
    np_ = bytearray(nw * nh * 4)
    ly = int(h * 0.55)
    for y in range(h):
        for x in range(w):
            r, g, b, a = gp(base, w, x, y)
            if a == 0: continue
            if y < ly:
                sp(np_, nw, x + pl, y + pt, r, g, b, a)
            else:
                sp(np_, nw, x + pl + shift_x, y + pt + shift_y, r, g, b, a)
    return nw, nh, np_

out_dir = os.path.join(ROOT, 'models', 'player_movement', 'player')
os.makedirs(out_dir, exist_ok=True)

# Forward/backward: VERY BIG leg length difference (28px shrink, 32px grow)
for d in ['forward', 'backward']:
    w, h, px = read_png(os.path.join(MODELS, 'player', f'face_{d}.png'))
    # step_left: left leg shorter, right leg longer
    nw, nh, np = fb_step(w, h, px, 28, 0, 0, 32)
    write_png(os.path.join(out_dir, f'face_{d}_step_left.png'), nw, nh, np)
    print(f'face_{d}_step_left: {nw}x{nh}')
    # step_right: left leg longer, right leg shorter
    nw, nh, np = fb_step(w, h, px, 0, 32, 28, 0)
    write_png(os.path.join(out_dir, f'face_{d}_step_right.png'), nw, nh, np)
    print(f'face_{d}_step_right: {nw}x{nh}')

# Left/right: enhanced with bigger shift and bob
for d in ['left', 'right']:
    w, h, px = read_png(os.path.join(MODELS, 'player', f'face_{d}.png'))
    for sn, sx, sy in [('step_left', -8, -5), ('step_right', 8, -5)]:
        nw, nh, np = lr_step(w, h, px, sx, sy)
        write_png(os.path.join(out_dir, f'face_{d}_{sn}.png'), nw, nh, np)
        print(f'face_{d}_{sn}: {nw}x{nh}')

print('\nDone! Forward/backward leg change now very visible (15-18px).')
