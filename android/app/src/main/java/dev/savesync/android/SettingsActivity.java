package dev.savesync.android;

import android.app.*;
import android.content.*;
import android.os.Bundle;
import android.widget.*;
import android.Manifest;
import android.net.Uri;

public class SettingsActivity extends Activity {
    private final EditText[] fields = new EditText[Syncer.KEYS.length];
    private Switch auto;
    private TextView folder;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        setTitle("Settings");
        SharedPreferences p = Syncer.prefs(this);
        LinearLayout col = MainActivity.column(this);
        for (int i = 0; i < fields.length; i++) {
            TextView t = new TextView(this);
            t.setText(Syncer.LABELS[i]);
            fields[i] = new EditText(this);
            fields[i].setSingleLine();
            fields[i].setText(p.getString(Syncer.KEYS[i], Syncer.DEFAULTS[i]));
            col.addView(t);
            col.addView(fields[i]);
        }
        MainActivity.button(col, "Choose Eden or Peanuts saves folder",
                () -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), 1));
        folder = new TextView(this);
        col.addView(folder);
        showFolder();
        auto = new Switch(this);
        auto.setText("Sync in the background while the screen is off");
        auto.setChecked(p.getBoolean("auto", false));
        auto.setOnCheckedChangeListener((s, on) -> {
            if (on && android.os.Build.VERSION.SDK_INT >= 33)
                requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 2);
        });
        col.addView(auto);
        MainActivity.button(col, "Allow running in the background (battery)", () -> startActivity(new Intent(
                android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                Uri.parse("package:" + getPackageName()))));
    }

    private void showFolder() {
        String t = Syncer.prefs(this).getString("tree", null);
        folder.setText(t == null ? "No folder chosen" : "Folder: " + Uri.decode(Uri.parse(t).getLastPathSegment()));
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        if (res != RESULT_OK || data == null) return;
        getContentResolver().takePersistableUriPermission(data.getData(),
                Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        Syncer.prefs(this).edit().putString("tree", data.getData().toString()).apply();
        showFolder();
    }

    @Override protected void onPause() {
        super.onPause();
        SharedPreferences.Editor e = Syncer.prefs(this).edit();
        for (int i = 0; i < fields.length; i++) e.putString(Syncer.KEYS[i], fields[i].getText().toString().trim());
        e.putBoolean("auto", auto.isChecked()).apply();
        SyncService.apply(this, auto.isChecked());
    }
}
