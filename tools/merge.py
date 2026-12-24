"""Merges a private work copy back into the main folder (three-way, by file).
usage: python tools/merge.py <base folder> <work folder> [--dry]
base is the copy of main taken when the work started. Run one merge at a time."""
import os, shutil, subprocess, sys
MAIN = r"C:\Users\Gener\ClaudeProjects\driftline"
SKIP_DIRS = {"build", "build-linux", "dist", "scratch", "__pycache__", ".git"}
SKIP_FILES = {"HANDOFF.md", "READY.txt", "MERGED.txt"}
base, work = sys.argv[1], sys.argv[2]
dry = "--dry" in sys.argv
def read(p):
    if not os.path.isfile(p): return None
    with open(p, "rb") as f: return f.read().replace(b"\r\n", b"\n")
def files(root):
    for d, subs, names in os.walk(root):
        subs[:] = [s for s in subs if s not in SKIP_DIRS]
        for n in names:
            if n not in SKIP_FILES: yield os.path.relpath(os.path.join(d, n), root)
conflicts = 0
for rel in sorted(set(files(work)) | set(files(base))):
    b, w, m = (read(os.path.join(r, rel)) for r in (base, work, MAIN))
    if w == b or w == m: continue
    target = os.path.join(MAIN, rel)
    if m == b:
        print(("DELETE " if w is None else "COPY   ") + rel)
        if dry: continue
        if w is None: os.remove(target)
        else:
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copy(os.path.join(work, rel), target)
            os.utime(target)
    elif w is None or m is None or b is None:
        print("CONFLICT (added/removed on both sides, main left alone) " + rel); conflicts += 1
    else:
        tmp = [target + s for s in (".mine", ".base", ".theirs")]
        for p, data in zip(tmp, (m, b, w)):
            with open(p, "wb") as f: f.write(data)
        r = subprocess.run(["git", "merge-file", "-p", "-L", "main", "-L", "base", "-L", "work", *tmp], capture_output=True)
        for p in tmp: os.remove(p)
        if r.returncode < 0 or r.returncode > 127:
            print("CONFLICT (cannot merge, main left alone) " + rel); conflicts += 1; continue
        print(("CONFLICT markers in " if r.returncode else "MERGED ") + rel)
        conflicts += bool(r.returncode)
        if not dry:
            with open(target, "wb") as f: f.write(r.stdout)
print(f"done, {conflicts} conflict(s)")
