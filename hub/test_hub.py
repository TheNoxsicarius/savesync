import hashlib
import http.client
import os
import shutil
import tempfile
import threading
import time
import unittest

import hub as hubmod

TOKEN = 's3cret'


def sha(b):
    return hashlib.sha256(b).hexdigest()


class HubTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.srv, self.hub = hubmod.make_server(self.root, '127.0.0.1', 0,
                                                TOKEN, max_blob=1024 * 1024)
        self.port = self.srv.server_address[1]
        self.t = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.t.start()

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        shutil.rmtree(self.root, ignore_errors=True)

    def req(self, method, path, body=None, token=TOKEN):
        c = http.client.HTTPConnection('127.0.0.1', self.port, timeout=5)
        headers = {}
        if token:
            headers['Authorization'] = 'Bearer ' + token
        if body is not None:
            headers['Content-Length'] = str(len(body))
        c.request(method, path, body=body, headers=headers)
        r = c.getresponse()
        data = r.read()
        c.close()
        return r.status, data.decode('utf-8', 'replace')

    def commit(self, key, base, files, device='dev-a'):
        lines = ['device %s' % device, 'base %d' % base]
        for path, data in files.items():
            lines.append('%s %d %s' % (sha(data), len(data), path))
        return self.req('POST', '/v1/titles/%s/commit' % key,
                        ('\n'.join(lines) + '\n').encode())

    def put(self, data):
        return self.req('PUT', '/v1/blobs/' + sha(data), data)

    # ---- tests -----------------------------------------------------------
    def test_auth_required(self):
        self.assertEqual(self.req('GET', '/v1/titles', token=None)[0], 401)
        self.assertEqual(self.req('GET', '/v1/titles', token='nope')[0], 401)
        self.assertEqual(self.req('GET', '/v1/titles')[0], 200)

    def test_unknown_title_is_version_zero(self):
        st, body = self.req('GET', '/v1/titles/0100AAA/manifest')
        self.assertEqual(st, 200)
        self.assertIn('version 0', body)

    def test_commit_missing_blobs_then_success(self):
        files = {'save.dat': b'hello', 'sub/dir/a b.bin': b'world'}
        st, body = self.commit('t1', 0, files)
        self.assertEqual(st, 422)
        self.assertEqual(set(body.split()), {sha(b'hello'), sha(b'world')})
        for d in files.values():
            self.assertIn(self.put(d)[0], (200, 201))
        st, body = self.commit('t1', 0, files)
        self.assertEqual((st, body), (200, 'version 1\n'))
        st, body = self.req('GET', '/v1/titles/t1/manifest')
        self.assertIn('version 1', body)
        self.assertIn('%s 5 save.dat' % sha(b'hello'), body)
        self.assertIn('%s 5 sub/dir/a b.bin' % sha(b'world'), body)

    def test_stale_base_conflicts_and_returns_current(self):
        a = {'f': b'one'}
        self.put(b'one')
        self.assertEqual(self.commit('t', 0, a)[0], 200)
        self.put(b'two')
        st, body = self.commit('t', 0, {'f': b'two'}, device='dev-b')
        self.assertEqual(st, 409)
        self.assertIn('version 1', body)
        self.assertIn(sha(b'one'), body)

    def test_history_is_retrievable(self):
        for i, data in enumerate([b'v1', b'v2', b'v3']):
            self.put(data)
            self.assertEqual(self.commit('t', i, {'f': data})[0], 200)
        st, body = self.req('GET', '/v1/titles/t/manifest?version=2')
        self.assertEqual(st, 200)
        self.assertIn(sha(b'v2'), body)
        self.assertEqual(
            self.req('GET', '/v1/titles/t/manifest?version=9')[0], 404)

    def test_blob_hash_mismatch_rejected(self):
        st, _ = self.req('PUT', '/v1/blobs/' + sha(b'abc'), b'not abc')
        self.assertEqual(st, 400)
        self.assertEqual(self.req('GET', '/v1/blobs/' + sha(b'abc'))[0], 404)

    def test_blob_size_limit(self):
        big = b'x' * (1024 * 1024 + 1)
        self.assertEqual(self.put(big)[0], 413)

    def test_blob_roundtrip(self):
        self.assertEqual(self.put(b'data')[0], 201)
        self.assertEqual(self.put(b'data')[0], 200)
        st, body = self.req('GET', '/v1/blobs/' + sha(b'data'))
        self.assertEqual((st, body), (200, 'data'))

    def test_path_traversal_rejected(self):
        for bad in ['../x', '/abs', 'a/../b', 'a\\b', 'a//b', './a', '']:
            self.assertFalse(hubmod.valid_path(bad), bad)
        self.put(b'x')
        body = ('device d\nbase 0\n%s 1 ../evil\n' % sha(b'x')).encode()
        self.assertEqual(
            self.req('POST', '/v1/titles/t/commit', body)[0], 400)

    def test_bad_title_key_rejected(self):
        self.assertEqual(self.req('GET', '/v1/titles/..%2Fx/manifest')[0], 400)
        self.assertEqual(self.req('GET', '/v1/titles/.hidden/manifest')[0], 400)

    def test_commit_requires_device_and_base(self):
        self.assertEqual(
            self.req('POST', '/v1/titles/t/commit', b'base 0\n')[0], 400)
        self.assertEqual(
            self.req('POST', '/v1/titles/t/commit', b'device d\n')[0], 400)

    def test_duplicate_paths_rejected(self):
        h = sha(b'x')
        body = ('device d\nbase 0\n%s 1 a\n%s 1 a\n' % (h, h)).encode()
        self.assertEqual(self.req('POST', '/v1/titles/t/commit', body)[0], 400)

    def test_size_mismatch_counts_as_missing(self):
        self.put(b'abcd')
        body = ('device d\nbase 0\n%s 99 a\n' % sha(b'abcd')).encode()
        self.assertEqual(self.req('POST', '/v1/titles/t/commit', body)[0], 422)

    def test_concurrent_commits_only_one_wins(self):
        self.put(b'a')
        self.put(b'b')
        results = []

        def go(data, dev):
            results.append(self.commit('race', 0, {'f': data}, dev)[0])

        ts = [threading.Thread(target=go, args=(d, n))
              for d, n in [(b'a', 'dev-a'), (b'b', 'dev-b')]]
        [t.start() for t in ts]
        [t.join() for t in ts]
        self.assertEqual(sorted(results), [200, 409])

    def test_gc_keeps_recent_versions_only(self):
        for i, data in enumerate([b'old', b'mid', b'new']):
            self.put(data)
            self.commit('t', i, {'f': data})
        self.assertEqual(self.hub.gc(2), 1)   # 'old' unreferenced
        self.assertEqual(self.req('GET', '/v1/blobs/' + sha(b'old'))[0], 404)
        self.assertEqual(self.req('GET', '/v1/blobs/' + sha(b'mid'))[0], 200)

    def test_list_titles(self):
        self.put(b'x')
        self.commit('alpha', 0, {'f': b'x'})
        st, body = self.req('GET', '/v1/titles')
        self.assertEqual(body, 'alpha 1\n')


