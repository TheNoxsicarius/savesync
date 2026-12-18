#!/usr/bin/env python3
"""savesync hub: a small HTTP server that stores versioned save snapshots.

Storage layout (under --root):
    saves/<key>/...      the CURRENT save as ordinary files. Edit them freely:
                         the hub notices the change and records it as a new
                         version (device "hub-edit"); consoles then pull it.
    .store/              internal: content-addressed blobs + version history.
                         Don't edit. Use --export to get an old version as files.

Wire format is line-based text so the C client needs no JSON parser.

Manifest text:
    version 3          (ignored on commit; hub assigns versions)
    device switch2-a
    updated 1700000000
    base 2             (commit requests only)
    <sha256hex> <size> <path with spaces allowed>

API (all requests need "Authorization: Bearer <token>"):
    GET  /v1/titles                          -> "<key> <version>" per line
    GET  /v1/titles/<key>/manifest[?version=N]
                                             -> manifest text ("version 0" if unknown)
    POST /v1/titles/<key>/commit             -> 200 "version N"
                                                409 current manifest (base is stale)
                                                422 missing blob hashes, one per line
    PUT  /v1/blobs/<sha256>                  -> 201/200, 400 if body hash differs
    GET  /v1/blobs/<sha256>                  -> raw bytes
"""
import argparse
import hashlib
import hmac
import os
import re
import shutil
import ssl
import stat
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

KEY_RE = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$')
HASH_RE = re.compile(r'^[0-9a-f]{64}$')
DEVICE_RE = re.compile(r'^[A-Za-z0-9._-]{1,64}$')
MAX_MANIFEST_BYTES = 8 * 1024 * 1024
MAX_ENTRIES = 100000


class HubError(Exception):
    def __init__(self, status, message):
        super().__init__(message)
        self.status = status
        self.message = message


def valid_path(p):
    """Relative, forward-slash path with no '.', '..' or control characters."""
    if not p or len(p) > 480 or p.startswith('/') or '\\' in p:
        return False
    if any(ord(c) < 32 or ord(c) == 127 for c in p):
        return False
    return all(part not in ('', '.', '..') for part in p.split('/'))


def parse_manifest(text):
    headers, files = {}, {}
    for line in text.split('\n'):
        if not line:
            continue
        parts = line.split(' ', 2)
        if len(parts) == 3 and HASH_RE.match(parts[0]):
            h, size, path = parts
            if not size.isdigit() or not valid_path(path):
                raise HubError(400, 'bad manifest entry')
            if path in files:
                raise HubError(400, 'duplicate path in manifest')
            files[path] = (h, int(size))
        else:
            kv = line.split(' ', 1)
            headers[kv[0]] = kv[1] if len(kv) == 2 else ''
        if len(files) > MAX_ENTRIES:
            raise HubError(400, 'too many entries')
    return headers, files


def format_manifest(version, device, updated, files, base=None):
    out = ['version %d' % version]
    if device:
        out.append('device %s' % device)
    out.append('updated %d' % updated)
    if base is not None:
        out.append('base %d' % base)
    for path in sorted(files):
        h, size = files[path]
        out.append('%s %d %s' % (h, size, path))
    return '\n'.join(out) + '\n'


def atomic_write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path), prefix='.tmp-')
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


TMP_PREFIX = '.hubtmp-'


