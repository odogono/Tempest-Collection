"""One-command smoke test before packaging: every program starts, loads its game and draws something.

  python -I tools/smoke_test.py [--dist] [--dist-path PATH] [--only t2k,t3k,...] [--no-windows]

Checks (each runs with its own --userdata under logs/smoke/, never the owner's saves):
  t2k  headless boot -> level select -> play (the known script), the picture at field 2290 (remaster off:
       headless, the remaster's own drawing isn't in the picture - only the HUD would be)
  t3k  native: --check in a small window (boot -> play -> name entry), picture 900 in play
  t81  headless attract, rev 3 and Tempest Tubes (setting version)
  txk  headless boot to the title
  launcher  one frame (--shot)
  menus     each game's menu in a window with every section open (--menu=all --winshot), unless --no-windows
  --dist    Windows: play folder README checks; macOS: dist/TempestCollection.app checks (Info.plist, README,
            licences, codesign --verify --deep --strict, bundled txk --check-runtime). Pass --only "" to run only --dist.
A picture passes when enough of it is lit (per check: a game's play picture 10 %, so a HUD alone fails). Results: a table, and logs/smoke/sheet.png (every picture).
"""
import argparse
import os
import plistlib
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'logs', 'smoke')
B = os.path.join(ROOT, 'build')


def fwd(p):
    return p.replace('\\', '/')


