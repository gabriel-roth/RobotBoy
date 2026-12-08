"""Bake Cuckoo's upward CUCKOO title (title font, size 9.26, tracking 2.33) as title-up.svg. Each glyph's viewBox is centred on the
logo's measured ink, so `at:` places the ink centre exactly (centred on the module)."""
import os, re, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
PG = os.path.expanduser("~/Dev/vcv-panel-gen")

def title_path(size, tracking):
    d = tempfile.mkdtemp(dir=os.environ.get("TMPDIR"))
    spec = os.path.join(d, "t.yaml")
    with open(spec, "w") as f:
        f.write(f"slug: T\nname: CUCKOO\nhp: 20\ntheme: {{title_color: '#e8e8e8'}}\n"
                f"title: {{size: {size}, tracking: {tracking}}}\nelements:\n  - {{text: X, x: 50, y: 60}}\n")
    out = os.path.join(d, "t.svg")
    subprocess.run([sys.executable, os.path.join(PG, "panelgen.py"), spec, "--out", out],
                   check=True, capture_output=True)
    return re.search(r'<path fill="#e8e8e8" d="([^"]+)"', open(out).read()).group(1)

def ink_box(d):
    """Bounding box of a path using only absolute M/L/H/V/Z (what panelgen emits)."""
    xs, ys, cmd, x, y = [], [], None, 0.0, 0.0
    toks = re.findall(r"[MLHVZ]|-?\d*\.?\d+(?:e-?\d+)?", d)
    i = 0
    while i < len(toks):
        t = toks[i]
        if t in "MLHVZ":
            cmd = t; i += 1
            if t == "Z": continue
            continue
        if cmd in "ML":
            x, y = float(toks[i]), float(toks[i + 1]); i += 2
            if cmd == "M": cmd = "L"
        elif cmd == "H":
            x = float(t); i += 1
        elif cmd == "V":
            y = float(t); i += 1
        else:
            raise ValueError(f"unexpected token {t}")
        xs.append(x); ys.append(y)
    return min(xs), min(ys), max(xs), max(ys)

def write(name, size, tracking):
    d = title_path(size, tracking)
    x0, y0, x1, y1 = ink_box(d)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    print(f"{name}: ink {x1-x0:.2f} long x {y1-y0:.2f} high")
    with open(os.path.join(HERE, name), "w") as f:
        f.write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{cx-30} {cy-30} 60 60">'
                f'<g transform="rotate(-90 {cx} {cy})"><path fill="#e8e8e8" d="{d}"/></g></svg>\n')

write("title-up.svg", 9.26, 2.33)
