"""cmpwide.py WIDE REF [--rows y0,y1] [--out diff.png] [--tol 8]

Widescreen check: the true-widescreen view (same focal length, more columns)
must show exactly the 4:3 picture in its middle.  Compares the middle of a
wide frame with a 4:3 frame of the same moment and counts differing pixels.

  WIDE  a wide frame (.bmp/.png) or a folder (its newest hr_*/shot_* image)
  REF   the 4:3 frame (or folder) - the original 1x game screen is the truth
  --rows  only these rows of REF (the 3D view, e.g. 0,160 - the HUD differs)
  --out   picture: wide middle | 4:3 / difference x4 (default cmpwide.png)

The wide frame may be N x (height = N * REF height): it is reduced to 1x
(nearest) before comparing.  Make both frames from the same standing moment:
two hidden runs with the same scripted route, the wide one with its own ini
(<ENV>INI) and window size (<ENV>WINSIZE), e.g.

  rm shots/*; <ENV>INI=testcfg/narrow1.ini <ENV>SHOT=1000 ./run_ingame.sh 40; mv shots ref
  <ENV>INI=testcfg/wide1.ini <ENV>WINSIZE=1816x960 <ENV>HRSHOT=1000 ./run_ingame.sh 40
  python tools/cmpwide.py shots ref --rows 0,160

A handful of differing pixels is noise; hundreds or more is a real
difference - look at the picture.  Exit code 0 = within --max (default 50).
"""
import argparse, glob, os, sys
from PIL import Image, ImageChops


def newest(p):
    if os.path.isdir(p):
        fs = [f for pat in ('hr_*.bmp', 'shot_*.bmp', '*.bmp', '*.png') for f in glob.glob(os.path.join(p, pat))]
        if not fs:
            sys.exit('no images in %s' % p)
        return max(fs, key=os.path.getmtime)
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('wide'); ap.add_argument('ref')
    ap.add_argument('--rows', default=None)
    ap.add_argument('--out', default='cmpwide.png')
    ap.add_argument('--tol', type=int, default=8)
    ap.add_argument('--max', type=int, default=50)
    a = ap.parse_args()
    wf, rf = newest(a.wide), newest(a.ref)
    W = Image.open(wf).convert('RGB'); R = Image.open(rf).convert('RGB')
    n = max(1, round(W.height / R.height))
    if n > 1:
        W = W.resize((W.width // n, W.height // n), Image.NEAREST)
    if W.height != R.height:
        sys.exit('heights differ: wide %d, ref %d' % (W.height, R.height))
    y0, y1 = (int(v) for v in a.rows.split(',')) if a.rows else (0, R.height)
    e = (W.width - R.width) // 2
    wc = W.crop((e, y0, e + R.width, y1)); rc = R.crop((0, y0, R.width, y1))
    d = ImageChops.difference(wc, rc)
    px = sum(1 for p in (d.get_flattened_data() if hasattr(d, "get_flattened_data") else d.getdata()) if max(p) > a.tol)
    print('%s vs %s: %d wide columns, %dx scale, %d pixels differ' % (os.path.basename(wf), os.path.basename(rf), W.width, n, px))
    h = y1 - y0
    m = Image.new('RGB', (R.width * 2, h * 2 + 4))
    m.paste(wc, (0, 0)); m.paste(rc, (R.width, 0)); m.paste(d.point(lambda v: min(255, v * 4)), (0, h + 4))
    m.resize((m.width * 2, m.height * 2), Image.NEAREST).save(a.out)
    print('picture:', a.out)
    sys.exit(0 if px <= a.max else 1)


if __name__ == '__main__':
    main()
