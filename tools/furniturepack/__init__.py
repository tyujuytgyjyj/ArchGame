"""Furniture pack. Importable from anywhere: `import furniturepack` puts this folder on sys.path
so the flat modules (registry, palette, canvas, ...) resolve."""
import os
import sys

_here = os.path.dirname(os.path.abspath(__file__))
if _here not in sys.path:
    sys.path.insert(0, _here)
