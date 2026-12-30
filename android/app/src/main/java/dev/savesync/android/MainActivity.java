package dev.savesync.android;

import android.app.*;
import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.view.WindowManager;
import android.widget.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;

public class MainActivity extends Activity {
    static { System.loadLibrary("savesync"); }
    static native String nativeSync(String[] args, Hooks hooks);

    interface Hooks { int conflict(String message); boolean writeBack(); }

    static final String SIZE_FILE = ".yuzu_save_size"; // Eden's own file: never synced
    static final String[] KEYS = {"host", "port", "token", "device", "profile", "alias"};
    static final String[] LABELS = {"Hub address", "Port", "Token", "This device's name",
            "Eden profile name", "Shared name (as on your Switch)"};
    static final String[] DEFAULTS = {"", "8484", "", "android", "Eden", ""};

    private final EditText[] fields = new EditText[KEYS.length];
    private SharedPreferences prefs;
    private TextView log;
    private Button syncButton;
    private Uri tree;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        prefs = getPreferences(MODE_PRIVATE);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(32, 32, 32, 32);
        for (int i = 0; i < KEYS.length; i++) {
            TextView t = new TextView(this);
            t.setText(LABELS[i]);
            fields[i] = new EditText(this);
            fields[i].setSingleLine();
            fields[i].setText(prefs.getString(KEYS[i], DEFAULTS[i]));
            col.addView(t);
            col.addView(fields[i]);
        }
        Button pick = new Button(this);
        pick.setText("Choose Eden or Peanuts saves folder");
        pick.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), 1));
        syncButton = new Button(this);
        syncButton.setText("Sync now (close your games first)");
        syncButton.setOnClickListener(v -> start());
        log = new TextView(this);
        col.addView(pick);
        col.addView(syncButton);
        col.addView(log);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(col);
        setContentView(scroll);
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        if (res != RESULT_OK || data == null) return;
        getContentResolver().takePersistableUriPermission(data.getData(),
                Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        prefs.edit().putString("tree", data.getData().toString()).apply();
        say("Folder saved.");
    }

    private void say(String s) { runOnUiThread(() -> log.append(s + "\n")); }

    private void start() {
        String[] v = new String[KEYS.length];
        SharedPreferences.Editor e = prefs.edit();
        for (int i = 0; i < KEYS.length; i++) {
            v[i] = fields[i].getText().toString().trim();
            e.putString(KEYS[i], v[i]);
        }
        e.apply();
        String saved = prefs.getString("tree", null);
        if (saved == null || v[0].isEmpty() || !v[3].matches("[A-Za-z0-9._-]{1,64}")) {
            say("Enter the hub address and a device name (letters, digits, . _ -), and choose a save folder.");
            return;
        }
        tree = Uri.parse(saved);
        syncButton.setEnabled(false);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        log.setText("");
        new Thread(() -> {
            try { syncAll(v); }
            catch (Exception ex) { say("Failed: " + ex.getMessage()); }
            runOnUiThread(() -> {
                syncButton.setEnabled(true);
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            });
        }).start();
    }

    private void syncAll(String[] v) throws IOException {
        String root = DocumentsContract.getTreeDocumentId(tree);
        if (find(root, "nand") == null) { syncPeanuts(v, root); return; }
        String dat = find(root, "nand/system/save/8000000000000010/su/avators/profiles.dat");
        if (dat == null) throw new IOException("No profiles found. Choose the folder that contains nand.");
        byte[] raw = new byte[0x650];
        try (DataInputStream in = new DataInputStream(open(dat))) { in.readFully(raw); }
        // 0x10 header, 8 records of 0xC8: uuid at 0, nickname at 0x28 (see platform_linux/eden.c)
        String classic = null, newer = null;
        for (int i = 0; i < 8 && classic == null; i++) {
            int u = 0x10 + i * 0xC8, end = u + 0x28;
            while (end < u + 0x48 && raw[end] != 0) end++;
            if (!new String(raw, u + 0x28, end - u - 0x28, "UTF-8").equals(v[4])) continue;
            StringBuilder rev = new StringBuilder(), fwd = new StringBuilder();
            for (int k = 0; k < 16; k++) {
                rev.append(String.format("%02X", raw[u + 15 - k]));
                fwd.append(String.format("%02x", raw[u + k]));
            }
            classic = "nand/user/save/0000000000000000/" + rev;
            newer = "nand/user/save/account/" + fwd;
        }
        if (classic == null) throw new IOException("No Eden profile called " + v[4]);
        Map<String, String> saves = new TreeMap<>();
        for (String[] layout : new String[][] {{classic, ""}, {newer, "/0"}}) {
            String dir = find(root, layout[0]);
            if (dir == null) continue;
            for (Map.Entry<String, String[]> c : list(dir).entrySet()) {
                if (!c.getKey().matches("[0-9A-Fa-f]{16}")) continue;
                String id = find(c.getValue()[0], layout[1]);
                if (id != null) saves.put(c.getKey().toUpperCase(Locale.ROOT), id);
            }
        }
        String alias = alias(v[5].isEmpty() ? v[4] : v[5]);
        if (saves.isEmpty()) say("No saves yet. Start each game once in Eden.");
        for (Map.Entry<String, String> s : saves.entrySet())
            say(s.getKey() + ": " + syncOne(v, s.getKey() + "_" + alias, s.getValue()));
    }

    /** Peanuts Native's saves folder: one folder per title ID, account save files directly inside. */
    private void syncPeanuts(String[] v, String root) throws IOException {
        if (v[5].isEmpty()) throw new IOException("Enter the shared name your Switch uses.");
        String alias = alias(v[5]);
        Map<String, String[]> all = list(root);
        int found = 0;
        for (Map.Entry<String, String[]> c : new TreeMap<>(all).entrySet()) {
            String name = c.getKey();
            if (!name.matches("[0-9A-Fa-f]{16}") || !Document.MIME_TYPE_DIR.equals(c.getValue()[1])) continue;
            found++;
            String id = name.toUpperCase(Locale.ROOT);
            // Peanuts leaves these beside a save while a restore is unfinished
            if (all.containsKey(name + ".restore-set") || all.containsKey(name + ".pend1") || all.containsKey(name + ".pend2"))
                say(id + ": skipped, start the game in Peanuts to finish its restore");
            else say(id + ": " + syncOne(v, id + "_" + alias, c.getValue()[0]));
        }
        if (found == 0) say("No saves in this folder. Set it as Peanuts' Saves folder and start a game once.");
    }

    private static String alias(String name) {
        return name.toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9._-]", "_").replaceFirst("^\\.", "_");
    }

    private String syncOne(String[] v, String key, String live) throws IOException {
        File base = getExternalFilesDir(null);
        File work = new File(base, "work/" + key), state = new File(base, "state/" + Integer.toHexString(tree.toString().hashCode()) + "/" + key);
        mirror(live, work);
        state.mkdirs();
        // an interrupted download is redone without a backup, so keep one here
        if (new File(state, "pending").exists()) mirror(live, new File(state, "recovery-" + System.currentTimeMillis()));
        Map<String, String> before = snapshot(work);
        String result = nativeSync(new String[] {v[0], v[1], v[2], v[3], key, work.getPath(), state.getPath()},
                new Hooks() {
                    public int conflict(String message) { return ask(message); }
                    public boolean writeBack() {
                        try {
                            File check = new File(base, "check/" + key);
                            mirror(live, check);
                            boolean same = snapshot(check).equals(before);
                            delete(check);
                            if (same) apply(work, live);
                            return same;
                        } catch (Exception ex) { say("Write failed: " + ex.getMessage()); return false; }
                    }
                });
        delete(work);
        return result;
    }

    /** Blocks the sync thread. 1 = push, 2 = pull, 0 = skip (matches ss_action). */
    private int ask(String message) {
        BlockingQueue<Integer> answer = new ArrayBlockingQueue<>(1);
        runOnUiThread(() -> new AlertDialog.Builder(this).setTitle("Conflict: " + message.split("\n")[0])
                .setMessage(message).setCancelable(false)
                .setPositiveButton("Keep this device's", (d, w) -> answer.add(1))
                .setNegativeButton("Take the hub's", (d, w) -> answer.add(2))
                .setNeutralButton("Skip", (d, w) -> answer.add(0)).show());
        try { return answer.take(); } catch (InterruptedException e) { return 0; }
    }

    /* ---- Storage Access Framework ---- */
    private Uri uri(String id) { return DocumentsContract.buildDocumentUriUsingTree(tree, id); }

    /** name -> {document id, mime type}. Throws rather than report a folder as empty. */
    private Map<String, String[]> list(String id) throws IOException {
        Map<String, String[]> out = new HashMap<>();
        String[] cols = {Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE};
        try (Cursor c = getContentResolver().query(
                DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), cols, null, null, null)) {
            if (c == null) throw new IOException("Cannot read the Eden folder");
            while (c.moveToNext()) out.put(c.getString(0), new String[] {c.getString(1), c.getString(2)});
        }
        return out;
    }

    private String find(String id, String path) throws IOException {
        for (String part : path.split("/")) {
            if (part.isEmpty()) continue;
            String[] child = list(id).get(part);
            if (child == null) return null;
            id = child[0];
        }
        return id;
    }

    private InputStream open(String id) throws IOException { return getContentResolver().openInputStream(uri(id)); }

    private void mirror(String id, File to) throws IOException {
        delete(to);
        copyOut(id, to);
    }

    private void copyOut(String id, File to) throws IOException {
        if (!to.isDirectory() && !to.mkdirs()) throw new IOException("Cannot create " + to);
        for (Map.Entry<String, String[]> c : list(id).entrySet()) {
            File f = new File(to, c.getKey());
            if (c.getKey().equals(SIZE_FILE)) continue;
            if (Document.MIME_TYPE_DIR.equals(c.getValue()[1])) copyOut(c.getValue()[0], f);
            else try (InputStream in = open(c.getValue()[0]); OutputStream out = new FileOutputStream(f)) {
                copy(in, out);
            }
        }
    }

    /** Make the live folder match src: write everything first, delete extras afterwards. */
    private void apply(File src, String dir) throws IOException {
        Map<String, String[]> have = list(dir);
        File[] files = src.listFiles();
        if (files == null) throw new IOException("Cannot read " + src);
        for (File f : files) {
            String[] old = have.remove(f.getName());
            boolean isDir = f.isDirectory();
            if (old != null && isDir != Document.MIME_TYPE_DIR.equals(old[1])) {
                remove(old[0]);
                old = null;
            }
            String id = old != null ? old[0] : null;
            if (id == null) {
                Uri made = DocumentsContract.createDocument(getContentResolver(), uri(dir),
                        isDir ? Document.MIME_TYPE_DIR : "application/octet-stream", f.getName());
                if (made == null) throw new IOException("Cannot create " + f.getName());
                id = DocumentsContract.getDocumentId(made);
                if (!list(dir).containsKey(f.getName())) throw new IOException("Eden renamed " + f.getName());
            }
            if (isDir) apply(f, id);
            else try (InputStream in = new FileInputStream(f);
                      OutputStream out = getContentResolver().openOutputStream(uri(id), "wt")) {
                copy(in, out);
            }
        }
        for (Map.Entry<String, String[]> extra : have.entrySet())
            if (!extra.getKey().equals(SIZE_FILE)) remove(extra.getValue()[0]);
    }

    private void remove(String id) throws IOException {
        if (!DocumentsContract.deleteDocument(getContentResolver(), uri(id))) throw new IOException("Cannot delete");
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }

    private static Map<String, String> snapshot(File root) throws IOException {
        Map<String, String> out = new TreeMap<>();
        File[] files = root.listFiles();
        if (files == null) throw new IOException("Cannot read " + root);
        for (File f : files) {
            if (f.isDirectory())
                for (Map.Entry<String, String> e : snapshot(f).entrySet()) out.put(f.getName() + "/" + e.getKey(), e.getValue());
            else try (InputStream in = new FileInputStream(f)) {
                java.security.MessageDigest md = java.security.MessageDigest.getInstance("SHA-256");
                byte[] buf = new byte[65536];
                for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n);
                out.put(f.getName(), Arrays.toString(md.digest()));
            } catch (java.security.NoSuchAlgorithmException e) { throw new IOException(e); }
        }
        return out;
    }

    private static void delete(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) delete(k);
        f.delete();
    }
}
