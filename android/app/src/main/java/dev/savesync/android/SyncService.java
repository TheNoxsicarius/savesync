package dev.savesync.android;

import android.app.*;
import android.app.job.JobScheduler;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.os.*;

/** Stays running so it can react to the screen turning off. */
public class SyncService extends Service {
    private static final String SYNC = "sync", CHANNEL = "background";

    private final BroadcastReceiver screenOff = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) { syncSoon(); }
    };

    static void apply(Context c, boolean on) {
        c.getSystemService(JobScheduler.class).cancel(1); // periodic job from the previous version
        Intent i = new Intent(c, SyncService.class);
        if (on) c.startForegroundService(i);
        else {
            c.getSystemService(AlarmManager.class).cancel(alarm(c));
            c.stopService(i);
        }
    }

    private static PendingIntent alarm(Context c) {
        return PendingIntent.getForegroundService(c, 0,
                new Intent(c, SyncService.class).setAction(SYNC), PendingIntent.FLAG_IMMUTABLE);
    }

    @Override public void onCreate() {
        super.onCreate();
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Background sync",
                NotificationManager.IMPORTANCE_LOW));
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_sync)
                .setContentTitle("SaveSync is watching for screen off")
                .setContentIntent(PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                        PendingIntent.FLAG_IMMUTABLE))
                .build();
        if (Build.VERSION.SDK_INT >= 34) startForeground(2, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(2, n);
        registerReceiver(screenOff, new IntentFilter(Intent.ACTION_SCREEN_OFF));
    }

    @Override public int onStartCommand(Intent i, int flags, int id) {
        if (i != null && SYNC.equals(i.getAction())) syncSoon();
        return START_STICKY;
    }

    private void syncSoon() {
        PowerManager power = getSystemService(PowerManager.class);
        PowerManager.WakeLock lock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "savesync:sync");
        lock.acquire(10 * 60 * 1000L);
        new Thread(() -> {
            try {
                Thread.sleep(20000); // let a game finish writing
                // screen on may mean a game is running: leave its saves alone
                if (power.isInteractive()) return;
                if (getSystemService(ConnectivityManager.class).isActiveNetworkMetered())
                    SyncJob.record(this, "Skipped: the network is metered.");
                else SyncJob.background(this);
                // again later, to pick up saves from other devices while the screen stays off
                getSystemService(AlarmManager.class).setAndAllowWhileIdle(AlarmManager.ELAPSED_REALTIME_WAKEUP,
                        SystemClock.elapsedRealtime() + 15 * 60 * 1000L, alarm(this));
            } catch (InterruptedException ignored) {
            } finally { if (lock.isHeld()) lock.release(); }
        }).start();
    }

    @Override public void onDestroy() { unregisterReceiver(screenOff); super.onDestroy(); }
    @Override public IBinder onBind(Intent i) { return null; }
}
