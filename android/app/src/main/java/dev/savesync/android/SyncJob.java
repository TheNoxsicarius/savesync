package dev.savesync.android;

import android.app.*;
import android.app.job.*;
import android.content.*;
import android.os.PowerManager;

public class SyncJob extends JobService {
    private static final int PERIODIC = 1, RESOLVE = 2;
    private static final String CHANNEL = "conflicts";

    static void schedule(Context c, boolean on) {
        JobScheduler js = c.getSystemService(JobScheduler.class);
        if (!on) { js.cancel(PERIODIC); return; }
        if (js.getPendingJob(PERIODIC) != null) return;
        js.schedule(new JobInfo.Builder(PERIODIC, new ComponentName(c, SyncJob.class))
                .setPeriodic(15 * 60 * 1000L).setPersisted(true)
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_UNMETERED).build());
    }

    static void resolveNow(Context c) {
        c.getSystemService(JobScheduler.class).schedule(
                new JobInfo.Builder(RESOLVE, new ComponentName(c, SyncJob.class))
                        .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).build());
    }

    @Override public boolean onStartJob(JobParameters params) {
        // screen on may mean a game is running: leave its saves alone
        if (params.getJobId() == PERIODIC && getSystemService(PowerManager.class).isInteractive()) return false;
        new Thread(() -> {
            SharedPreferences p = Syncer.prefs(this);
            StringBuilder out = new StringBuilder("Last background sync: "
                    + java.text.DateFormat.getDateTimeInstance().format(new java.util.Date()) + "\n");
            Syncer.run(this, new Syncer.Ui() {
                public void say(String line) { out.append(line).append('\n'); }
                public int conflict(String key, String fp, String message) {
                    // an answer counts only for the exact conflict it was shown for
                    String a = p.getString("answer." + key, "");
                    if (a.startsWith(fp + ":")) {
                        p.edit().remove("answer." + key).apply();
                        return a.endsWith("1") ? 1 : 2;
                    }
                    notifyConflict(key, fp, message);
                    return 0;
                }
            });
            p.edit().putString("last", out.toString()).apply();
            jobFinished(params, false);
        }).start();
        return true;
    }

    @Override public boolean onStopJob(JobParameters params) { return true; }

    private void notifyConflict(String key, String fp, String message) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Save conflicts",
                NotificationManager.IMPORTANCE_HIGH));
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        nm.notify(key, 1, new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_sync)
                .setContentTitle("Save conflict")
                .setContentText(key)
                .setStyle(new Notification.BigTextStyle().bigText(message))
                .setContentIntent(open).setOnlyAlertOnce(true)
                .addAction(choice(key, fp, 1, "Keep this device's"))
                .addAction(choice(key, fp, 2, "Take the hub's"))
                .build());
    }

    private Notification.Action choice(String key, String fp, int choice, String label) {
        Intent i = new Intent(this, ConflictReceiver.class)
                .setData(android.net.Uri.fromParts("savesync", key, String.valueOf(choice)))
                .putExtra("key", key).putExtra("answer", fp + ":" + choice);
        PendingIntent pi = PendingIntent.getBroadcast(this, 0, i,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        return new Notification.Action.Builder(null, label, pi).build();
    }
}
