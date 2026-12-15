"""Before/after page for the fills that make room in a busy groove (fills_machine.ROOMY).
python fills_busy.py <local/descartes dir> -> report-fills-busy/index.html
"""
import base64
import os
import subprocess
import sys

import fills_machine as fm
import render

OUT = sys.argv[1] + '/report-fills-busy'; os.makedirs(OUT, exist_ok=True)
rule = {n: f for _, n, f, _ in fm.RULES + fm.DENSER}
DENS, RATIO = 190, 190
rows = []
for name, (x, y) in fm.spots().items():
    for fill in fm.ROOMY:
        for kind, f in (('Before', rule[fill]), ('After', fm.ROOMY[fill])):
            g = fm.groove(x, y, 4, RATIO, (DENS,) * 3); f(g, 2, 8); rows.append((name, fill, kind, g, fm.synth(g)))
peak = max(abs(r[4]).max() for r in rows); h = []; last = None
for i, (name, fill, kind, g, a) in enumerate(rows):
    if name != last: h.append(('</div>' if last else '') + f'<h2>{name} groove, busy</h2><div class="g">'); last = name
    fn = f'{OUT}/{i:02d}'; render.write_wav(fn + '.wav', a / peak * .89)
    subprocess.run(['afconvert', '-f', 'm4af', '-d', 'aac', '-b', '96000', fn + '.wav', fn + '.m4a'], check=True)
    b = base64.b64encode(open(fn + '.m4a', 'rb').read()).decode()
    h.append(f'<figure><figcaption>{fill}: {kind.lower()}</figcaption>{fm.svg(g, [(2 * fm.BAR + 48, 3 * fm.BAR)])}<audio controls preload="none" src="data:audio/mp4;base64,{b}"></audio></figure>')
open(OUT + '/index.html', 'w').write('''<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Descartes fills in busy patterns</title>
<style>*{box-sizing:border-box}body{background:#2e2e2e;color:#e8e8e8;font:16px/1.45 -apple-system,sans-serif;margin:24px auto;max-width:1150px;padding:0 16px}h1{font-size:26px}h2{font-size:19px;margin:32px 0 10px}p{color:#c4c4c4;max-width:70ch}.g{display:grid;grid-template-columns:1fr 1fr;gap:14px}figure{margin:0;background:#3d3d3d;border-radius:6px;padding:10px;min-width:0}figcaption{font-weight:600;margin-bottom:6px}svg{width:100%;display:block}audio{width:100%;height:40px;margin-top:8px}@media(max-width:700px){.g{grid-template-columns:1fr}}</style></head><body>
<h1>Fills in busy patterns</h1><p>Densities and RATIO at about three quarters, 126 BPM. Two bars of groove, a bar ending in a two-beat fill (shaded), then a bar of groove. Before is on the left, after on the right.</p>''' + ''.join(h) + '</div></body></html>')
print(len(rows), 'examples')
