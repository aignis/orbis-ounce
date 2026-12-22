#!/usr/bin/env python3
"""Mirror the ME1 data directory to the console SD over FTP (upload only, never deletes).

Usage:
  python scripts/sd_upload.py --src <local ME1 dir> --host <SWITCH_IP> --port 5000 \
      --dst /me1/ME1 --log out/sd-upload/upload.log [--dry-run] [--verify-only]

1. Lists source and destination recursively (FTP LIST) and compares by relative path + size.
2. Uploads only missing files or files whose size differs, one at a time.  If the remote file
   is a shorter prefix it resumes with REST; otherwise it rewrites the file.  Each file is
   retried with reconnection and its final size is checked with SIZE.
3. Logs path, size, result and per-file speed to --log, and a summary with totals.
4. Re-lists the destination at the end and reports how many sizes match.
Never deletes anything locally or on the SD.  Skips ME2, ME3, eboot.bin, launcher content,
guest_image.bin and frame.me1cap.  Paths come only from arguments and are validated.
"""
import argparse
import ftplib
import os
import posixpath
import sys
import time

SKIP_NAMES = {'me2', 'me3', 'eboot.bin', 'guest_image.bin', 'frame.me1cap', 'launcher'}
RETRIES = 6
BLOCK = 1 << 20


def die(msg):
    print('ABORT: ' + msg, file=sys.stderr)
    sys.exit(2)


def validate(a):
    if not a.src or not a.src.strip():
        die('--src empty')
    src = os.path.abspath(a.src)
    drive, rest = os.path.splitdrive(src)
    if rest.strip('\\/') == '' or not os.path.isdir(src):
        die('--src is a root or not a directory: %r' % src)
    if os.path.basename(src.rstrip('\\/')) != 'ME1':
        die('--src must be the ME1 directory: %r' % src)
    if not a.dst or not a.dst.strip():
        die('--dst empty')
    dst = posixpath.normpath(a.dst.strip())
    if dst in ('/', '.', '') or not dst.startswith('/me1/ME1'):
        die('--dst must be under /me1/ME1: %r' % dst)
    if not a.log or not a.log.strip():
        die('--log empty')
    if not a.host or not a.host.strip():
        die('--host empty')
    return src, dst


def skipped(rel):
    return any(p.lower() in SKIP_NAMES for p in rel.split('/'))


def local_files(src):
    out = {}
    for root, dirs, files in os.walk(src):
        dirs.sort()
        for n in sorted(files):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, src).replace('\\', '/')
            if not skipped(rel):
                out[rel] = os.path.getsize(full)
    return out


class Conn:
    def __init__(self, host, port):
        self.host, self.port, self.f = host, port, None

    def get(self):
        if self.f is None:
            f = ftplib.FTP()
            f.connect(self.host, self.port, timeout=60)
            f.login()
            f.voidcmd('TYPE I')
            self.f = f
        return self.f

    def drop(self):
        if self.f is not None:
            try:
                self.f.close()
            except Exception:
                pass
        self.f = None


def remote_files(conn, top):
    out, dirs = {}, set()
    stack = ['']
    while stack:
        rel = stack.pop()
        path = top + ('/' + rel if rel else '')
        lines = []
        for attempt in range(RETRIES):
            try:
                lines = []
                conn.get().retrlines('LIST ' + path, lines.append)
                break
            except ftplib.error_perm:
                lines = None  # does not exist
                break
            except Exception:
                conn.drop()
                time.sleep(2 * (attempt + 1))
        else:
            raise RuntimeError('LIST failed: ' + path)
        if lines is None:
            continue
        if rel:
            dirs.add(rel)
        for l in lines:
            p = l.split(None, 8)
            if len(p) < 9 or p[8] in ('.', '..'):
                continue
            child = (rel + '/' if rel else '') + p[8]
            if l.startswith('d'):
                stack.append(child)
            else:
                out[child] = int(p[4])
    return out, dirs


def ensure_dirs(conn, top, rel, known):
    parts = rel.split('/')[:-1]
    cur = ''
    for p in parts:
        cur = cur + '/' + p if cur else p
        if cur in known:
            continue
        try:
            conn.get().mkd(top + '/' + cur)
        except ftplib.error_perm:
            pass  # already exists
        known.add(cur)


def remote_size(conn, path):
    try:
        return conn.get().size(path)
    except ftplib.error_perm:
        return -1