class Hub:
    def __init__(self, root, settle=2.0):
        """settle: seconds a hand-edited file must be untouched before the hub
        records it as a new version (avoids importing half-written files)."""
        self.root = os.path.abspath(root)
        self.settle = settle
        self.lock = threading.Lock()
        self._cache = {}   # key -> {path: (size, mtime_ns, sha256)} for live files
        self._migrate_layout()
        os.makedirs(os.path.join(self.store, 'blobs'), exist_ok=True)
        os.makedirs(os.path.join(self.store, 'titles'), exist_ok=True)
        os.makedirs(os.path.join(self.root, 'saves'), exist_ok=True)
        with self.lock:
            self._materialize_missing()

    # ---- layout ----------------------------------------------------------
    @property
    def store(self):
        return os.path.join(self.root, '.store')

    def _migrate_layout(self):
        """Older hubs kept blobs/ and titles/ directly under the root."""
        for name in ('blobs', 'titles'):
            old = os.path.join(self.root, name)
            new = os.path.join(self.store, name)
            if os.path.isdir(old) and not os.path.exists(new):
                os.makedirs(self.store, exist_ok=True)
                os.rename(old, new)
                sys.stderr.write('migrated %s -> %s\n' % (old, new))

    def blob_path(self, h):
        return os.path.join(self.store, 'blobs', h[:2], h)

    def history_dir(self, key):
        return os.path.join(self.store, 'titles', key, 'history')

    def live_dir(self, key):
        return os.path.join(self.root, 'saves', key)

    def all_keys(self):
        keys = set()
        for sub in (os.path.join(self.store, 'titles'), os.path.join(self.root, 'saves')):
            if os.path.isdir(sub):
                for name in os.listdir(sub):
                    if KEY_RE.match(name) and os.path.isdir(os.path.join(sub, name)):
                        keys.add(name)
        return sorted(keys)

    # ---- versions --------------------------------------------------------
    def head(self, key):
        d = self.history_dir(key)
        if not os.path.isdir(d):
            return 0
        nums = [int(n[:-4]) for n in os.listdir(d)
                if n.endswith('.txt') and n[:-4].isdigit()]
        return max(nums) if nums else 0

    def read_manifest(self, key, version=None):
        v = self.head(key) if version is None else version
        if v == 0:
            return 0, {}, {}
        path = os.path.join(self.history_dir(key), '%d.txt' % v)
        try:
            with open(path, 'r', encoding='utf-8') as f:
                headers, files = parse_manifest(f.read())
        except FileNotFoundError:
            raise HubError(404, 'no such version')
        return v, headers, files

    def _manifest_text(self, key, version=None):
        v, headers, files = self.read_manifest(key, version)
        return format_manifest(v, headers.get('device', ''),
                               int(headers.get('updated', '0') or 0), files)

    def manifest_text(self, key, version=None):
        with self.lock:
            if version is None:
                self._reconcile_safe(key)
            return self._manifest_text(key, version)

    def list_titles(self):
        out = []
        with self.lock:
            for key in self.all_keys():
                self._reconcile_safe(key)
                out.append('%s %d' % (key, self.head(key)))
        return '\n'.join(out) + ('\n' if out else '')

    def _write_version(self, key, files, device):
        nv = self.head(key) + 1
        text = format_manifest(nv, device, int(time.time()), files)
        atomic_write(os.path.join(self.history_dir(key), '%d.txt' % nv),
                     text.encode('utf-8'))
        return nv

    # ---- live files <-> versions ------------------------------------------
    def _scan_live(self, d):
        """{relpath: (size, mtime_ns)} of regular files; symlinks and our own
        temp files are ignored."""
        out = {}
        for dirpath, dirnames, filenames in os.walk(d, followlinks=False):
            dirnames[:] = [x for x in dirnames
                           if not os.path.islink(os.path.join(dirpath, x))]
            for name in filenames:
                if name.startswith(TMP_PREFIX):
                    continue
                full = os.path.join(dirpath, name)
                try:
                    st = os.lstat(full)
                except OSError:
                    continue
                if not stat.S_ISREG(st.st_mode):
                    continue
                rel = os.path.relpath(full, d).replace(os.sep, '/')
                if not valid_path(rel):
                    sys.stderr.write('ignoring unusable file name: %r\n' % rel)
                    continue
                out[rel] = (st.st_size, st.st_mtime_ns)
        return out

    def _store_blob_from_file(self, h, src):
        """Copy src into the blob store, verifying it still hashes to h."""
        dest = self.blob_path(h)
        if os.path.isfile(dest):
            return True
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(dest), prefix='.tmp-')
        sha = hashlib.sha256()
        try:
            with os.fdopen(fd, 'wb') as out, open(src, 'rb') as f:
                while True:
                    chunk = f.read(65536)
                    if not chunk:
                        break
                    sha.update(chunk)
                    out.write(chunk)
                out.flush()
                os.fsync(out.fileno())
            if sha.hexdigest() != h:
                return False          # file changed while we were reading it
            os.replace(tmp, dest)
            return True
        finally:
            if os.path.exists(tmp):
                os.unlink(tmp)

    def _materialize(self, key, files, prev):
        """Make saves/<key>/ contain exactly `files` (independent copies)."""
        d = self.live_dir(key)
        os.makedirs(d, exist_ok=True)
        cache = self._cache.setdefault(key, {})
        for path, (h, size) in files.items():
            full = os.path.join(d, *path.split('/'))
            if prev.get(path) == (h, size) and os.path.isfile(full):
                continue
            os.makedirs(os.path.dirname(full), exist_ok=True)
            fd, tmp = tempfile.mkstemp(dir=os.path.dirname(full), prefix=TMP_PREFIX)
            try:
                with os.fdopen(fd, 'wb') as out, open(self.blob_path(h), 'rb') as f:
                    shutil.copyfileobj(f, out, 65536)
                    out.flush()
                    os.fsync(out.fileno())
                os.chmod(tmp, 0o644)
                os.replace(tmp, full)
            finally:
                if os.path.exists(tmp):
                    os.unlink(tmp)
            st = os.stat(full)
            cache[path] = (st.st_size, st.st_mtime_ns, h)
        for path in prev:
            if path not in files:
                try:
                    os.unlink(os.path.join(d, *path.split('/')))
                except FileNotFoundError:
                    pass
                cache.pop(path, None)
        for dirpath, _dirs, _files in os.walk(d, topdown=False):   # prune empty dirs
            if dirpath != d and not os.listdir(dirpath):
                os.rmdir(dirpath)

    def _materialize_missing(self):
        for key in self.all_keys():
            if self.head(key) > 0 and not os.path.isdir(self.live_dir(key)):
                _, _, files = self.read_manifest(key)
                self._materialize(key, files, {})

    def _reconcile_safe(self, key):
        try:
            return self._reconcile(key)
        except OSError as e:
            sys.stderr.write('could not check %s for edits: %r\n' % (key, e))
            return None

    def _reconcile(self, key, force=False):
        """If someone edited saves/<key>/ by hand, record it as a new version.
        Returns the new version number, or None if nothing was imported."""
        d = self.live_dir(key)
        head, _hdr, files = self.read_manifest(key)
        if not os.path.isdir(d):
            if head > 0:                      # folder deleted by accident: restore it
                self._materialize(key, files, {})
            return None
        live = self._scan_live(d)
        if not live:
            if head > 0:                      # never import "everything deleted"
                self._materialize(key, files, {})
            return None

        cache = self._cache.setdefault(key, {})
        for gone in [p for p in cache if p not in live]:
            del cache[gone]
        new_files, changed, newest = {}, False, 0.0
        for path, (size, mtime) in live.items():
            c = cache.get(path)
            if c and c[0] == size and c[1] == mtime:
                h = c[2]
            else:
                h = sha256_file(os.path.join(d, *path.split('/')))
                cache[path] = (size, mtime, h)
            new_files[path] = (h, size)
            if files.get(path) != (h, size):
                changed = True
                newest = max(newest, mtime / 1e9)
        if any(p not in live for p in files):
            changed = True
        if not changed:
            return None
        if not force and newest and time.time() - newest < self.settle:
            return None                       # still being written; look again later
        for path, (h, size) in new_files.items():
            if not self._store_blob_from_file(h, os.path.join(d, *path.split('/'))):
                return None                   # changed mid-import; retry next time
        nv = self._write_version(key, new_files, 'hub-edit')
        sys.stderr.write('recorded manual edits to %s as version %d\n' % (key, nv))
        return nv

    def import_all(self):
        """Record pending hand edits for every title (used by --import)."""
        made = []
        with self.lock:
            for key in self.all_keys():
                v = self._reconcile(key, force=True)
                if v:
                    made.append((key, v))
        return made

    def export(self, key, version, dest):
        """Write one stored version out as plain files."""
        with self.lock:
            v, _h, files = self.read_manifest(key, version)
            if v == 0:
                raise HubError(404, 'title has no versions')
            for path, (h, _size) in files.items():
                target = os.path.join(dest, *path.split('/'))
                os.makedirs(os.path.dirname(target), exist_ok=True)
                shutil.copyfile(self.blob_path(h), target)
        return v, len(files)

    def versions(self, key):
        out = []
        with self.lock:
            for v in range(1, self.head(key) + 1):
                try:
                    _v, hdr, files = self.read_manifest(key, v)
                except HubError:
                    continue
                out.append((v, hdr.get('device', '?'),
                            int(hdr.get('updated', '0') or 0), len(files)))
        return out

    # ---- operations ------------------------------------------------------
    def commit(self, key, body_text):
        headers, files = parse_manifest(body_text)
        device = headers.get('device', '')
        if not DEVICE_RE.match(device):
            raise HubError(400, 'bad or missing device header')
        base = headers.get('base', '')
        if not base.isdigit():
            raise HubError(400, 'bad or missing base header')
        base = int(base)

        with self.lock:
            self._reconcile_safe(key)          # hand edits become a version first
            cur = self.head(key)
            if base != cur:
                return 409, self._manifest_text(key)
            missing = []
            for path, (h, size) in files.items():
                bp = self.blob_path(h)
                if not os.path.isfile(bp) or os.path.getsize(bp) != size:
                    if h not in missing:
                        missing.append(h)
            if missing:
                return 422, ''.join(h + '\n' for h in sorted(missing))
            _v, _h, prev = self.read_manifest(key)
            new_version = self._write_version(key, files, device)
            self._materialize(key, files, prev)
            return 200, 'version %d\n' % new_version

    def put_blob(self, h, stream, length, max_bytes):
        if length > max_bytes:
            # Read (and discard) a bounded amount before answering, so a client that is still
            # sending sees our 413 instead of a connection reset.
            remaining = min(length, max_bytes * 2 + 1)
            while remaining > 0:
                chunk = stream.read(min(65536, remaining))
                if not chunk:
                    break
                remaining -= len(chunk)
            raise HubError(413, 'blob too large')
        dest = self.blob_path(h)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(dest), prefix='.tmp-')
        sha = hashlib.sha256()
        try:
            remaining = length
            with os.fdopen(fd, 'wb') as f:
                while remaining > 0:
                    chunk = stream.read(min(65536, remaining))
                    if not chunk:
                        raise HubError(400, 'short body')
                    sha.update(chunk)
                    f.write(chunk)
                    remaining -= len(chunk)
                f.flush()
                os.fsync(f.fileno())
            if sha.hexdigest() != h:
                raise HubError(400, 'hash mismatch')
            existed = os.path.isfile(dest)
            os.replace(tmp, dest)
            return 200 if existed else 201
        except BaseException:
            if os.path.exists(tmp):
                os.unlink(tmp)
            raise

    def gc(self, keep_versions):
        """Delete blobs not referenced by the newest N manifests of any title."""
        referenced = set()
        tdir = os.path.join(self.store, 'titles')
        with self.lock:
            for key in os.listdir(tdir):
                head = self.head(key)
                for v in range(max(1, head - keep_versions + 1), head + 1):
                    try:
                        _, _, files = self.read_manifest(key, v)
                    except HubError:
                        continue
                    referenced.update(h for h, _ in files.values())
            removed = 0
            bdir = os.path.join(self.store, 'blobs')
            for sub in os.listdir(bdir):
                for name in os.listdir(os.path.join(bdir, sub)):
                    if HASH_RE.match(name) and name not in referenced:
                        os.unlink(os.path.join(bdir, sub, name))
                        removed += 1
        return removed


