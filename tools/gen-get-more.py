#!/usr/bin/env python3
"""Make norms' GET MORE list (src/plugins/norns/getmore/get-more.tsv) from tools/norms-extra-scripts.txt.

norms downloads these scripts on the MPC from their authors' GitHub repositories (codeload tarballs at the pinned
commits) with BusyBox wget, which does not check TLS certificates. So every archive is pinned here by the SHA-256 of
its uncompressed tar stream, and the device refuses anything that does not match before unpacking it. Full-mode
scripts also list their git submodules (recursively), each pinned the same way. Archives are checked for unsafe
members (absolute paths, '..', links pointing outside, device files) when the list is made.

  tools/gen-get-more.py            regenerate (fetches every archive once; cache in .cache/getmore)

Output lines (tab-separated):
  get   <name> <mode lua|full> <path in the folder, . = root> <owner/repo> <commit> <sha256 of the tar> <bytes gz>
  drop  <name> <path or *.ext>       removed after unpacking
  needs <name> <other name>          fetched first
"""
import gzip, hashlib, io, json, os, re, ssl, subprocess, sys, tarfile, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIST = os.path.join(ROOT, "tools", "norms-extra-scripts.txt")
OUT = os.path.join(ROOT, "src", "plugins", "norns", "getmore", "get-more.tsv")
CACHE = os.path.join(ROOT, ".cache", "getmore")
NEEDS_NB = ["hs010", "thorns", "mosaic", "tetra", "dreamsequence"]
EXTRA_DROPS = {"softcut-studies": ["*.png"]}

try:
    import certifi
    CTX = ssl.create_default_context(cafile=certifi.where())
except ImportError:
    CTX = ssl.create_default_context()


def git(*args, cwd=None):
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout


def repo_of(url):
    m = re.match(r"^(?:https://github\.com/|git@github\.com:)([^/]+)/([^/]+?)(?:\.git)?/?$", url.strip())
    if not m:
        sys.exit("not a GitHub repository: %s" % url)
    return "%s/%s" % (m.group(1), m.group(2))


def gitdir(repo, commit):
    d = os.path.join(CACHE, "git", repo.replace("/", "__"))
    if not os.path.isdir(os.path.join(d, ".git")):
        os.makedirs(d, exist_ok=True)
        git("init", "-q", cwd=d)
        git("remote", "add", "origin", "https://github.com/%s.git" % repo, cwd=d)
    try:
        git("cat-file", "-e", commit + "^{commit}", cwd=d)
    except subprocess.CalledProcessError:
        git("fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", commit, cwd=d)
    return d


def submodules(repo, commit, prefix):
    """[(path, repo, commit)] for every submodule of repo@commit, recursively, paths relative to the script folder"""
    d = gitdir(repo, commit)
    links = [l.split(None, 3) for l in git("ls-tree", "-r", commit, cwd=d).splitlines() if l.startswith("160000 ")]
    if not links:
        return []
    cfg = git("show", "%s:.gitmodules" % commit, cwd=d)
    urls, paths = {}, {}
    for line in subprocess.run(["git", "config", "-f", "-", "--get-regexp", r"^submodule\..*\.(path|url)$"], input=cfg,
                               capture_output=True, text=True, check=True).stdout.splitlines():
        key, val = line.split(" ", 1)
        name, kind = key[len("submodule."):].rsplit(".", 1)
        (paths if kind == "path" else urls)[name] = val
    by_path = {paths[n]: urls[n] for n in paths if n in urls}
    out = []
    for _, _, sha, path in links:
        url = by_path[path]
        if url.startswith("../") or url.startswith("./"):
            url = "https://github.com/" + os.path.normpath(os.path.join(repo, url)).replace(os.sep, "/")
        sub = repo_of(url)
        full = path if prefix == "." else prefix + "/" + path
        out.append((full, sub, sha))
        out += submodules(sub, sha, full)
    return out


def archive(repo, commit):
    """(sha256 of the tar stream, gz size); checks the members are safe to unpack"""
    f = os.path.join(CACHE, "tgz", "%s@%s.tar.gz" % (repo.replace("/", "__"), commit))
    if not os.path.exists(f):
        os.makedirs(os.path.dirname(f), exist_ok=True)
        url = "https://codeload.github.com/%s/tar.gz/%s" % (repo, commit)
        req = urllib.request.Request(url, headers={"User-Agent": "norms-getmore-generator"})
        data = urllib.request.urlopen(req, context=CTX, timeout=120).read()
        open(f + ".part", "wb").write(data)
        os.rename(f + ".part", f)
    raw = open(f, "rb").read()
    tar = gzip.decompress(raw)
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        for m in t.getmembers():
            n = m.name
            if n.startswith("/") or ".." in n.split("/"):
                sys.exit("%s@%s: unsafe member %s" % (repo, commit, n))
            if not (m.isfile() or m.isdir() or m.issym() or m.type == tarfile.XGLTYPE or m.type == tarfile.XHDTYPE):
                sys.exit("%s@%s: member %s of type %r" % (repo, commit, n, m.type))
            if m.issym():
                target = os.path.normpath(os.path.join(os.path.dirname(n), m.linkname))
                if m.linkname.startswith("/") or target.startswith(".."):
                    sys.exit("%s@%s: link %s -> %s leaves the archive" % (repo, commit, n, m.linkname))
    return hashlib.sha256(tar).hexdigest(), len(raw)


def main():
    entries, drops = [], []
    for line in open(LIST):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        if line.startswith("drop "):
            path = line.split(" ", 1)[1]
            drops.append((path.split("/", 1)[0], path.split("/", 1)[1]))
            continue
        name, url, commit, mode = line.split("\t")
        entries.append((name, repo_of(url), commit, mode))
    out = ["# norms GET MORE: made by tools/gen-get-more.py from tools/norms-extra-scripts.txt; do not edit by hand"]
    total = 0
    for name, repo, commit, mode in entries:
        parts = [(".", repo, commit)] + (submodules(repo, commit, ".") if mode == "full" else [])
        for path, r, c in parts:
            sha, size = archive(r, c)
            total += size
            out.append("\t".join(["get", name, mode, path, r, c, sha, str(size)]))
        print("%-22s %d archive(s)" % (name, len(parts)), file=sys.stderr)
    for name, path in drops:
        out.append("\t".join(["drop", name, path]))
    for name, pats in EXTRA_DROPS.items():
        for p in pats:
            out.append("\t".join(["drop", name, p]))
    names = {e[0] for e in entries}
    for n in NEEDS_NB:
        if n in names:
            out.append("\t".join(["needs", n, "nb"]))
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, "w").write("\n".join(out) + "\n")
    print("%s: %d scripts, %.1f MB to download in all" % (OUT, len(entries), total / 1e6), file=sys.stderr)


main()