def upload(conn, src, top, rel, size, rsize, dirs, log):
    local = os.path.join(src, *rel.split('/'))
    path = top + '/' + rel
    for attempt in range(1, RETRIES + 1):
        try:
            ensure_dirs(conn, top, rel, dirs)
            f = conn.get()
            off = rsize if 0 < rsize < size else 0
            t0 = time.time()
            with open(local, 'rb') as fh:
                fh.seek(off)
                f.storbinary('STOR ' + path, fh, BLOCK, rest=off if off else None)
            dt = max(time.time() - t0, 1e-6)
            got = remote_size(conn, path)
            if got == size:
                log('OK      %s size=%d resumed_at=%d %.2f MB/s' % (rel, size, off, (size - off) / dt / 1e6))
                return size - off, dt
            log('BADSIZE %s size=%d remote=%d attempt=%d' % (rel, size, got, attempt))
            rsize = got
            if got > size:
                rsize = 0  # rewrite from scratch (STOR truncates)
        except Exception as e:
            log('RETRY   %s attempt=%d error=%r' % (rel, attempt, e))
            conn.drop()
            time.sleep(min(30, 3 * attempt))
            rsize = remote_size(conn, path) if attempt < RETRIES else rsize
            if rsize > size:
                rsize = 0
    log('FAIL    %s size=%d' % (rel, size))
    return None, 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--src', required=True)
    ap.add_argument('--host', required=True)
    ap.add_argument('--port', type=int, default=5000)
    ap.add_argument('--dst', required=True)
    ap.add_argument('--log', required=True)
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--verify-only', action='store_true')
    a = ap.parse_args()
    src, dst = validate(a)
    os.makedirs(os.path.dirname(os.path.abspath(a.log)), exist_ok=True)
    logf = open(a.log, 'a', encoding='utf-8')

    def log(msg):
        line = time.strftime('%Y-%m-%d %H:%M:%S ') + msg
        print(line, flush=True)
        logf.write(line + '\n')
        logf.flush()

    log('START src=%s dst=ftp://%s:%d%s dry_run=%s verify_only=%s' % (src, a.host, a.port, dst, a.dry_run, a.verify_only))
    loc = local_files(src)
    log('LOCAL files=%d bytes=%d' % (len(loc), sum(loc.values())))
    conn = Conn(a.host, a.port)
    rem, dirs = remote_files(conn, dst)
    log('REMOTE files=%d bytes=%d' % (len(rem), sum(rem.values())))
    todo = [(r, s) for r, s in sorted(loc.items()) if rem.get(r, -1) != s]
    log('TODO files=%d bytes=%d (missing=%d wrong_size=%d)' % (
        len(todo), sum(s for _, s in todo), sum(1 for r, _ in todo if r not in rem), sum(1 for r, _ in todo if r in rem)))
    sent = 0
    secs = 0.0
    fails = 0
    t_all = time.time()
    if not (a.dry_run or a.verify_only):
        for i, (rel, size) in enumerate(todo, 1):
            log('PUT     [%d/%d] %s size=%d remote=%d' % (i, len(todo), rel, size, rem.get(rel, -1)))
            n, dt = upload(conn, src, dst, rel, size, rem.get(rel, -1), dirs, log)
            if n is None:
                fails += 1
            else:
                sent += n
                secs += dt
    wall = time.time() - t_all
    if todo and not (a.dry_run or a.verify_only):
        log('SUMMARY uploaded_files=%d failed=%d bytes=%d transfer_s=%.1f wall_s=%.1f avg=%.2f MB/s' % (
            len(todo) - fails, fails, sent, secs, wall, sent / max(secs, 1e-6) / 1e6))
    rem2, _ = remote_files(conn, dst)
    ok = sum(1 for r, s in loc.items() if rem2.get(r) == s)
    bad = [r for r, s in sorted(loc.items()) if rem2.get(r) != s]
    for r in bad[:50]:
        log('MISMATCH %s local=%d remote=%d' % (r, loc[r], rem2.get(r, -1)))
    log('VERIFY match=%d/%d (%.2f%%) mismatch=%d' % (ok, len(loc), 100.0 * ok / max(len(loc), 1), len(bad)))
    conn.drop()
    logf.close()
    return 0 if not bad else 1


if __name__ == '__main__':
    sys.exit(main())