class LiveFilesTests(unittest.TestCase):
    """The current save is kept as ordinary, editable files."""

    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.hub = hubmod.Hub(self.root, settle=0)

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    # helpers -------------------------------------------------------------
    def live(self, key, rel=''):
        return os.path.join(self.root, 'saves', key, *([rel] if rel else []))

    def read(self, key, rel):
        with open(self.live(key, rel), 'rb') as f:
            return f.read()

    def commit(self, key, files, base=None, device='console-a'):
        for data in files.values():
            h = sha(data)
            p = self.hub.blob_path(h)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as f:
                f.write(data)
        base = self.hub.head(key) if base is None else base
        lines = ['device %s' % device, 'base %d' % base]
        lines += ['%s %d %s' % (sha(d), len(d), p) for p, d in files.items()]
        return self.hub.commit(key, '\n'.join(lines) + '\n')

    def head_files(self, key):
        return self.hub.read_manifest(key)[2]

    def head_device(self, key):
        return self.hub.read_manifest(key)[1].get('device')

    # tests ---------------------------------------------------------------
    def test_commit_writes_real_files(self):
        st, _ = self.commit('t', {'slot0.dat': b'hello', 'sub/dir/a b.bin': b'world'})
        self.assertEqual(st, 200)
        self.assertEqual(self.read('t', 'slot0.dat'), b'hello')
        self.assertEqual(self.read('t', 'sub/dir/a b.bin'), b'world')

    def test_next_commit_updates_and_removes_files(self):
        self.commit('t', {'a': b'1', 'dir/b': b'2'})
        self.commit('t', {'a': b'1-new'})
        self.assertEqual(self.read('t', 'a'), b'1-new')
        self.assertFalse(os.path.exists(self.live('t', 'dir/b')))
        self.assertFalse(os.path.exists(self.live('t', 'dir')))     # empty dir pruned

    def test_hand_edit_becomes_new_version(self):
        self.commit('t', {'slot0.dat': b'original', 'keep.bin': b'k'})
        with open(self.live('t', 'slot0.dat'), 'wb') as f:
            f.write(b'EDITED')
        txt = self.hub.manifest_text('t')
        self.assertIn('version 2', txt)
        self.assertIn('device hub-edit', txt)
        self.assertIn(sha(b'EDITED'), txt)
        self.assertIn(sha(b'k'), txt)                               # untouched file carried over
        # consoles can download the edited file through the normal blob path
        with open(self.hub.blob_path(sha(b'EDITED')), 'rb') as f:
            self.assertEqual(f.read(), b'EDITED')

    def test_hand_edit_does_not_corrupt_history(self):
        self.commit('t', {'slot0.dat': b'original'})
        with open(self.live('t', 'slot0.dat'), 'r+b') as f:         # in-place edit, same inode
            f.write(b'XXXXXXXX')
        self.hub.manifest_text('t')
        with open(self.hub.blob_path(sha(b'original')), 'rb') as f:
            self.assertEqual(f.read(), b'original')                 # version 1 still intact
        self.assertIn(sha(b'original'), self.hub.manifest_text('t', 1))

    def test_hand_added_and_deleted_files(self):
        self.commit('t', {'a': b'1', 'b': b'2'})
        os.makedirs(self.live('t', 'new'))
        with open(self.live('t', 'new/c'), 'wb') as f:
            f.write(b'3')
        os.unlink(self.live('t', 'b'))
        self.hub.manifest_text('t')
        files = self.head_files('t')
        self.assertEqual(set(files), {'a', 'new/c'})

    def test_new_title_seeded_from_files(self):
        os.makedirs(self.live('0100AAAA00000000_alex'))
        with open(self.live('0100AAAA00000000_alex', 'slot0.dat'), 'wb') as f:
            f.write(b'seed')
        self.assertIn('0100AAAA00000000_alex 1', self.hub.list_titles())
        self.assertEqual(self.head_device('0100AAAA00000000_alex'), 'hub-edit')

    def test_commit_after_hand_edit_conflicts_instead_of_overwriting(self):
        self.commit('t', {'f': b'v1'})
        with open(self.live('t', 'f'), 'wb') as g:
            g.write(b'edited-by-hand')
        st, body = self.commit('t', {'f': b'from-console'}, base=1, device='console-b')
        self.assertEqual(st, 409)                                   # console must resolve
        self.assertIn('version 2', body)
        self.assertEqual(self.read('t', 'f'), b'edited-by-hand')    # edit not clobbered

    def test_deleted_folder_is_restored_not_imported_as_deletion(self):
        self.commit('t', {'f': b'data'})
        shutil.rmtree(self.live('t'))
        self.hub.manifest_text('t')
        self.assertEqual(self.hub.head('t'), 1)
        self.assertEqual(self.read('t', 'f'), b'data')

    def test_emptied_folder_is_restored_not_imported_as_deletion(self):
        self.commit('t', {'f': b'data'})
        os.unlink(self.live('t', 'f'))
        self.hub.manifest_text('t')
        self.assertEqual(self.hub.head('t'), 1)
        self.assertEqual(self.read('t', 'f'), b'data')

    def test_half_written_file_waits_for_settle_time(self):
        hub = hubmod.Hub(self.root, settle=60)
        self.commit('t', {'f': b'v1'})
        with open(self.live('t', 'f'), 'wb') as g:
            g.write(b'still being written')                        # mtime = now
        hub.manifest_text('t')
        self.assertEqual(hub.head('t'), 1)                          # not imported yet
        old = time.time() - 120
        os.utime(self.live('t', 'f'), (old, old))
        hub.manifest_text('t')
        self.assertEqual(hub.head('t'), 2)                          # settled -> imported

    def test_symlinks_are_ignored(self):
        self.commit('t', {'f': b'data'})
        secret = os.path.join(self.root, 'secret.txt')
        with open(secret, 'w') as g:
            g.write('do not import')
        os.symlink(secret, self.live('t', 'link'))
        os.symlink(self.root, self.live('t', 'dirlink'))
        self.hub.manifest_text('t')
        self.assertEqual(self.hub.head('t'), 1)                     # nothing new imported
        self.assertEqual(set(self.head_files('t')), {'f'})

    def test_unchanged_files_do_not_create_versions(self):
        self.commit('t', {'f': b'data'})
        for _ in range(3):
            self.hub.manifest_text('t')
        os.utime(self.live('t', 'f'), None)                         # touch only
        self.hub.manifest_text('t')
        self.assertEqual(self.hub.head('t'), 1)

    def test_restart_does_not_invent_versions(self):
        self.commit('t', {'f': b'data'})
        hub2 = hubmod.Hub(self.root, settle=0)                      # fresh process, empty cache
        hub2.manifest_text('t')
        self.assertEqual(hub2.head('t'), 1)

    def test_import_all_cli_path(self):
        self.commit('t', {'f': b'v1'})
        with open(self.live('t', 'f'), 'wb') as g:
            g.write(b'v2')
        self.assertEqual(self.hub.import_all(), [('t', 2)])
        self.assertEqual(self.hub.import_all(), [])

    def test_export_old_version_as_files(self):
        self.commit('t', {'a': b'one', 'd/b': b'two'})
        self.commit('t', {'a': b'ONE'})
        dest = tempfile.mkdtemp()
        try:
            v, n = self.hub.export('t', 1, dest)
            self.assertEqual((v, n), (1, 2))
            with open(os.path.join(dest, 'd', 'b'), 'rb') as f:
                self.assertEqual(f.read(), b'two')
            with open(os.path.join(dest, 'a'), 'rb') as f:
                self.assertEqual(f.read(), b'one')
        finally:
            shutil.rmtree(dest, ignore_errors=True)

    def test_versions_listing(self):
        self.commit('t', {'f': b'1'}, device='dev-a')
        self.commit('t', {'f': b'2'}, device='dev-b')
        vs = self.hub.versions('t')
        self.assertEqual([(v, d) for v, d, _u, _n in vs], [(1, 'dev-a'), (2, 'dev-b')])

    def test_migrates_old_blob_layout(self):
        self.commit('t', {'slot0.dat': b'old-hub-data'})
        # rebuild the pre-upgrade layout: blobs/ and titles/ at the root, no saves/
        shutil.move(os.path.join(self.root, '.store', 'blobs'), os.path.join(self.root, 'blobs'))
        shutil.move(os.path.join(self.root, '.store', 'titles'), os.path.join(self.root, 'titles'))
        shutil.rmtree(os.path.join(self.root, 'saves'))
        shutil.rmtree(os.path.join(self.root, '.store'))
        hub2 = hubmod.Hub(self.root, settle=0)
        self.assertFalse(os.path.exists(os.path.join(self.root, 'blobs')))
        self.assertEqual(hub2.head('t'), 1)
        self.assertEqual(self.read('t', 'slot0.dat'), b'old-hub-data')   # real file appeared
        self.assertEqual(hub2.head('t'), 1)                              # and no phantom version

    def test_works_over_http_end_to_end(self):
        srv, hub = hubmod.make_server(self.root, '127.0.0.1', 0, TOKEN, settle=0)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        port = srv.server_address[1]
        try:
            self.commit('t', {'f': b'v1'})
            with open(self.live('t', 'f'), 'wb') as g:
                g.write(b'edited')
            c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
            c.request('GET', '/v1/titles/t/manifest', headers={'Authorization': 'Bearer ' + TOKEN})
            body = c.getresponse().read().decode()
            self.assertIn('version 2', body)
            h = sha(b'edited')
            c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
            c.request('GET', '/v1/blobs/' + h, headers={'Authorization': 'Bearer ' + TOKEN})
            r = c.getresponse()
            self.assertEqual((r.status, r.read()), (200, b'edited'))
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == '__main__':
    unittest.main()