def make_handler(hub, token, max_blob):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        server_version = 'savesync-hub/1'

        def log_message(self, fmt, *args):
            sys.stderr.write('%s %s\n' % (self.address_string(), fmt % args))

        def _send(self, status, body=b'', ctype='text/plain; charset=utf-8'):
            if isinstance(body, str):
                body = body.encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Connection', 'close')
            self.end_headers()
            if self.command != 'HEAD':
                self.wfile.write(body)
            self.close_connection = True

        def _authed(self):
            if token is None:
                return True
            got = self.headers.get('Authorization', '')
            return hmac.compare_digest(got, 'Bearer ' + token)

        def _read_body(self, limit):
            length = self.headers.get('Content-Length')
            if length is None or not length.isdigit():
                raise HubError(411, 'Content-Length required')
            length = int(length)
            if length > limit:
                raise HubError(413, 'body too large')
            data = self.rfile.read(length)
            if len(data) != length:
                raise HubError(400, 'short body')
            return data

        def _route(self, method):
            if not self._authed():
                raise HubError(401, 'unauthorized')
            url = urlparse(self.path)
            parts = [p for p in url.path.split('/') if p]
            if len(parts) < 2 or parts[0] != 'v1':
                raise HubError(404, 'not found')
            res = parts[1]

            if res == 'titles' and len(parts) == 2 and method == 'GET':
                return self._send(200, hub.list_titles())

            if res == 'titles' and len(parts) == 4:
                key, action = parts[2], parts[3]
                if not KEY_RE.match(key):
                    raise HubError(400, 'bad title key')
                if action == 'manifest' and method == 'GET':
                    q = parse_qs(url.query)
                    ver = None
                    if 'version' in q:
                        if not q['version'][0].isdigit():
                            raise HubError(400, 'bad version')
                        ver = int(q['version'][0])
                    return self._send(200, hub.manifest_text(key, ver))
                if action == 'commit' and method == 'POST':
                    body = self._read_body(MAX_MANIFEST_BYTES)
                    try:
                        text = body.decode('utf-8')
                    except UnicodeDecodeError:
                        raise HubError(400, 'manifest must be UTF-8')
                    status, out = hub.commit(key, text)
                    return self._send(status, out)

            if res == 'blobs' and len(parts) == 3:
                h = parts[2]
                if not HASH_RE.match(h):
                    raise HubError(400, 'bad hash')
                if method == 'PUT':
                    length = self.headers.get('Content-Length')
                    if length is None or not length.isdigit():
                        raise HubError(411, 'Content-Length required')
                    status = hub.put_blob(h, self.rfile, int(length), max_blob)
                    return self._send(status, '')
                if method == 'GET':
                    p = hub.blob_path(h)
                    if not os.path.isfile(p):
                        raise HubError(404, 'no such blob')
                    size = os.path.getsize(p)
                    self.send_response(200)
                    self.send_header('Content-Type', 'application/octet-stream')
                    self.send_header('Content-Length', str(size))
                    self.send_header('Connection', 'close')
                    self.end_headers()
                    with open(p, 'rb') as f:
                        while True:
                            chunk = f.read(65536)
                            if not chunk:
                                break
                            self.wfile.write(chunk)
                    self.close_connection = True
                    return
            raise HubError(404, 'not found')

        def _handle(self, method):
            try:
                self._route(method)
            except HubError as e:
                self._send(e.status, e.message + '\n')
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # pragma: no cover
                sys.stderr.write('internal error: %r\n' % (e,))
                self._send(500, 'internal error\n')

        def do_GET(self):
            self._handle('GET')

        def do_PUT(self):
            self._handle('PUT')

        def do_POST(self):
            self._handle('POST')

    return Handler


