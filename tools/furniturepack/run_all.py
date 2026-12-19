"""Run the whole pipeline: build assets -> presets -> validation -> budget -> docs.

    FURNITURE_CITYGEN=/path/to/tools/citygen python tools/furniturepack/run_all.py
(citygen is found automatically when this folder sits next to tools/citygen.)
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
STEPS = ["build_all.py", "presets.py", "validate_pack.py", "budget.py", "make_docs.py"]

if __name__ == "__main__":
    for s in STEPS:
        print(f"=== {s}")
        r = subprocess.run([sys.executable, os.path.join(HERE, s)], cwd=HERE)
        if r.returncode != 0:
            sys.exit(r.returncode)
