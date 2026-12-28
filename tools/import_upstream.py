#!/usr/bin/env python3
"""Import Area 51 source from the upstream ProjectDreamland repo, source only.

    python -I tools/import_upstream.py <upstream clone> <ref> <dest>

Copies files from <ref> whose type is on the allowlist below and skips the
bundled proprietary SDKs. Prebuilt binaries, console SDKs, debug images and
raw art are left out: this repo must contain only the game's own source text
and our Vita work. Game data comes from the user's own disc at build time.
Prints what was kept and skipped, by category, and writes UPSTREAM.md.
"""
import collections
import io
import os
import subprocess
import sys
import tarfile

# Third-party SDKs shipped in upstream that we must not redistribute (and that
# the Vita build does not use): console SDKs, DirectX, Miles, Bink, CodeJock,
# SN Systems tools, NVIDIA libraries.
EXCLUDED_DIRS = tuple("xCore/3rdParty/%s/" % d for d in (
    "PS2", "Xbox", "DirectX9", "Miles6", "CodeJock", "Sulpha",
    "BinkXbox", "BinkSDK", "Nvidia", "DXTLibrary"))
EXCLUDED_DIRS += ("Support/NetworkMgr/Voice/Logitech/",)

ALLOWED_EXT = {
    # code
    "c", "cpp", "h", "hpp", "inl", "s", "asm", "lua",
    # shaders / microcode (reference for the Vita renderer)
    "vsh", "psh", "vu", "fxd",
    # build files (reference; the Vita build gets its own CMake)
    "sln", "vcproj", "vcxproj", "filters", "dsp", "dsw", "ld", "lk",
    "mak", "am", "in", "def", "rc", "rc2",
    # text
    "txt", "md", "cfg", "ini", "bat", "sh", "pl", "ms", "nas",
    "gitignore", "gitattributes",
}
ALLOWED_BARE = {"README", "COPYING", "COPYRIGHT", "LICENCE", "LICENSE", "AUTHORS",
                "ChangeLog", "Makefile", "NEWS", "HISTORY", "INSTALL", "TODO"}


def keep(path):
    if path.startswith(EXCLUDED_DIRS):
        return False, "proprietary SDK dir"
    base = path.rsplit("/", 1)[-1]
    if "." not in base:
        return (base in ALLOWED_BARE), "bare file"
    ext = base.rsplit(".", 1)[-1].lower()
    return (ext in ALLOWED_EXT), "." + ext


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    upstream, ref, dest = sys.argv[1:]
    commit = subprocess.check_output(["git", "-C", upstream, "rev-parse", ref], text=True).strip()
    tar_bytes = subprocess.check_output(["git", "-C", upstream, "archive", "--format=tar", commit])
    kept = collections.Counter()
    skipped = collections.Counter()
    kept_bytes = skipped_bytes = 0
    with tarfile.open(fileobj=io.BytesIO(tar_bytes)) as tf:
        for m in tf.getmembers():
            if not m.isfile():
                continue
            ok, why = keep(m.name)
            if not ok:
                skipped[why] += 1
                skipped_bytes += m.size
                continue
            out = os.path.join(dest, *m.name.split("/"))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "wb") as f:
                f.write(tf.extractfile(m).read())
            kept[why] += 1
            kept_bytes += m.size
    with open(os.path.join(dest, "UPSTREAM.md"), "w", newline="\n") as f:
        f.write("# Upstream\n\n"
                "Imported from https://github.com/ProjectDreamland/area51, ref `%s`, "
                "commit `%s`, with `tools/import_upstream.py`.\n\n"
                "Source and text files only. Upstream's bundled SDKs, prebuilt binaries, "
                "debug images and raw art are deliberately not included.\n" % (ref, commit))
    print("upstream %s @ %s" % (ref, commit[:10]))
    print("kept    %5d files, %7.1f MiB" % (sum(kept.values()), kept_bytes / 1048576))
    print("skipped %5d files, %7.1f MiB" % (sum(skipped.values()), skipped_bytes / 1048576))
    print("skipped by reason:", ", ".join("%s=%d" % kv for kv in skipped.most_common(20)))


if __name__ == "__main__":
    main()
