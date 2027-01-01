package dev.savesync.android;

import android.app.*;
import android.content.*;
import android.os.Bundle;
import android.widget.*;
import android.view.WindowManager;
import java.util.concurrent.*;

public class MainActivity extends Activity {
    private TextView log;
    private Button sync;

    static LinearLayout column(Activity a) {
        LinearLayout col = new LinearLayout(a);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(32, 32, 32, 32);
        ScrollView scroll = new ScrollView(a);
        scroll.addView(col);
        a.setContentView(scroll);
        return col;
    }

    static Button button(LinearLayout col, String text, Runnable action) {
        Button b = new Button(col.getContext());
        b.setText(text);
        b.setOnClickListener(v -> action.run());
        col.addView(b);
        return b;
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout col = column(this);
        sync = button(col, "Sync now (close your games first)", this::start);
        button(col, "Settings", () -> startActivity(new Intent(this, SettingsActivity.class)));
        log = new TextView(this);
        col.addView(log);
    }

    @Override protected void onResume() {
        super.onResume();
        if (sync.isEnabled()) log.setText(Syncer.prefs(this).getString("last", "Not synced in the background yet."));
    }

    private void say(String s) { runOnUiThread(() -> log.append(s + "\n")); }

    private void start() {
        sync.setEnabled(false);
        log.setText("");
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            Syncer.run(this, new Syncer.Ui() {
                public void say(String line) { MainActivity.this.say(line); }
                public int conflict(String key, String fp, String message) {
                    int choice = ask(message);
                    if (choice != 0) getSystemService(NotificationManager.class).cancel(key, 1);
                    return choice;
                }
            });
            runOnUiThread(() -> {
                sync.setEnabled(true);
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            });
        }).start();
    }

    private int ask(String message) {
        BlockingQueue<Integer> answer = new ArrayBlockingQueue<>(1);
        runOnUiThread(() -> {
            if (isDestroyed()) { answer.add(0); return; }
            new AlertDialog.Builder(this).setTitle("Save conflict").setMessage(message).setCancelable(false)
                    .setPositiveButton("Keep this device's", (d, w) -> answer.add(1))
                    .setNegativeButton("Take the hub's", (d, w) -> answer.add(2))
                    .setNeutralButton("Skip", (d, w) -> answer.add(0)).show();
        });
        // never hold the sync lock forever if the screen goes away
        try { Integer c = answer.poll(5, TimeUnit.MINUTES); return c == null ? 0 : c; }
        catch (InterruptedException e) { return 0; }
    }
}
