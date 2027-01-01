package dev.savesync.android;

import android.app.NotificationManager;
import android.content.*;

public class ConflictReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        String key = i.getStringExtra("key");
        Syncer.prefs(c).edit().putString("answer." + key, i.getStringExtra("answer")).apply();
        c.getSystemService(NotificationManager.class).cancel(key, 1);
        SyncJob.resolveNow(c);
    }
}
