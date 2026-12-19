#!/usr/bin/env python3
"""Assemble and verify the two ArchGame editions, and build the source-changes-only archive.

  package_build.py release --repo . --exe-official build_win/archgame.exe --exe-dev build_win/archgame_dev.exe \
                           --out ArchGame_Final_Delivery [--world world] [--data data] [--zip]
  package_build.py verify  --official ArchGame_Final_Delivery/Official_Release [--exe-dev-expected ...]
  package_build.py changes --repo . --base-dir <unzipped original> --out ArchGame_Final_Delivery/Source_Changes_Only   (or --base <commit>)

`release` builds each package from an allow-list (never "copy everything, then delete"), then runs the same
checks `verify` runs, and refuses to finish if the official package contains development content:
  * no dev_maps/ directory, no path containing "destruction_lab"
  * no map.json anywhere in it with "dev_only": true
  * (Windows executables) the official executable must NOT contain the string "dev_maps" (the dev-content root
    that only archgame_dev passes), and the dev executable must contain it
Exit status is non-zero when any check fails.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, zipfile

DEV_MARKERS = ("destruction_lab", "dev_maps")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for blk in iter(lambda: f.read(1 << 20), b""):
            h.update(blk)
    return h.hexdigest()


def contains_bytes(path, needle):
    needle = needle.encode()
    tail = b""
    with open(path, "rb") as f:
        while True:
            blk = f.read(1 << 22)
            if not blk:
                return False
            if needle in tail + blk:
                return True
            tail = blk[-len(needle):]


def copy_tree(src, dst, skip_dirs=()):
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d not in skip_dirs]
        rel = os.path.relpath(root, src)
        os.makedirs(os.path.join(dst, rel), exist_ok=True)
        for fn in files:
            shutil.copy2(os.path.join(root, fn), os.path.join(dst, rel, fn))


def verify_official(pkg, exe_name=None):
    """Returns a list of problems (empty = clean)."""
    bad = []
    if os.path.exists(os.path.join(pkg, "dev_maps")):
        bad.append("dev_maps/ present")
    if os.path.exists(os.path.join(pkg, "scripts", "mechanism_controller.lua")):
        bad.append("the elevator's developer test sequences (scripts/mechanism_controller.lua) present")
    for root, dirs, files in os.walk(pkg):
        for n in dirs + files:
            p = os.path.join(root, n)
            if any(m in n.lower() for m in DEV_MARKERS):
                bad.append("development-named path: " + os.path.relpath(p, pkg))
        if "map.json" in files:
            try:
                with open(os.path.join(root, "map.json"), encoding="utf-8") as f:
                    if json.load(f).get("dev_only"):
                        bad.append("dev_only map: " + os.path.relpath(root, pkg))
            except Exception as e:  # a map we cannot read is not proven clean
                bad.append("unreadable map.json %s: %s" % (os.path.relpath(root, pkg), e))
    if exe_name:
        exe = os.path.join(pkg, exe_name)
        if os.path.exists(exe) and contains_bytes(exe, "dev_maps"):
            bad.append("official executable contains the dev content root string 'dev_maps'")
    return bad


RUN_OFFICIAL = """@echo off
rem ArchGame (official build). Needs Windows 10/11 and a Direct3D 11 GPU.
rem Put the runtime 'data' folder (textures, audio, aircraft ...) next to this file; see README_RUN.txt.
cd /d "%~dp0"
start "" "ArchGame.exe" %*
"""
RUN_DEV = """@echo off
rem ArchGame DEVELOPMENT build: includes the Destruction Laboratory and developer options.
cd /d "%~dp0"
start "" "ArchGame_Dev.exe" %*
"""
README_RUN = """ArchGame - {edition}

Run: {bat}   (Windows 10/11, Direct3D 11 GPU).  Logs: archgame.log   Settings: settings.ini

IMPORTANT - what this package is and is not
* The executable was cross-compiled on Linux and LINKED successfully; it has NOT been run by the people who
  built it (no Windows machine or GPU was available). Treat the first run as a test. This applies in particular to
  the new volumetric smoke renderer (a compute shader that has never executed on a GPU) and to the real frame times
  of the destruction rework: see docs\\KNOWN_ISSUES_AND_INCOMPLETE.md and docs\\PERFORMANCE_REPORT.md.
