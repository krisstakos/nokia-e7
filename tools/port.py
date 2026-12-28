#!/usr/bin/env python3
"""Fetch the projects we build on, and put our Nokia E7 changes on top.

    tools/port.py list                what each recipe uses, and whether it is ready
    tools/port.py fetch quake2        check out its submodules and apply our changes
    tools/port.py fetch quake2 -f     the same, throwing away edits made in the checkout
    tools/port.py save quake2         write your edits in the checkout back into the recipe

Other people's code is never stored in this repository. It is a git submodule, pinned to the commit we
worked from, in sources/ (whole programs) or third_party/ (libraries). A recipe is a folder with a port.toml
that holds only what we changed:

    files/       files we added, laid out as in the checkout
    *.patch      our edits to upstream files, where the licence lets us pass on parts of them
    *.delta      our edits where it does not (see LICENSING.md): line numbers and the lines we wrote,
                 with none of the upstream text

Nothing here downloads game data, ROMs or firmware. Those are always your own copies.
Needs Python 3.11+, git and diff.
"""
import argparse, hashlib, os, shutil, stat, subprocess, sys, tempfile, tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# never saved into a recipe, whatever git says about them
JUNK = ('.z64', '.n64', '.v64', '.iso', '.bin', '.cue', '.o2r', '.otr', '.nes', '.fds', '.pak', '.pk3', '.wad', '.nsf', '.nsd',
        '.a', '.o', '.pyc', '.sis', '.sisx', '.sym', '.exe', '.dll', '.zip', '.7z', '.log')
MAX_FILE = 400_000
ours = lambda data: data                       # hook: what our side of a file looks like


def git(*args, cwd=None, check=True, **kw):
    # submodules named git@github.com:... are fetched over https, so no SSH key is needed
    cmd = ['git', '-c', 'url.https://github.com/.insteadOf=git@github.com:', '-c', 'core.autocrlf=false',
           '-c', 'advice.detachedHead=false', *map(str, args)]
    return subprocess.run(cmd, cwd=cwd, check=check, **kw)


def out(*args, cwd=None):
    return git(*args, cwd=cwd, stdout=subprocess.PIPE).stdout


def sha(data): return hashlib.sha256(data).hexdigest()


def recipes():
    return {p.parent.name: p.parent for p in sorted(ROOT.glob('*/*/port.toml'))}


def load(name):
    r = recipes()
    if name not in r: sys.exit(f'no recipe "{name}". There are: {", ".join(r)}')
    return r[name], tomllib.loads((r[name] / 'port.toml').read_text())


def pinned(repo, path):
    """the commit a submodule is pinned to"""
    line = out('ls-files', '-s', '--', path, cwd=repo).split()
    if not line or line[0] != b'160000': sys.exit(f'{path} is not a submodule of {repo}')
    return line[1].decode()


def url(path): return out('config', '-f', '.gitmodules', f'submodule.{path}.url', cwd=ROOT).decode().strip()


# ---------------------------------------------------------------- the delta format
def rcs_apply(base, body):
    """apply `diff -n` output: dLINE COUNT, or aLINE COUNT followed by COUNT lines"""
    src, res, at, i = base.splitlines(True), [], 0, 0
    while i < len(body):
        line, n = (int(x) for x in body[i][1:].split()); op = body[i][:1]; i += 1
        if op == b'd': res += src[at:line - 1]; at = line - 1 + n
        else: res += src[at:line]; at = max(at, line); res += body[i:i + n]; i += n
    return b''.join(res + src[at:])


def rcs_diff(old, new):
    with tempfile.TemporaryDirectory() as t:
        a, b = Path(t, 'a'), Path(t, 'b'); a.write_bytes(old); b.write_bytes(new)
        return subprocess.run(['diff', '-n', '--text', a, b], stdout=subprocess.PIPE).stdout


