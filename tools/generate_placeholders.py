#!/usr/bin/env python3
"""Generate 12 placeholder PNG animation frames for player movement.

Never overwrites an existing frame unless --force is given: the frames in
models/player_movement/player/ are curated assets (the committed idle/
step frames are NOT byte-identical to what this script produces), so a blind
re-run used to silently clobber them. With --force the originals must be
restored from version control or a backup.
"""

import os
import struct
import sys
import zlib

# Repo root, so the script works from any CWD.
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def create_png(width, height, pixels):
    """Create a minimal PNG from RGBA pixel data."""
    def chunk(ctype, data):
        c = ctype + data
        return struct.pack('>I', len(data)) + c + struct.pack('>I', zlib.crc32(c) & 0xffffffff)

    raw = b''
    for y in range(height):
        raw += b'\x00'  # filter byte
        for x in range(width):
            r, g, b, a = pixels[y * width + x]
            raw += struct.pack('BBBB', r, g, b, a)

    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw)) +
            chunk(b'IEND', b''))

def draw_character(w, h, body_color, head_color, eye_dir, step_state):
    """Draw a simple character placeholder."""
    pixels = [(0, 0, 0, 0)] * (w * h)

    def put(x, y, r, g, b, a=255):
        if 0 <= x < w and 0 <= y < h:
            pixels[y * w + x] = (r, g, b, a)

    def fill_rect(x1, y1, x2, y2, r, g, b, a=255):
        for y in range(max(0, y1), min(h, y2)):
            for x in range(max(0, x1), min(w, x2)):
                put(x, y, r, g, b, a)

    # Head (circle-ish)
    fill_rect(8, 2, 24, 16, *head_color)
    # Eyes
    if eye_dir == 'forward':
        put(12, 8, 0, 0, 0); put(14, 8, 0, 0, 0)
        put(18, 8, 0, 0, 0); put(20, 8, 0, 0, 0)
    elif eye_dir == 'backward':
        pass  # no eyes visible from back
    elif eye_dir == 'left':
        put(10, 8, 0, 0, 0); put(12, 8, 0, 0, 0)
    elif eye_dir == 'right':
        put(20, 8, 0, 0, 0); put(22, 8, 0, 0, 0)

    # Body
    fill_rect(10, 16, 22, 28, *body_color)

    # Legs - vary by step_state
    if step_state == 'idle':
        fill_rect(11, 28, 15, 32, *body_color)
        fill_rect(17, 28, 21, 32, *body_color)
    elif step_state == 'step_left':
        fill_rect(9, 28, 13, 32, *body_color)   # left leg forward
        fill_rect(17, 28, 21, 32, *body_color)   # right leg back
    elif step_state == 'step_right':
        fill_rect(11, 28, 15, 32, *body_color)   # left leg back
        fill_rect(19, 28, 23, 32, *body_color)   # right leg forward

    return pixels

def make_frame(direction, step_state):
    """Generate a 32x32 placeholder frame."""
    colors = {
        'forward':  ((100, 160, 100), (200, 170, 130)),
        'backward': ((100, 140, 100), (180, 150, 120)),
        'left':     ((90, 150, 110),  (190, 160, 125)),
        'right':    ((110, 150, 110), (210, 170, 135)),
    }
    body, head = colors[direction]
    pixels = draw_character(32, 32, body, head, direction, step_state)
    return create_png(32, 32, pixels)

out_dir = os.path.join(ROOT, 'models', 'player_movement', 'player')
os.makedirs(out_dir, exist_ok=True)

directions = ['forward', 'backward', 'left', 'right']
states = ['idle', 'step_left', 'step_right']

force = '--force' in sys.argv[1:]
created = skipped = 0
for d in directions:
    for s in states:
        name = f'face_{d}_{s}.png'
        path = os.path.join(out_dir, name)
        if os.path.exists(path) and not force:
            skipped += 1
            print(f'Skipped {path} (exists — pass --force to overwrite)')
            continue
        with open(path, 'wb') as f:
            f.write(make_frame(d, s))
        created += 1
        print(f'Created {path}')

print(f'Done! {created} frame(s) generated, {skipped} kept.')