* The runtime asset packs (data\\) are not part of the source repository. Without them the game uses
  placeholder meshes and has no menu music. Copy your data\\ folder next to the executable.
* The Coastal City world is large; if world\\ is absent generate it (tools\\citygen\\citygen.py) or pass its folder
  on the command line.

See docs\\ for architecture, controls and troubleshooting. Licenses: LICENSES\\ and docs\\DEPENDENCIES_AND_LICENSES.md
"""


def build_package(repo, out, edition, exe_src, exe_name, bat_name, bat_text, with_dev_maps, world, data):
    pkg = os.path.join(out, edition)
    if os.path.exists(pkg):
        shutil.rmtree(pkg)
    os.makedirs(pkg)
    if exe_src and os.path.exists(exe_src):
        shutil.copy2(exe_src, os.path.join(pkg, exe_name))
    copy_tree(os.path.join(repo, "maps"), os.path.join(pkg, "maps"))
    if with_dev_maps:
        copy_tree(os.path.join(repo, "dev_maps"), os.path.join(pkg, "dev_maps"))
    # the gameplay scripts (also embedded in the executable; this copy is what a modder edits). The developer's failure-test
    # sequences of the elevator are development content: not in the official folder.
    if os.path.isdir(os.path.join(repo, "scripts")):
        os.makedirs(os.path.join(pkg, "scripts"))
        for fn in sorted(os.listdir(os.path.join(repo, "scripts"))):
            if not fn.endswith(".lua"):
                continue
            if not with_dev_maps and fn == "mechanism_controller.lua":
                continue
            shutil.copy2(os.path.join(repo, "scripts", fn), os.path.join(pkg, "scripts", fn))
    for extra in ("materials_extra.json",):
        if os.path.exists(os.path.join(repo, extra)):
            shutil.copy2(os.path.join(repo, extra), os.path.join(pkg, extra))
    if world and os.path.isdir(world):
        copy_tree(world, os.path.join(pkg, "world"))
    if data and os.path.isdir(data):
        copy_tree(data, os.path.join(pkg, "data"))
    docs = os.path.join(pkg, "docs")
    os.makedirs(docs)
    for d in ("DEPENDENCIES_AND_LICENSES.md", "TROUBLESHOOTING.md", "ASSETS.md", "BUILD.md", "TESTING.md", "DESTRUCTION_PHYSICS.md", "VOLUMETRIC_SMOKE.md",
              "REFERENCE_COMPARISON.md", "KNOWN_ISSUES_AND_INCOMPLETE.md", "PERFORMANCE_REPORT.md", "REVIEW_PHASE2.md",
              "SMOKE_AUDIT_PHASE3.md") + \
             (("ELEVATOR.md", "DESTRUCTION_LAB.md", "DOORS_INTERACTION_SCRIPTING.md", "TEST_REPORT_PHASE3.md", "REPORT_PHASE3.md", "REVIEW_PHASE3.md")
              if with_dev_maps else ()):
        src = os.path.join(repo, "docs", d)
        if os.path.exists(src):
            shutil.copy2(src, docs)
    lic = os.path.join(pkg, "LICENSES")
    os.makedirs(lic)
    for name, p in (("Jolt-MIT.txt", "third_party/JoltPhysics/LICENSE"), ("vox3D-MIT.txt", "src/destruction/vox3d/LICENSE"),
                    ("miniz.txt", "third_party/miniz/LICENSE"), ("Inter-OFL.txt", "third_party/fonts/Inter-OFL.txt"),
                    ("AnonymousPro-OFL.txt", "third_party/fonts/AnonymousPro-OFL.txt"), ("CREDITS.txt", "CREDITS.txt"),
                    ("JSBSim-LGPL-2.1.txt", "src/aero/core/COPYING"), ("Lua-5.1.5-MIT.txt", "third_party/lua51/COPYRIGHT")):
        if os.path.exists(os.path.join(repo, p)):
            shutil.copy2(os.path.join(repo, p), os.path.join(lic, name))
    with open(os.path.join(pkg, bat_name), "w", newline="\r\n") as f:
        f.write(bat_text)
    with open(os.path.join(pkg, "README_RUN.txt"), "w", newline="\r\n") as f:
        f.write(README_RUN.format(edition=edition.replace("_", " "), bat=bat_name))
    return pkg


def manifest(pkg):
    lines = []
    for root, _, files in sorted(os.walk(pkg)):
        for fn in sorted(files):
            p = os.path.join(root, fn)
            lines.append("%s  %s" % (sha256(p), os.path.relpath(p, pkg).replace(os.sep, "/")))   # `sha256sum -c` format
    with open(os.path.join(pkg, "MANIFEST.sha256.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")


def zip_dir(pkg, zpath):
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for root, _, files in os.walk(pkg):
            for fn in files:
                p = os.path.join(root, fn)
                z.write(p, os.path.join(os.path.basename(pkg), os.path.relpath(p, pkg)))


def cmd_release(a):
    repo = os.path.abspath(a.repo)
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    off = build_package(repo, out, "Official_Release", a.exe_official, "ArchGame.exe", "Run_ArchGame.bat", RUN_OFFICIAL, False, a.world, a.data)
    dev = build_package(repo, out, "Development_Build", a.exe_dev, "ArchGame_Dev.exe", "Run_ArchGame_Dev.bat", RUN_DEV, True, a.world, a.data)
    problems = verify_official(off, "ArchGame.exe")
    report = []
    report.append("official package: %s" % ("CLEAN" if not problems else "DEV CONTENT FOUND"))
    report.extend("  - " + p for p in problems)
    if os.path.exists(os.path.join(dev, "ArchGame_Dev.exe")):
        has = contains_bytes(os.path.join(dev, "ArchGame_Dev.exe"), "dev_maps")
        report.append("dev executable contains the dev content root string: %s" % has)
        if not has:
            problems.append("dev executable does not contain 'dev_maps' (is it really the dev build?)")
    lab = os.path.join(dev, "dev_maps", "destruction_lab", "map.json")
    report.append("development package contains the Destruction Lab: %s" % os.path.exists(lab))
    if not os.path.exists(lab):
        problems.append("development package lacks the lab")
    with open(os.path.join(out, "PACKAGE_VERIFICATION.txt"), "w") as f:
        f.write("\n".join(report) + "\n")
    print("\n".join(report))
    if problems:
        print("PACKAGING FAILED")
        return 1
    manifest(off)
    manifest(dev)
    if a.zip:
        zip_dir(off, os.path.join(out, "Official_Release.zip"))
        zip_dir(dev, os.path.join(out, "Development_Build.zip"))
    return 0


def cmd_verify(a):
    exe = "ArchGame.exe" if os.path.exists(os.path.join(a.official, "ArchGame.exe")) else None
    problems = verify_official(a.official, exe)
    print("CLEAN" if not problems else "\n".join(problems))
    return 1 if problems else 0


def git(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), check=True, capture_output=True).stdout


PURPOSE = [
    ("src/audio/", "audio scenes, buses, UI sound set"),
    ("src/ui/Ui.", "UI core: Inter typography, rounded surfaces, widgets, focus navigation"),
    ("src/ui/Menus.cpp", "main/pause/map/briefing/loading/options screens on the new components"),
    ("src/destruction/", "destruction: blast pressure propagation, transactional detach (no vanishing buildings), structural model"),
    ("src/fx/VolumeSmoke", "volumetric smoke solver (3D grid, solid voxels, mass books)"),
    ("src/fx/", "smoke / dust emitters"),
    ("src/render/", "volumetric smoke ray-march pass (compile-checked only, never run on a GPU)"),
    ("src/physics/", "deterministic contact ordering"),
    ("src/world/MapCatalog", "dev-only map registration and refusal"),
    ("src/game/", "audio scene wiring, dev content root, UI sounds, preview hooks"),
    ("src/core/Settings", "music / mute settings"),
    ("src/platform/Win32Main.cpp", "dev content root for the development executable"),
    ("tools/labtest/", "destruction / structural / smoke acceptance tests P0-P16, evidence scenes S-A..S-L, CPU preview renderer"),
    ("tools/devgatetest/", "official vs development gating test"),
    ("tools/audiotest/", "audio mixer tests"),
    ("tools/menuaudiotest/", "real-Game menu audio integration test"),
    ("tools/uipreview/", "UI dump + software rasterizer preview"),
    ("tools/mapgen/destruction_lab.py", "generator of the Destruction Laboratory"),
    ("tools/package/", "packaging and verification"),
    ("tools/worldcheck/", "flat-terrain rule relaxed for the lab"),
    ("dev_maps/", "the development-only Destruction Laboratory map"),
    ("docs/", "documentation"),
    ("README.md", "new entry-point README"),
    ("CMakeLists.txt", "new test targets"),
]


def purpose(path):
    for prefix, text in PURPOSE:
        if path.startswith(prefix):
            return text
    return ""


def materialize_against(base_dir, repo, tmp):
    """Temporary git repo whose first commit is the untouched original tree (`base_dir`, e.g. the unzipped upload) and
    whose second commit is the current HEAD of `repo`. The diff then applies to the original files exactly, whatever
    this project's own git history looks like. Returns (tmp repo path, base commit)."""
    work = os.path.join(tmp, "work")
    shutil.copytree(base_dir, work, ignore=shutil.ignore_patterns(".git"))
    env = ["-c", "user.name=packager", "-c", "user.email=packager@localhost", "-c", "core.autocrlf=false"]
    def g(*args):
        return subprocess.run(["git", "-C", work] + env + list(args), check=True, capture_output=True).stdout
    g("init", "-q")
    g("add", "-A", "-f")
    g("commit", "-q", "-m", "original")
    base = g("rev-parse", "HEAD").decode().strip()
    for name in os.listdir(work):
        if name != ".git":
            p = os.path.join(work, name)
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    arc = subprocess.run(["git", "-C", repo, "archive", "HEAD"], check=True, capture_output=True).stdout
    subprocess.run(["tar", "-x", "-C", work], input=arc, check=True)
    g("add", "-A", "-f")
    g("commit", "-q", "-m", "current")
    return work, base


