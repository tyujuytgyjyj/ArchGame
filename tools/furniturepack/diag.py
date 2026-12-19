import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import registry as RG, analysis as AN
import assets_home, assets_kb
for m in ("assets_office", "assets_shop", "assets_ind", "assets_ctrl", "assets_generic"):
    try: __import__(m)
    except ModuleNotFoundError as e:
        if e.name != m: raise
def run(lo=0.5, hi=2.0, only=None):
    bad = 0
    for aid in RG.ORDER:
        if only and aid not in only: continue
        b = RG.build(RG.ASSETS[aid], 0)
        sz = sorted(AN.component_sizes(b.a))
        m = AN.mass_kg(b.a, 'ext'); r = b.params.get('_mass', b.spec.mass)
        flag = '' if lo <= m / r <= hi else ' <<MASS'
        if len(sz) > 1 or flag:
            bad += 1
            mc = AN.material_counts(b.a)
            print(f"{b.name:26s} comps={len(sz)} {sz[:5]} mass={m:6.1f} real={r}{flag} {mc if flag else ''}")
    print("flagged", bad, "of", len(RG.ORDER))
if __name__ == "__main__":
    run()
