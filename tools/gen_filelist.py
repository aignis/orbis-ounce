"""Index of the game's files for the runtime's Fios directory listing (P-D35).

Semihosting can open and read host files but cannot list directories, and the engine
enumerates directories (sceFiosDHOpen/DHReadSync) to build its package cache. This writes
a sorted text index "relative/path<TAB>size\\n" (forward slashes) that the runtime embeds.

    python tools/gen_filelist.py <game-root>/ME1 out/pd3-gen/filelist.txt
"""
import os
import sys


def main(root, out):
    rows = []
    for dirpath, _dirs, files in os.walk(root):
        for f in files:
            full = os.path.join(dirpath, f)
            rel = os.path.relpath(full, root).replace(os.sep, '/')
            rows.append((rel.lower(), rel, os.path.getsize(full)))
    rows.sort()
    os.makedirs(os.path.dirname(out) or '.', exist_ok=True)
    with open(out, 'w', encoding='ascii', newline='\n') as fh:
        for _key, rel, size in rows:
            fh.write(f'{rel}\t{size}\n')
        fh.write('\0')
    print(f'{len(rows)} files -> {out}')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