def make_server(root, host, port, token, max_blob=512 * 1024 * 1024, settle=2.0):
    hub = Hub(root, settle=settle)
    srv = ThreadingHTTPServer((host, port), make_handler(hub, token, max_blob))
    srv.daemon_threads = True
    return srv, hub


def main():
    ap = argparse.ArgumentParser(description='savesync hub')
    ap.add_argument('--root', default='./hub-data', help='storage directory')
    ap.add_argument('--host', default='0.0.0.0')
    ap.add_argument('--port', type=int, default=8484)
    ap.add_argument('--token', default=os.environ.get('SAVESYNC_TOKEN'),
                    help='shared secret (or set SAVESYNC_TOKEN)')
    ap.add_argument('--no-auth', action='store_true',
                    help='disable auth (LAN testing only)')
    ap.add_argument('--max-blob-mb', type=int, default=512)
    ap.add_argument('--cert', help='TLS certificate (PEM)')
    ap.add_argument('--key', help='TLS private key (PEM)')
    ap.add_argument('--gc', type=int, metavar='N',
                    help='delete blobs not in the newest N versions of any '
                         'title, then exit')
    ap.add_argument('--settle', type=float, default=2.0, metavar='SEC',
                    help='seconds a hand-edited file must be untouched before '
                         'it is recorded as a new version (default 2)')
    ap.add_argument('--import', dest='do_import', action='store_true',
                    help='record hand edits in saves/ as new versions now, then exit')
    ap.add_argument('--versions', metavar='KEY', help='list stored versions of a title, then exit')
    ap.add_argument('--export', nargs=3, metavar=('KEY', 'VERSION', 'DEST'),
                    help='write one stored version out as plain files, then exit')
    args = ap.parse_args()

    if args.do_import or args.versions or args.export:
        hub = Hub(args.root, settle=0)
        if args.do_import:
            made = hub.import_all()
            for key, v in made:
                print('%s: recorded manual edits as version %d' % (key, v))
            if not made:
                print('no manual edits found')
        if args.versions:
            for v, dev, upd, n in hub.versions(args.versions):
                print('v%-4d %-20s %s  %d file(s)' % (
                    v, dev, time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(upd)), n))
        if args.export:
            key, ver, dest = args.export
            v, n = hub.export(key, int(ver), dest)
            print('exported %s version %d (%d file(s)) to %s' % (key, v, n, dest))
        return

    if args.gc is not None:
        n = Hub(args.root, settle=0).gc(max(1, args.gc))
        print('removed %d unreferenced blobs' % n)
        return
    if not args.token and not args.no_auth:
        ap.error('set --token (or SAVESYNC_TOKEN), or pass --no-auth')

    srv, _ = make_server(args.root, args.host, args.port,
                         None if args.no_auth else args.token,
                         args.max_blob_mb * 1024 * 1024, settle=args.settle)
    if args.cert and args.key:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(args.cert, args.key)
        srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    print('savesync hub on %s:%d, data in %s' % (args.host, args.port,
                                                  os.path.abspath(args.root)))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
