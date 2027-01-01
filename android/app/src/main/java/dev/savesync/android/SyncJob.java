package dev.savesync.android;

import android.app.*;
import android.app.job.*;
import android.content.*;

public class SyncJob extends JobService {
    private static final int RESOLVE = 2;
    private static final String CHANNEL = "conflicts";

    static void resolveNow(Context c) {
        c.getSystemService(JobScheduler.class).schedule(
                new JobInfo.Builder(RESOLVE, new ComponentName(c, SyncJob.class))
                        .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).build());
    }

    @Override public boolean onStartJob(JobParameters params) {
        new Thread(() -> { background(this); jobFinished(params, false); }).start();
        return true;
    }

    @Override public boolean onStopJob(JobParameters params) { return true; }

    static void record(Context c, String text) {
        Syncer.prefs(c).edit().putString("last", "Last background sync: "
                + java.text.DateFormat.getDateTimeInstance().format(new java.util.Date()) + "\n" + text).apply();
    }

    static void background(Context c) {
        SharedPreferences p = Syncer.prefs(c);
        StringBuilder out = new StringBuilder();
        Syncer.run(c, new Syncer.Ui() {
            public void say(String line) { out.append(line).append('\n'); }
            public int conflict(String key, String fp, String message) {
                // an answer counts only for the exact conflict it was shown for
                String a = p.getString("answer." + key, "");
                if (a.startsWith(fp + ":")) {
                    p.edit().remove("answer." + key).apply();
                    return a.endsWith("1") ? 1 : 2;
                }
                notifyConflict(c, key, fp, message);
                return 0;
            }
        });
        record(c, out.toString());
    }

    private static void notifyConflict(Context c, String key, String fp, String message) {
        NotificationManager nm = c.getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Save conflicts",
                NotificationManager.IMPORTANCE_HIGH));
        PendingIntent open = PendingIntent.getActivity(c, 0, new Intent(c, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        nm.notify(key, 1, new Notification.Builder(c, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_sync)
                .setContentTitle("Save conflict")
                .setContentText(key)
                .setStyle(new Notification.BigTextStyle().bigText(message))
                .setContentIntent(open).setOnlyAlertOnce(true)
                .addAction(choice(c, key, fp, 1, "Keep this device's"))
                .addAction(choice(c, key, fp, 2, "Take the hub's"))
                .build());
    }

    private static Notification.Action choice(Context c, String key, String fp, int choice, String label) {
        Intent i = new Intent(c, ConflictReceiver.class)
                .setData(android.net.Uri.fromParts("savesync", key, String.valueOf(choice)))
                .putExtra("key", key).putExtra("answer", fp + ":" + choice);
        PendingIntent pi = PendingIntent.getBroadcast(c, 0, i,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        return new Notification.Action.Builder(null, label, pi).build();
    }
}
