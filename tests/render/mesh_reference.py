"""Generate the pre-optimization software mesh oracle in the test build directory."""
from pathlib import Path
import subprocess
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: mesh_reference.py TEST_BUILD")

source = subprocess.check_output(
    ["git", "show", "aed7de4b9532a36bd95a489a9742f1e1e1333924:cpp/core/render/TVPCompositor.cpp"], text=True)
backend = source.split("class TVPSoftwareRenderBackend :", 1)[1]
blend = backend[backend.index("    static ColorRGBA BlendPixels"):backend.index("    static uint8_t Sat8")]
mesh = backend[backend.index("    void DrawMesh("):backend.index("    void LayerSetBlend(")]
oracle = (blend + mesh).replace("BlendPixels(", "ReferenceBlend(")
oracle = oracle.replace("DrawMesh(", "ReferenceMesh(").replace(" override", "")
Path(sys.argv[1], "mesh_reference.inc").write_text(oracle, encoding="utf-8")
