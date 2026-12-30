package com.rafaelngp.psbox;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

/**
 * Lightweight Foreground Service (mediaPlayback) that keeps PSBox's UID out of
 * Android 15+ background eBPF network / DNS restriction while streaming or
 * waiting in a GeForce NOW / xCloud queue.
 */
public class StreamKeepAliveService extends Service {
    private static final String TAG = "PSBox";
    private static final String CHANNEL_ID = "psbox_stream_keepalive";
    private static final int NOTIFICATION_ID = 1901;

    public static final String EXTRA_TITLE = "title";
    public static final String EXTRA_DETAIL = "detail";

    private static final Object sLock = new Object();
    private static StreamKeepAliveService sInstance = null;
    private static volatile boolean sRunning = false;
    private static volatile boolean sDesiredActive = false;
    private static boolean sStartPending = false;
    private static String sLatestTitle = "PSBox Cloud Gaming";
    private static String sLatestDetail = "Cloud session active";

    public static boolean isRunning() {
        return sRunning;
    }

    public static boolean isActiveOrStarting() {
        return sRunning || sDesiredActive;
    }

    public static void startOrUpdate(Context ctx, String title, String detail) {
        if (ctx == null) return;
        Context app = ctx.getApplicationContext();
        String safeTitle = (title != null && !title.isEmpty()) ? title : "PSBox Cloud Gaming";
        String safeDetail = (detail != null && !detail.isEmpty()) ? detail : "Cloud session active";

        boolean shouldUpdateInPlace = false;
        boolean shouldStartService = false;
        synchronized (sLock) {
            sDesiredActive = true;
            sLatestTitle = safeTitle;
            sLatestDetail = safeDetail;
            if (sRunning) {
                shouldUpdateInPlace = true;
            } else if (!sStartPending) {
                sStartPending = true;
                shouldStartService = true;
            }
        }

        if (shouldUpdateInPlace) {
            // Update notification in place without triggering a new startForegroundService
            // call if the app is currently minimized.
            try {
                NotificationManager nm = (NotificationManager) app.getSystemService(Context.NOTIFICATION_SERVICE);
                if (nm != null) {
                    ensureChannel(nm);
                    nm.notify(NOTIFICATION_ID, buildNotification(app, safeTitle, safeDetail));
                    return;
                }
            } catch (Throwable t) {
                Log.w(TAG, "StreamKeepAliveService: in-place notification update failed: " + t.getMessage());
            }
            return;
        }

        if (!shouldStartService) {
            // A startForegroundService() intent is already in flight; onStartCommand()
            // will pick up sLatestTitle / sLatestDetail without a duplicate start call.
            return;
        }

        Intent intent = new Intent(app, StreamKeepAliveService.class);
        intent.putExtra(EXTRA_TITLE, safeTitle);
        intent.putExtra(EXTRA_DETAIL, safeDetail);
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                app.startForegroundService(intent);
            } else {
                app.startService(intent);
            }
        } catch (Throwable t) {
            synchronized (sLock) {
                sStartPending = false;
                if (!sRunning) {
                    sDesiredActive = false;
                }
            }
            Log.w(TAG, "StreamKeepAliveService: start failed: " + t.getMessage());
        }
    }

    public static void stop(Context ctx) {
        if (ctx == null) return;
        boolean shouldStopNow;
        synchronized (sLock) {
            sDesiredActive = false;
            // On Android 12+, calling stopService() before a pending startForegroundService()
            // has executed startForeground() can trigger ForegroundServiceDidNotStartInTimeException.
            // If start is still pending and not yet running, let onStartCommand() call
            // startForeground() and immediately stopSelf().
            // When stopping a running service, clear sRunning immediately so a rapid
            // follow-up startOrUpdate() invokes startForegroundService() rather than only
            // updating a notification on a service already queued for destruction.
            shouldStopNow = sRunning && !sStartPending;
            if (shouldStopNow) {
                sRunning = false;
            }
        }
        if (!shouldStopNow) return;
        Context app = ctx.getApplicationContext();
        try {
            app.stopService(new Intent(app, StreamKeepAliveService.class));
        } catch (Throwable t) {
            Log.w(TAG, "StreamKeepAliveService: stop failed: " + t.getMessage());
        }
    }

    private static void ensureChannel(NotificationManager nm) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel ch = nm.getNotificationChannel(CHANNEL_ID);
            if (ch == null) {
                ch = new NotificationChannel(
                    CHANNEL_ID,
                    "Cloud Streaming Session",
                    NotificationManager.IMPORTANCE_LOW
                );
                ch.setDescription("Keeps cloud gaming streams and queues connected in the background");
                ch.setShowBadge(false);
                ch.setSound(null, null);
                ch.enableVibration(false);
                nm.createNotificationChannel(ch);
            }
        }
    }

    private static Notification buildNotification(Context ctx, String title, String detail) {
        Intent launch = new Intent(ctx, MainActivity.class);
        launch.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        int piFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            piFlags |= PendingIntent.FLAG_IMMUTABLE;
        }
        PendingIntent contentIntent = PendingIntent.getActivity(ctx, 0, launch, piFlags);

        Notification.Builder builder = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            ? new Notification.Builder(ctx, CHANNEL_ID)
            : new Notification.Builder(ctx);
        builder.setSmallIcon(R.mipmap.ic_launcher_foreground)
               .setContentTitle(title)
               .setContentText(detail)
               .setOngoing(true)
               .setOnlyAlertOnce(true)
               .setContentIntent(contentIntent);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            builder.setCategory(Notification.CATEGORY_SERVICE);
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        }
        return builder.build();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String title;
        String detail;
        boolean desired;
        synchronized (sLock) {
            title = sLatestTitle;
            detail = sLatestDetail;
            desired = sDesiredActive;
        }
        if ((title == null || title.isEmpty()) && intent != null) {
            title = intent.getStringExtra(EXTRA_TITLE);
        }
        if ((detail == null || detail.isEmpty()) && intent != null) {
            detail = intent.getStringExtra(EXTRA_DETAIL);
        }
        if (title == null || title.isEmpty()) title = "PSBox Cloud Gaming";
        if (detail == null || detail.isEmpty()) detail = "Cloud session active";

        try {
            NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
            if (nm != null) {
                ensureChannel(nm);
            }
            Notification notification = buildNotification(this, title, detail);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            boolean stillDesired;
            synchronized (sLock) {
                sStartPending = false;
                stillDesired = sDesiredActive;
                sRunning = stillDesired;
                sInstance = stillDesired ? this : null;
            }
            if (!stillDesired) {
                Log.i(TAG, "StreamKeepAliveService stopped immediately after deferred cancel");
                stopSelf(startId);
                MainActivity.refreshWifiLock();
                return START_NOT_STICKY;
            }
            Log.i(TAG, "StreamKeepAliveService active (" + detail + ")");
            MainActivity.refreshWifiLock();
        } catch (Throwable t) {
            synchronized (sLock) {
                sStartPending = false;
                sRunning = false;
                if (sInstance == this) {
                    sInstance = null;
                }
            }
            Log.w(TAG, "StreamKeepAliveService: startForeground failed: " + t.getMessage());
            stopSelf(startId);
            MainActivity.refreshWifiLock();
        }
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        synchronized (sLock) {
            if (sInstance == this) {
                sInstance = null;
                sRunning = false;
            }
            if (!sDesiredActive) {
                sStartPending = false;
            }
        }
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                stopForeground(STOP_FOREGROUND_REMOVE);
            } else {
                @SuppressWarnings("deprecation")
                boolean remove = true;
                stopForeground(remove);
            }
        } catch (Throwable ignored) {
        }
        MainActivity.refreshWifiLock();
        Log.i(TAG, "StreamKeepAliveService stopped");
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