def split_delta(text):
    """[(keyword, path, {base, result, noeol}, body lines)]"""
    lines, i, res = text.splitlines(True), 0, []
    while i < len(lines):
        if not lines[i].startswith((b'file ', b'delete ')): i += 1; continue
        kind, path = lines[i].decode().rstrip('\n').split(' ', 1); i += 1; meta, body = {}, []
        while i < len(lines) and lines[i].startswith((b'base ', b'result ', b'noeol')):
            k, _, v = lines[i].decode().strip().partition(' '); meta[k] = v; i += 1
        while i < len(lines) and lines[i][:1] in b'ad' and lines[i][1:2].isdigit():
            n = int(lines[i].split()[1]) if lines[i][:1] == b'a' else 0
            body += lines[i:i + 1 + n]; i += 1 + n
        if 'noeol' in meta: body[-1] = body[-1][:-1]
        res.append((kind, path, meta, body))
    return res


# ---------------------------------------------------------------- fetch
def apply(tree, change):
    data = change.read_bytes()
    for line in data.split(b'\n\n', 1)[0].splitlines():        # the header names files with CRLF line ends
        if line.startswith(b'lf: '):
            p = tree / line[4:].decode(); p.write_bytes(p.read_bytes().replace(b'\r\n', b'\n'))
    if change.suffix == '.patch':
        if b'\ndiff --git ' in data: git('apply', '--whitespace=nowarn', change.resolve(), cwd=tree)
        return
    for kind, path, meta, body in split_delta(data):
        p = tree / path; old = p.read_bytes()
        if sha(old) != meta['base']: sys.exit(f'{p}: not the version our changes were made for')
        if kind == 'delete': p.unlink(); continue
        new = rcs_apply(old, body)
        if sha(new) != meta['result']: sys.exit(f'{p}: the result is not what it should be')
        p.write_bytes(new)


def fetch(name, force):
    d, conf = load(name)
    for t in conf['tree']:
        dest, path = ROOT / t['dest'], t['dest']
        marker = Path(out('rev-parse', '--git-path', f'modules/{path}/e7-applied', cwd=ROOT).decode().strip())
        marker = marker if marker.is_absolute() else ROOT / marker
        if marker.exists() and (dest / '.git').exists() and not force:
            print(f'  {path}: ready (-f starts it afresh)'); continue
        print(f'  {path} <- {url(path)}', flush=True); marker.unlink(missing_ok=True)
        if (dest / '.git').exists():
            if not force and out('status', '--porcelain', cwd=dest): sys.exit(f'{path} has changes in it; -f throws them away')
            git('submodule', '--quiet', 'foreach', '--recursive', 'git reset -q --hard && git clean -qfd', cwd=dest); git('reset', '-q', '--hard', cwd=dest); git('clean', '-qfd', cwd=dest)
        git('submodule', '--quiet', 'update', '--init', '--force', '--depth', 1, '--', path, cwd=ROOT)
        if t.get('nested'): git('submodule', '--quiet', 'update', '--init', '--force', '--recursive', '--depth', 1, '--', *t['nested'], cwd=dest)
        if 'changes' in t: apply(dest, d / t['changes'])
        for sub, s in t.get('sub', {}).items(): apply(dest / sub, d / s['changes'])
        if 'files' in t: shutil.copytree(d / t['files'], dest, dirs_exist_ok=True)
        for link, target in t.get('links', {}).items(): (dest / link).parent.mkdir(parents=True, exist_ok=True); (dest / link).symlink_to(target)
        marker.write_text('')
    if conf.get('needs'): print('  you also need:', conf['needs'])


