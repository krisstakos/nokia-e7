#!/usr/bin/env python3
"""Refuse files that must not be in this repository: secrets, game data, firmware, binaries, submodule contents.

    tools/check.py            check what git tracks or would add     (exit 1 if anything is wrong)

Put words of your own that must never appear (names, hosts, addresses) in .private-words, one per line.
Git ignores that file. To run this before every commit:  git config core.hooksPath tools/hooks
"""
import re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BAD_EXT = set('.z64 .n64 .v64 .iso .bin .cue .o2r .otr .nes .fds .pak .pk3 .wad .nsf .nsd .hgr .fpsx .vpl .sis .sisx .exe .dll .pdd .n-gage '
              '.jar .apk .zip .7z .rar .gz .xz .a .o .sym .so .pyc .pem .key .p12 .pfx .cer .crt .log'.split())
ALLOWED = {'apps/torrent/certs/cacert.pem'}   # public certificate authorities
SECRETS = {
    'private key': rb'-----BEGIN (?:[A-Z]+ )?PRIVATE KEY-----\s*[A-Za-z0-9+/=]{20}',
    'token': rb'\b(?:ghp_|gho_|github_pat_|glpat-|xox[abp]-|AKIA|AIza|syt_|sk-ant-)[A-Za-z0-9_-]{12,}|\beyJ[A-Za-z0-9_-]{16,}',
    'home folder': rb'/(?:home|Users)/(?!berlin/|you/|user/)[a-z][\w.-]+/|/(?:media|mnt)/(?!you/)[a-z][\w.-]+/[A-Z]',
    'hardware address': rb'(?i)\b(?!00:11:22|aa:bb:cc|00:00:00|ff:ff:ff)(?:[0-9a-f]{2}:){5}[0-9a-f]{2}\b',
}


def main():
    files = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=ROOT, stdout=subprocess.PIPE, check=True).stdout
    words = ROOT / '.private-words'
    words = [w.strip().lower().encode() for w in words.read_text().splitlines() if w.strip()] if words.exists() else []
    bad = []
    for n in sorted(x.decode() for x in files.split(b'\0') if x):
        p = ROOT / n
        if p.is_symlink() or not p.is_file(): continue
        if p.suffix.lower() in BAD_EXT and n not in ALLOWED: bad.append(f'{n}: this kind of file does not belong here')
        data = p.read_bytes()
        if len(data) > 2_000_000: bad.append(f'{n}: {len(data)} bytes is too big')
        if data[:4] in (b'\x7fELF', b'NES\x1a') or data[16:20] == b'EPOC' or data[:4] == b'\x80\x37\x12\x40': bad.append(f'{n}: a binary program or ROM')
        for what, rx in SECRETS.items():
            for m in re.finditer(rx, data): bad.append(f'{n}:{data.count(10, 0, m.start()) + 1}: {what}')
        low = data.lower()
        for i, w in enumerate(words, 1):
            if w in low or w in n.lower().encode(): bad.append(f'{n}: contains private word {i}')
    print('\n'.join(bad) or 'clean')
    return bool(bad)


if __name__ == '__main__': sys.exit(main())