def cmd_changes(a):
    repo = os.path.abspath(a.repo)
    out = os.path.abspath(a.out)
    if a.base_dir:
        import tempfile
        tmp = tempfile.mkdtemp(prefix="agchanges_")
        repo, a.base = materialize_against(os.path.abspath(a.base_dir), repo, tmp)
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    ns = git(repo, "diff", "--name-status", "-M", a.base, "HEAD").decode().splitlines()
    stat = {}
    for line in git(repo, "diff", "--numstat", "-M", a.base, "HEAD").decode().splitlines():
        p = line.split("\t")
        stat[p[-1]] = (p[0], p[1])
    rows = []
    for line in ns:
        parts = line.split("\t")
        st, path = parts[0][0], parts[-1]
        rows.append((st, path, parts[1] if st == "R" else ""))
        if st != "D":
            dst = os.path.join(out, "files", path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(git(repo, "show", "HEAD:" + path))
    with open(os.path.join(out, "ArchGame_Changes.patch"), "wb") as f:
        f.write(git(repo, "diff", "--binary", "-M", a.base, "HEAD"))
    names = {"A": "added", "M": "modified", "D": "deleted", "R": "renamed"}
    with open(os.path.join(out, "CHANGE_MANIFEST.md"), "w") as f:
        f.write("# Change manifest\n\nBase: the original upload (`%s`)  ->  current tree (`%s`)\n\n" % (a.base[:10], git(repo, "rev-parse", "--short", "HEAD").decode().strip()))
        f.write("`files/` holds the *new* version of every added / modified / renamed file at its exact relative path; "
                "deleted files are only listed. Apply on top of the base tree with `git apply ArchGame_Changes.patch`.\n\n")
        f.write("| Status | Path | +/- lines | Purpose |\n|---|---|---|---|\n")
        for st, path, old in sorted(rows, key=lambda r: r[1]):
            ad = stat.get(path, ("?", "?"))
            f.write("| %s | `%s`%s | +%s / -%s | %s |\n" % (names.get(st, st), path, (" (from `%s`)" % old) if old else "", ad[0], ad[1], purpose(path)))
        f.write("\n%d files changed.\n" % len(rows))
    print("%d changed files -> %s" % (len(rows), out))
    return 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("release")
    r.add_argument("--repo", default=".")
    r.add_argument("--exe-official")
    r.add_argument("--exe-dev")
    r.add_argument("--out", required=True)
    r.add_argument("--world")
    r.add_argument("--data")
    r.add_argument("--zip", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("--official", required=True)
    c = sub.add_parser("changes")
    c.add_argument("--repo", default=".")
    c.add_argument("--base", default="")
    c.add_argument("--base-dir", default="", help="untouched original tree (preferred: the diff then applies to the files as delivered)")
    c.add_argument("--out", required=True)
    a = ap.parse_args()
    return {"release": cmd_release, "verify": cmd_verify, "changes": cmd_changes}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