# ---------------------------------------------------------------- save
def changes(work, commit, exclude=()):
    """every file that differs from upstream: {path: (upstream bytes or None, ours or None, mode)}"""
    names = set(out('diff', '--name-only', '--ignore-submodules=all', '-z', commit, cwd=work).split(b'\0'))
    names |= set(out('ls-files', '-o', '--exclude-standard', '-z', cwd=work).split(b'\0'))
    res = {}
    for n in sorted(x.decode() for x in names if x):
        p = work / n
        if p.is_symlink() or p.is_dir() or any(n == e or n.startswith(e.rstrip('/') + '/') for e in exclude): continue
        old = git('show', f'{commit}:{n}', cwd=work, check=False, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        old = old.stdout if old.returncode == 0 else None
        if p.exists() and (n.lower().endswith(JUNK) or '__pycache__' in n or (old is None and p.stat().st_size > MAX_FILE)):
            print(f'  skipped {n} ({p.stat().st_size} bytes)'); continue
        new = ours(p.read_bytes()) if p.exists() else None
        if old and new and b'\0' in old + new: print(f'  skipped {n}: a changed binary file'); continue
        res[n] = (old, new, 0o755 if p.exists() and p.stat().st_mode & stat.S_IXUSR else 0o644)
    return res


def write_changes(target, changed, header):
    lf, pairs = [], {}
    for n, (old, new, _) in changed.items():
        if old and new is not None and b'\r\n' in old and b'\r\n' not in new:
            old = old.replace(b'\r\n', b'\n')
            if old != new: lf.append(n)
        if old != new: pairs[n] = (old, new)
    text = header.encode() + b''.join(b'lf: %s\n' % n.encode() for n in lf) + b'\n'
    if target.suffix == '.delta':
        for n, (old, new) in pairs.items():
            if new is None: text += f'delete {n}\nbase {sha(old)}\n'.encode(); continue
            body = rcs_diff(old, new); eol = body.endswith(b'\n')
            text += f'file {n}\nbase {sha(old)}\nresult {sha(new)}\n'.encode() + (b'' if eol else b'noeol\n') + body + (b'' if eol else b'\n')
    else:
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp); git('init', '-q', cwd=tmp)
            for side in (0, 1):
                for n, v in pairs.items():
                    p = tmp / n
                    if v[side] is None: p.unlink(missing_ok=True); continue
                    p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(v[side])
                git('add', '-A', '-f', cwd=tmp)
                if side == 0: git('-c', 'user.name=x', '-c', 'user.email=x@x', '-c', 'commit.gpgsign=false', 'commit', '-q', '--allow-empty', '-m', 'base', cwd=tmp)
            text += out('diff', '--cached', '--no-color', '--no-ext-diff', '--no-renames', 'HEAD', cwd=tmp)
    target.write_bytes(text)


def save(name, where=lambda dest: ROOT / dest):
    d, conf = load(name)
    for t in conf['tree']:
        if not {'changes', 'files', 'sub'} & t.keys(): continue
        work, commit = where(t['dest']), pinned(ROOT, t['dest'])
        head = lambda u, c, s: (f'Changes to {u} for the Nokia E7.\nBase commit: {c}\nMade in {conf.get("year", 2026)} by krisstakos; the files named below are modified versions.\n'
                                f'License of these changes: {s["license"]}\n')
        ch = changes(work, commit, t.get('exclude', ()))
        edits = {n: v for n, v in ch.items() if v[0] is not None}; new = {n: v for n, v in ch.items() if v[0] is None}
        if 'changes' in t: write_changes(d / t['changes'], edits, head(url(t['dest']), commit, t))
        elif edits: sys.exit(f'{t["dest"]}: upstream files changed, but port.toml has no "changes": {list(edits)[:5]}')
        if 'files' in t:
            shutil.rmtree(d / t['files'], ignore_errors=True)
            for n, v in new.items():
                p = d / t['files'] / n; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(v[1]); p.chmod(v[2])
        elif new: sys.exit(f'{t["dest"]}: new files, but port.toml has no "files": {list(new)[:5]}')
        for sub, s in t.get('sub', {}).items():
            c = out('ls-tree', '--object-only', commit, '--', sub, cwd=work).decode().strip(); sc = changes(work / sub, c)
            write_changes(d / s['changes'], sc, head(f'{url(t["dest"])} ({sub})', c, s))
    print(f'{name}: saved; look at it with: git diff {d.relative_to(ROOT)}')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    sp.add_parser('list')
    f = sp.add_parser('fetch'); f.add_argument('name', nargs='+'); f.add_argument('-f', '--force', action='store_true')
    s = sp.add_parser('save'); s.add_argument('name', nargs='+')
    a = ap.parse_args()
    if a.cmd == 'list':
        for n, d in recipes().items():
            c = load(n)[1]; print(f'{n:20}{c["title"]}')
            for t in c['tree']: print(f'{"":22}{"ready  " if (ROOT / t["dest"] / ".git").exists() else "       "} {t["dest"]:32}{url(t["dest"])} @ {pinned(ROOT, t["dest"])[:10]}')
    else:
        for n in a.name:
            if a.cmd == 'fetch': print(n); fetch(n, a.force)
            else: save(n)
