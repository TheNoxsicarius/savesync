package dev.savesync.android;

import android.content.*;

public class BootReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        if (Syncer.prefs(c).getBoolean("auto", false)) SyncService.apply(c, true);
    }
}