def lit(path, min_lit=0.01):
    """Fraction of pixels brighter than near-black, or None when the picture is missing."""
    if not os.path.exists(path):
        return None
    try:
        from PIL import Image
        im = Image.open(path).convert('L')
        hist = im.histogram()
        return sum(hist[24:]) / max(1, sum(hist))
    except ImportError:
        pass
    except Exception:
        return None
    # Pure-Python fallback for uncompressed 24/32-bit BMPs (BI_RGB and BI_BITFIELDS) when Pillow is not installed.
    try:
        import struct
        with open(path, 'rb') as f:
            hdr = f.read(70)
            if len(hdr) < 54 or hdr[:2] != b'BM':
                return None
            off, _, w, h, _, bpp, comp = struct.unpack_from('<IIiiHHI', hdr, 10)
            if comp not in (0, 3) or bpp not in (24, 32) or w <= 0 or h == 0:
                return None
            if comp == 3 and (bpp != 32 or len(hdr) < 70):
                return None
            # Channel byte offsets inside each pixel (default BGR/BGRA for BI_RGB).
            bi, gi, ri = 0, 1, 2
            if comp == 3:
                rm, gm, bm = struct.unpack_from('<III', hdr, 54)
                shift = lambda m: (m & -m).bit_length() - 1 if m else 0
                ri, gi, bi = shift(rm) // 8, shift(gm) // 8, shift(bm) // 8
            h = abs(h)
            stride = ((w * (bpp // 8) + 3) // 4) * 4
            f.seek(off)
            raw = f.read(stride * h)
        if len(raw) < stride * h:
            return None
        step = bpp // 8
        lit_px = 0
        for y in range(h):
            row = raw[y * stride:y * stride + w * step]
            for i in range(0, w * step, step):
                # BT.601 luma: (29*B + 150*G + 77*R) >> 8
                if (row[i + bi] * 29 + row[i + gi] * 150 + row[i + ri] * 77) >= 24 * 256:
                    lit_px += 1
        return lit_px / max(1, w * h)
    except Exception:
        return None


def run(name, args, pictures, expect=(), timeout=900, min_lit=0.03):
    """Runs one program; returns (name, ok, note, pictures). min_lit: the share of its pictures that must be lit
    (play pictures and the launcher are 20 %+, menus 4-6 %, t81's thin vectors under 2 %, a HUD alone ~1 %)."""
    log = os.path.join(OUT, name + '.txt')
    for p in pictures:   # a picture left from an earlier run must never pass for this one
        if os.path.exists(p):
            os.remove(p)
    t0 = time.time()
    try:
        with open(log, 'w') as f:
            r = subprocess.run(args, stdout=f, stderr=subprocess.STDOUT, cwd=ROOT, timeout=timeout)
        code = r.returncode
    except subprocess.TimeoutExpired:
        return name, False, f'timed out after {timeout} s', pictures
    secs = time.time() - t0
    text = open(log, errors='replace').read()
    notes = []
    ok = code == 0
    if code != 0:
        notes.append(f'exit {code}')
    for e in expect:
        if e not in text:
            ok = False
            notes.append(f'no "{e}" in its output')
    for p in pictures:
        f = lit(p)
        if f is None:
            ok = False
            notes.append(f'no picture {os.path.basename(p)}')
        elif f < min_lit:
            ok = False
            notes.append(f'{os.path.basename(p)} nearly black ({f:.1%} lit, needs {min_lit:.0%})')
    if ok:
        notes.append(f'{secs:.0f} s')
    return name, ok, ', '.join(notes), pictures


def find_t2k_rom(root):
    """Discover a local Tempest 2000 Jaguar ROM (.jag/.j64/.rom) in root, game/, or roms/t2k/."""
    exact = os.path.join(root, 'Tempest 2000 (1994).jag')
    search_dirs = [root, os.path.join(root, 'game'), os.path.join(root, 'roms', 't2k')]
    if os.path.isfile(exact):
        return exact, search_dirs
    ext_rank = {'.jag': 0, '.j64': 1, '.rom': 2}
    for d in search_dirs:
        if not os.path.isdir(d):
            continue
        cands = []
        for fn in sorted(os.listdir(d)):
            low = fn.lower()
            if low.startswith('._'):  # skip macOS AppleDouble metadata files (matches src/main.cpp FindRom)
                continue
            if 'tempest' not in low:
                continue
            _, ext = os.path.splitext(low)
            if ext in ext_rank:
                full = os.path.join(d, fn)
                if os.path.isfile(full):
                    cands.append((ext_rank[ext], low, full))
        if cands:
            cands.sort()
            return cands[0][2], search_dirs
    return None, search_dirs


def check_dist_windows(dist_dir):
    """Validate the Windows packaged play folder (dist/TempestCollection)."""
    readme = os.path.join(dist_dir, 'README.txt')
    ok, notes = True, []
    try:
        t = open(readme, errors='replace').read()
        if 'game\\Tempest 3000.' not in t:
            ok = False
            notes.append('README does not name the T3K disc')
        if '$t3kDisc' in t:
            ok = False
            notes.append('README has an unexpanded $t3kDisc')
        if 'WINEDLLOVERRIDES' in t and '${@' not in t and 'Win7-8' in t:
            ok = False
            notes.append('README lost the T4K launch option\'s ${@...}')
    except OSError:
        ok, notes = False, ['no dist README']
    return [('dist README', ok, ', '.join(notes) or 'ok', [])]


def check_dist_macos(app_path):
    """Validate the macOS packaged .app bundle (dist/TempestCollection.app)."""
    checks = []
    contents = os.path.join(app_path, 'Contents')
    res_dir = os.path.join(contents, 'Resources')
    macos_dir = os.path.join(contents, 'MacOS')

    # 1. Info.plist + AppIcon.icns + main executable
    plist_path = os.path.join(contents, 'Info.plist')
    ok, notes = True, []
    if not os.path.isfile(plist_path):
        ok = False
        notes.append('missing Contents/Info.plist')
    else:
        try:
            r = subprocess.run(['plutil', '-lint', plist_path], capture_output=True, text=True, timeout=30)
            if r.returncode != 0:
                ok = False
                notes.append(f'plutil -lint failed: {(r.stderr or r.stdout).strip()}')
        except OSError as e:
            ok = False
            notes.append(f'plutil error: {e}')
        try:
            with open(plist_path, 'rb') as f:
                info = plistlib.load(f)
            if info.get('CFBundleExecutable') != 'TempestCollection':
                ok = False
                notes.append(f"CFBundleExecutable={info.get('CFBundleExecutable')!r} (expected 'TempestCollection')")
            if not info.get('CFBundleIdentifier'):
                ok = False
                notes.append('missing CFBundleIdentifier')
            if not info.get('CFBundleShortVersionString'):
                ok = False
                notes.append('missing CFBundleShortVersionString')
            if info.get('CFBundleIconFile') != 'AppIcon':
                ok = False
                notes.append(f"CFBundleIconFile={info.get('CFBundleIconFile')!r} (expected 'AppIcon')")
            if not info.get('LSMinimumSystemVersion'):
                ok = False
                notes.append('missing LSMinimumSystemVersion')
        except Exception as e:
            ok = False
            notes.append(f'plist parse error: {e}')
        main_exe = os.path.join(macos_dir, 'TempestCollection')
        if not os.path.isfile(main_exe) or not os.access(main_exe, os.X_OK):
            ok = False
            notes.append('missing executable Contents/MacOS/TempestCollection')
        icon_icns = os.path.join(res_dir, 'AppIcon.icns')
        if not os.path.isfile(icon_icns) or os.path.getsize(icon_icns) == 0:
            ok = False
            notes.append('missing Contents/Resources/AppIcon.icns')
    checks.append(('dist Info.plist', ok, ', '.join(notes) or 'ok', []))

    # 2. README.txt
    readme_path = os.path.join(res_dir, 'README.txt')
    ok, notes = True, []
    try:
        text = open(readme_path, encoding='utf-8', errors='replace').read()
        if not text.strip():
            ok = False
            notes.append('README.txt is empty')
        else:
            if 'Application Support/TempestCollection' not in text:
                ok = False
                notes.append('README missing Application Support/TempestCollection')
            if 'NO GAMES OR FIRMWARE' not in text:
                ok = False
                notes.append('README missing NO GAMES OR FIRMWARE notice')
    except OSError:
        ok, notes = False, ['missing Contents/Resources/README.txt']
    checks.append(('dist README', ok, ', '.join(notes) or 'ok', []))

    # 3. licences/ (derived from components actually present in the bundle)
    lic_dir = os.path.join(res_dir, 'licences')
    fw_dir = os.path.join(contents, 'Frameworks')
    expected_licences = [
        'SOURCE.txt',
        'SDL 3 - LICENSE.txt',
        'Virtual Jaguar (libretro) - LICENSE.txt',
        'Tempest 3000 native attribution.txt',
    ]
    if os.path.isfile(os.path.join(fw_dir, 'libsndfile.1.dylib')):
        expected_licences.extend([
            'libsndfile - COPYING.txt',
            'Xiph codecs (libogg, libvorbis, FLAC, Opus) - LICENSE.txt',
        ])
    if os.path.isfile(os.path.join(fw_dir, 'tempest_libretro.dylib')):
        expected_licences.extend([
            'MAME (libretro) - COPYING.txt',
            os.path.join('mame-legal', 'GPL-2.0'),
        ])
    if os.path.isfile(os.path.join(fw_dir, 'vita3k_libretro.dylib')):
        expected_licences.append('Vita3K (libretro) - COPYING.txt')
    if os.path.isfile(os.path.join(fw_dir, 'libMoltenVK.dylib')):
        expected_licences.append('MoltenVK - LICENSE.txt')
    if not os.path.isdir(lic_dir):
        checks.append(('dist licences', False, 'missing Contents/Resources/licences/', []))
    else:
        missing = []
        for rel in expected_licences:
            p = os.path.join(lic_dir, rel)
            if not os.path.isfile(p) or os.path.getsize(p) == 0:
                missing.append(rel.replace('\\', '/'))
        if missing:
            checks.append(('dist licences', False, 'missing: ' + ', '.join(missing), []))
        else:
            checks.append(('dist licences', True, f'{len(expected_licences)} files ok', []))

    # 4. codesign --verify --deep --strict
    if not os.path.isdir(app_path):
        checks.append(('dist codesign', False, f'missing bundle {app_path}', []))
    else:
        try:
            r = subprocess.run(['codesign', '--verify', '--deep', '--strict', app_path],
                               capture_output=True, text=True, timeout=60)
            if r.returncode == 0:
                checks.append(('dist codesign', True, 'ok', []))
            else:
                detail = (r.stderr or r.stdout).strip().splitlines()
                checks.append(('dist codesign', False, detail[-1] if detail else f'exit {r.returncode}', []))
        except (OSError, subprocess.TimeoutExpired) as e:
            checks.append(('dist codesign', False, str(e), []))

    # 5. Bundled txk --check-runtime from cwd=/ (proves dylibs load from inside the .app)
    txk_bin = os.path.join(macos_dir, 'txk')
    has_vita3k = os.path.isfile(os.path.join(fw_dir, 'vita3k_libretro.dylib'))
    if not os.path.isfile(txk_bin) and not has_vita3k:
        checks.append(('dist txk runtime', True, 'skipped (txk not bundled)', []))
    elif not os.path.isfile(txk_bin) or not os.access(txk_bin, os.X_OK):
        checks.append(('dist txk runtime', False, 'missing Contents/MacOS/txk', []))
    else:
        try:
            r = subprocess.run([txk_bin, '--check-runtime'], cwd='/', capture_output=True, text=True, timeout=60)
            if r.returncode == 0:
                checks.append(('dist txk runtime', True, 'ok', []))
            else:
                detail = (r.stderr or r.stdout).strip().splitlines()
                checks.append(('dist txk runtime', False, detail[-1] if detail else f'exit {r.returncode}', []))
        except (OSError, subprocess.TimeoutExpired) as e:
            checks.append(('dist txk runtime', False, str(e), []))

    return checks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dist', action='store_true',
                    help='also check packaged output (dist/TempestCollection.app on macOS, dist/TempestCollection on Windows)')
    ap.add_argument('--dist-path', default='',
                    help='override path checked by --dist (default: dist/TempestCollection.app on macOS, dist/TempestCollection on Windows)')
    ap.add_argument('--only', default=None,
                    help='comma list of t2k, t3k, t81, txk, launcher, menus (pass "" with --dist to run only --dist)')
    ap.add_argument('--no-windows', action='store_true', help='skip the window tests (menus)')
    a = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    if a.only is None:
        want = {'t2k', 't3k', 't81', 'txk', 'launcher', 'menus'}
    else:
        want = {x.strip() for x in a.only.split(',') if x.strip()}
    if a.no_windows:
        want.discard('menus')
    if not want and not a.dist:
        ap.error('--only "" selects no checks unless --dist is also passed')
    o = lambda n: fwd(os.path.join(OUT, n))
    ud = lambda n: '--userdata=' + o('ud_' + n)
    exe = lambda name: os.path.join(B, name + ('.exe' if os.name == 'nt' else ''))
    jag, jag_dirs = find_t2k_rom(ROOT)
    jag_missing_msg = 'no T2K ROM (*.jag/*.j64/*.rom) found in ' + ', '.join(os.path.relpath(d, ROOT) for d in jag_dirs)

    headless = []
    results = []
    if 't2k' in want:
        if jag is None:
            r = ('t2k play', False, jag_missing_msg, [])
            results.append(r)
            print(f'FAIL  {r[0]:16s} {r[2]}', flush=True)
        else:
            headless.append(('t2k play', [exe('t2k'), jag, '--headless', '--frames=2300', ud('t2k'),
                             '--set=remaster=0', '--press=400:b', '--press=600:b', '--press=800:b', '--press=1000:b', '--press=1500:b',
                             '--shot=2290:' + o('t2k_play.bmp')], [o('t2k_play.bmp')], ['loaded'], 900, 0.10))
    if 't3k' in want:
        # native T3K (2026-11-25): no headless mode; --check plays a scripted game in a small window (boot -> level
        # select -> play). Since Frogacuda's stable checkpoint (2026-11-26, 120 Hz scene timing) it plays on until
        # --fine-check-limit gameplay updates (~3,860 pictures at the 60 Hz default and gameplay 22, 2026-11-27);
        # picture 3700 is in play on level 1.
        headless.append(('t3k play', [exe('t3k'), '--check', '--fine-check-limit=600',
                         '--winsize=960x720', ud('t3k'), '--winshot=3700:' + o('t3k_play.bmp')], [o('t3k_play.bmp')],
                         ['Native selected level', 'Native bounded soak'], 300, 0.08))
        # (8 %: T3K's play picture is mostly black space - a normal level-1 picture read 9.8 % against 10 %)
    if 't81' in want:
        for v in ('tempest', 'temptube'):
            headless.append((f't81 {v}', [exe('t81'), '--headless', '--frames=610', ud('t81_' + v),
                             '--set=version=' + v, '--shot=600:' + o(f't81_{v}.bmp')], [o(f't81_{v}.bmp')],
                             [f'version {v};'], 900, 0.01))
    if 'txk' in want:
        headless.append(('txk title', [exe('txk'), '--headless', '--frames=1900', ud('txk'),
                         '--shot=1890:' + o('txk_title.bmp')], [o('txk_title.bmp')], []))
    if 'launcher' in want:
        headless.append(('launcher', [exe('tempest'), ud('launcher'), '--winsize=960x540', '--shot=' + o('launcher.bmp')],
                         [o('launcher.bmp')], [], 300, 0.10))

    with ThreadPoolExecutor(max_workers=3) as ex:
        for r in ex.map(lambda t: run(*t), headless):
            results.append(r)
            print(f'{"PASS" if r[1] else "FAIL"}  {r[0]:16s} {r[2]}', flush=True)

    if 'menus' in want:   # windows, one at a time (each takes the screen for a moment)
        menus = [('t2k menu', [exe('t2k'), jag] if jag else None), ('t3k menu', [exe('t3k')]),
                 ('t81 menu', [exe('t81')]), ('txk menu', [exe('txk')])]
        for name, cmd in menus:
            if cmd is None:
                r = (name, False, jag_missing_msg, [])
                results.append(r)
                print(f'FAIL  {r[0]:16s} {r[2]}', flush=True)
                continue
            g = name.split()[0]
            pic = o(f'{g}_menu.bmp')
            size = ['--winsize=1280x800']
            r = run(name, cmd + size + [ud(g + '_menu'), '--menu=all', '--winshot=40:' + pic], [pic], [], timeout=300)
            results.append(r)
            print(f'{"PASS" if r[1] else "FAIL"}  {r[0]:16s} {r[2]}', flush=True)

    if a.dist:
        if sys.platform == 'darwin':
            dist_target = a.dist_path or os.path.join(ROOT, 'dist', 'TempestCollection.app')
            dist_results = check_dist_macos(dist_target)
        else:
            dist_target = a.dist_path or os.path.join(ROOT, 'dist', 'TempestCollection')
            dist_results = check_dist_windows(dist_target)
        for r in dist_results:
            results.append(r)
            print(f'{"PASS" if r[1] else "FAIL"}  {r[0]:16s} {r[2]}', flush=True)

    # every picture on one sheet
    try:
        from PIL import Image
        pics = [p for r in results for p in r[3] if os.path.exists(p)]
        if pics:
            w, h = 320, 240
            sheet = Image.new('RGB', (w * 4, h * ((len(pics) + 3) // 4)))
            for i, p in enumerate(pics):
                im = Image.open(p).convert('RGB')
                im.thumbnail((w, h))
                sheet.paste(im, ((i % 4) * w, (i // 4) * h))
            sheet.save(os.path.join(OUT, 'sheet.png'))
            print('pictures:', os.path.join(OUT, 'sheet.png'))
    except Exception as e:
        print('no sheet:', e)

    failed = [r[0] for r in results if not r[1]]
    print(f'{len(results) - len(failed)} of {len(results)} passed' + (': FAILED ' + ', '.join(failed) if failed else ''))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
