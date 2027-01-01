package com.rafaelngp.psbox;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityOptions;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.hardware.display.DisplayManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.util.Log;
import android.view.Display;
import android.view.DisplayCutout;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

public class MainActivity extends SDLActivity {
    private static final String TAG = "PSBox";
    private static final int PERMISSION_REQUEST_BT = 1001;
    private static final int PERMISSION_REQUEST_AUDIO = 1002;

    private static volatile boolean sStreamingActive = false;
    private static volatile boolean sIsForeground = false;
    private static WifiManager.WifiLock sWifiLock = null;
    private static volatile String sPendingUpdateApkPath = null;

    private static native void setWatchdogSuspended(boolean suspended);
    private static native void nativeOnSystemKeyboardResult(boolean accepted, String text);
    private static AlertDialog sKeyboardDialog = null;

    private static volatile MainActivity sMainInstance = null;
    private static volatile boolean sInitialTopMoveDone = false;
    private DisplayManager mDisplayManager = null;
    private int mSecondaryDisplayId = Display.INVALID_DISPLAY;
    private boolean mBrowserOnSecondary = false;
    private final Handler mUiHandler = new Handler(Looper.getMainLooper());
    private final Runnable mDeferredSecondaryUpdate = () -> updateSecondaryDisplay();
    private final DisplayManager.DisplayListener mDisplayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {
            runOnUiThread(() -> scheduleSecondaryDisplayUpdate(150L));
        }

        @Override
        public void onDisplayRemoved(int displayId) {
            runOnUiThread(() -> {
                if (displayId == mSecondaryDisplayId) {
                    dismissSecondaryDisplay();
                }
                scheduleSecondaryDisplayUpdate(150L);
            });
        }

        @Override
        public void onDisplayChanged(int displayId) {
            runOnUiThread(() -> scheduleSecondaryDisplayUpdate(150L));
        }
    };

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override
    protected String[] getArguments() {
        String selftest = getIntent().getStringExtra("selftest");
        if (selftest != null && !selftest.isEmpty()) {
            return new String[] { "--selftest", selftest };
        }
        return new String[0];
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sMainInstance = this;
        if (getWindow() != null) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
        configureEdgeToEdgeAndCutout();
        setImmersiveFullscreen();
        disableDefaultFocusHighlight();
        setDisplayRefreshRate(60.0f);
        checkAndRequestStartupPermissions();
        initSecondaryDisplaySupport();
        // On dual-screen handhelds (e.g. Anbernic RG DS where Display 0 is the bottom touchscreen
        // and Display 2 is the top display), move MainActivity directly to the top display on cold
        // start so games, Loft, and TCG always open on the top screen with zero flicker.
        // Skip on GammaOS Nano minimal-boot where MainActivity is launched as the HOME task:
        // starting a STANDARD MainActivity across displays creates a duplicate SDLActivity
        // instance which triggers SDLActivity's System.exit(0) and strands the device on black screen.
        if (!sInitialTopMoveDone && !isGammaOsMinimalBoot()
                && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && getCurrentDisplayId() == Display.DEFAULT_DISPLAY) {
            Display sec = findSecondaryDisplay();
            if (sec != null && sec.getDisplayId() != Display.DEFAULT_DISPLAY) {
                sInitialTopMoveDone = true;
                mUiHandler.post(this::swapScreens);
            }
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!SDLActivity.mBrokenLibraries) {
            setWatchdogSuspended(false);
        }
        sIsForeground = true;
        updateWifiLock();
        setImmersiveFullscreen();
        disableDefaultFocusHighlight();
        setDisplayRefreshRate(60.0f);
        mBrowserOnSecondary = false;
        scheduleSecondaryDisplayUpdate(250L);
        if (sPendingUpdateApkPath != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                PackageManager pm = getPackageManager();
                if (pm != null && pm.canRequestPackageInstalls()) {
                    String pending = sPendingUpdateApkPath;
                    sPendingUpdateApkPath = null;
                    installUpdateApk(pending);
                }
            }
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        mBrowserOnSecondary = false;
        scheduleSecondaryDisplayUpdate(300L);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            setImmersiveFullscreen();
            disableDefaultFocusHighlight();
            mBrowserOnSecondary = false;
            scheduleSecondaryDisplayUpdate(250L);
        }
    }

    @Override
    protected void onPause() {
        // The SDL main loop can stop before it reads the background event.
        if (!SDLActivity.mBrokenLibraries) {
            setWatchdogSuspended(true);
        }
        sIsForeground = false;
        updateWifiLock();
        super.onPause();
    }

    @Override
    public void finish() {
        dismissSecondaryDisplay();
        LauncherActivity.finishIfRunning();
        super.finish();
    }

    public static void finishAllForExit() {
        SmartGlassActivity.closeIfRunning();
        LauncherActivity.finishIfRunning();
        MainActivity act = sMainInstance;
        if (act != null && !act.isFinishing() && !act.isDestroyed()) {
            act.runOnUiThread(() -> {
                try {
                    act.dismissSecondaryDisplay();
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
                        act.finishAndRemoveTask();
                    } else {
                        act.finish();
                    }
                } catch (Throwable ignored) {
                }
            });
        }
    }

    @Override
    protected void onDestroy() {
        sStreamingActive = false;
        sIsForeground = false;
        StreamKeepAliveService.stop(this);
        updateWifiLock();
        dismissSecondaryDisplay();
        if (sMainInstance == this) {
            sMainInstance = null;
        }
        if (mDisplayManager != null) {
            try {
                mDisplayManager.unregisterDisplayListener(mDisplayListener);
            } catch (Throwable ignored) {
            }
            mDisplayManager = null;
        }
        super.onDestroy();
    }

    private void initSecondaryDisplaySupport() {
        try {
            mDisplayManager = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
            if (mDisplayManager != null) {
                mDisplayManager.registerDisplayListener(mDisplayListener, null);
            }
        } catch (Throwable t) {
            Log.w(TAG, "initSecondaryDisplaySupport failed: " + t.getMessage());
        }
    }

    private int getCurrentDisplayId() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Display cur = getDisplay();
            if (cur != null) return cur.getDisplayId();
        }
        WindowManager wm = getWindowManager();
        if (wm != null) {
            @SuppressWarnings("deprecation")
            Display cur = wm.getDefaultDisplay();
            if (cur != null) return cur.getDisplayId();
        }
        return Display.DEFAULT_DISPLAY;
    }

    private Display findSecondaryDisplay() {
        if (mDisplayManager == null) return null;
        int primaryId = getCurrentDisplayId();
        // Check ALL active displays (not just DISPLAY_CATEGORY_PRESENTATION), because
        // on dual-screen handhelds like Anbernic RG DS either Display 0 or Display 1 can
        // host the main Activity while the other display is always the companion screen.
        Display[] presentation = mDisplayManager.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        if (presentation != null) {
            for (Display d : presentation) {
                if (d != null && d.isValid() && d.getState() != Display.STATE_OFF
                        && d.getDisplayId() != primaryId) {
                    return d;
                }
            }
        }
        Display[] all = mDisplayManager.getDisplays();
        if (all != null) {
            for (Display d : all) {
                if (d != null && d.isValid() && d.getState() != Display.STATE_OFF
                        && d.getDisplayId() != primaryId) {
                    return d;
                }
            }
        }
        return null;
    }

    private void scheduleSecondaryDisplayUpdate(long delayMs) {
        mUiHandler.removeCallbacks(mDeferredSecondaryUpdate);
        mUiHandler.postDelayed(mDeferredSecondaryUpdate, delayMs);
    }

    private void updateSecondaryDisplay() {
        if (!sIsForeground || isFinishing() || isDestroyed() || mBrowserOnSecondary) return;
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return;
        int primaryId = getCurrentDisplayId();
        Display secondary = findSecondaryDisplay();
        if (secondary == null || secondary.getDisplayId() == primaryId) {
            dismissSecondaryDisplay();
            return;
        }
        int targetSecId = secondary.getDisplayId();
        if (SmartGlassActivity.getRunningDisplayId() == targetSecId) {
            mSecondaryDisplayId = targetSecId;
            LauncherActivity.finishIfRunning();
            return;
        }
        try {
            // Launch SmartGlassActivity on the other display. Unlike Presentation,
            // an Activity with setLaunchDisplayId works on BOTH Display 0 and Display 2
            // (even when Display 0 does not carry FLAG_PRESENTATION, as on Anbernic RG DS).
            Intent intent = new Intent(this, SmartGlassActivity.class);
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
            ActivityOptions opts = ActivityOptions.makeBasic();
            opts.setLaunchDisplayId(targetSecId);
            startActivity(intent, opts.toBundle());
            mSecondaryDisplayId = targetSecId;
            Log.i(TAG, "Dual-screen SmartGlassActivity launched on display " + mSecondaryDisplayId
                    + " (" + secondary.getName() + "), primary=" + primaryId);
        } catch (Throwable t) {
            Log.w(TAG, "Could not launch SmartGlassActivity on display " + targetSecId + ": " + t.getMessage());
            mSecondaryDisplayId = Display.INVALID_DISPLAY;
        }
    }

    public static void requestSwapScreens() {
        MainActivity act = sMainInstance;
        if (act != null && !act.isFinishing() && !act.isDestroyed()) {
            act.runOnUiThread(() -> act.swapScreens());
        }
    }

    public static boolean forwardGamepadKeyEvent(KeyEvent event) {
        MainActivity act = sMainInstance;
        if (act != null && !act.isFinishing() && !act.isDestroyed()) {
            act.runOnUiThread(() -> act.dispatchKeyEvent(event));
            return true;
        }
        return false;
    }

    public static boolean forwardGamepadMotionEvent(android.view.MotionEvent event) {
        MainActivity act = sMainInstance;
        if (act != null && !act.isFinishing() && !act.isDestroyed()) {
            final android.view.MotionEvent copy = android.view.MotionEvent.obtain(event);
            act.runOnUiThread(() -> {
                try {
                    act.dispatchGenericMotionEvent(copy);
                } finally {
                    copy.recycle();
                }
            });
            return true;
        }
        return false;
    }

    private static boolean isGammaOsMinimalBoot() {
        try {
            Class<?> sp = Class.forName("android.os.SystemProperties");
            java.lang.reflect.Method get = sp.getMethod("get", String.class, String.class);
            String val = (String) get.invoke(null, "sys.gammaos.minimal_boot", "0");
            return "1".equals(val);
        } catch (Throwable ignored) {
            return false;
        }
    }

    public void swapScreens() {
        Display other = findSecondaryDisplay();
        if (other == null) return;
        final int oldPrimaryId = getCurrentDisplayId();
        final int newPrimaryId = other.getDisplayId();
        Log.i(TAG, "Swapping screens: MainActivity " + oldPrimaryId + " -> " + newPrimaryId
                + ", SmartGlass -> " + oldPrimaryId);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            try {
                // 1. Move MainActivity to the other display
                Intent mainIntent = new Intent(this, MainActivity.class);
                mainIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                ActivityOptions mainOpts = ActivityOptions.makeBasic();
                mainOpts.setLaunchDisplayId(newPrimaryId);
                startActivity(mainIntent, mainOpts.toBundle());

                // 2. Move SmartGlassActivity to the previous primary display right after
                mUiHandler.postDelayed(() -> {
                    try {
                        Intent sgIntent = new Intent(this, SmartGlassActivity.class);
                        sgIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                        ActivityOptions sgOpts = ActivityOptions.makeBasic();
                        sgOpts.setLaunchDisplayId(oldPrimaryId);
                        startActivity(sgIntent, sgOpts.toBundle());
                        mSecondaryDisplayId = oldPrimaryId;
                    } catch (Throwable t) {
                        Log.w(TAG, "swapScreens SmartGlass move failed: " + t.getMessage());
                    }
                }, 300L);
            } catch (Throwable t) {
                Log.w(TAG, "swapScreens failed: " + t.getMessage());
                scheduleSecondaryDisplayUpdate(300L);
            }
        }
    }

    public static boolean openUrlOnAndroid(final String url) {
        if (url == null || url.isEmpty()) return false;
        final Context ctx = getContext();
        if (ctx == null) return false;
        try {
            final Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            if (ctx instanceof MainActivity && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                final MainActivity act = (MainActivity) ctx;
                final Display secondary = act.findSecondaryDisplay();
                if (secondary != null) {
                    act.runOnUiThread(() -> {
                        try {
                            act.mBrowserOnSecondary = true;
                            ActivityOptions opts = ActivityOptions.makeBasic();
                            opts.setLaunchDisplayId(secondary.getDisplayId());
                            act.startActivity(intent, opts.toBundle());
                            Log.i(TAG, "openUrlOnAndroid: launched browser on secondary display "
                                    + secondary.getDisplayId());
                        } catch (Throwable t) {
                            act.mBrowserOnSecondary = false;
                            act.startActivity(intent);
                        }
                    });
                    return true;
                }
            }
            ctx.startActivity(intent);
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "openUrlOnAndroid failed: " + t.getMessage());
            return false;
        }
    }

    private void dismissSecondaryDisplay() {
        mUiHandler.removeCallbacks(mDeferredSecondaryUpdate);
        SmartGlassActivity.closeIfRunning();
        mSecondaryDisplayId = Display.INVALID_DISPLAY;
    }

    // --- 1. Edge-to-Edge & Cutout Inset Configuration ---
    private void configureEdgeToEdgeAndCutout() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            Window window = getWindow();
            if (window != null) {
                WindowManager.LayoutParams lp = window.getAttributes();
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
                } else {
                    lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                }
                window.setAttributes(lp);
            }
        }
    }

    private void setImmersiveFullscreen() {
        Window window = getWindow();
        if (window == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            View decorView = window.getDecorView();
            if (decorView != null) {
                int flags = View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                          | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                          | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                          | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                          | View.SYSTEM_UI_FLAG_FULLSCREEN
                          | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY;
                decorView.setSystemUiVisibility(flags);
            }
        }
    }

    private void disableDefaultFocusHighlight() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            try {
                Window window = getWindow();
                if (window != null && window.getDecorView() != null) {
                    window.getDecorView().setDefaultFocusHighlightEnabled(false);
                }
                if (mSurface != null) {
                    mSurface.setDefaultFocusHighlightEnabled(false);
                }
                if (mLayout != null) {
                    mLayout.setDefaultFocusHighlightEnabled(false);
                }
            } catch (Exception e) {
                Log.w(TAG, "disableDefaultFocusHighlight error: " + e.getMessage());
            }
        }
    }

    public static int[] getDisplayCutoutInsets() {
        try {
            Activity activity = (Activity) getContext();
            if (activity == null) return new int[]{0, 0, 0, 0};
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                Window window = activity.getWindow();
                if (window != null && window.getDecorView() != null) {
                    WindowInsets insets = window.getDecorView().getRootWindowInsets();
                    if (insets != null) {
                        DisplayCutout cutout = insets.getDisplayCutout();
                        if (cutout != null) {
                            return new int[]{
                                cutout.getSafeInsetLeft(),
                                cutout.getSafeInsetTop(),
                                cutout.getSafeInsetRight(),
                                cutout.getSafeInsetBottom()
                            };
                        }
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "getDisplayCutoutInsets error: " + e.getMessage());
        }
        return new int[]{0, 0, 0, 0};
    }

    // --- 2. Low-Latency Wi-Fi Lock with Lifecycle Awareness ---
    public static synchronized void setLowLatencyWifi(boolean enable) {
        sStreamingActive = enable;
        updateWifiLock();
    }

    public static synchronized void refreshWifiLock() {
        updateWifiLock();
    }

    public static boolean hasActiveNetwork() {
        try {
            Context ctx = getContext();
            if (ctx == null) ctx = sMainInstance;
            if (ctx == null) return true;
            ConnectivityManager cm = (ConnectivityManager) ctx.getApplicationContext().getSystemService(Context.CONNECTIVITY_SERVICE);
            if (cm == null) return true;
            Network net = cm.getActiveNetwork();
            if (net == null) return false;
            NetworkCapabilities caps = cm.getNetworkCapabilities(net);
            if (caps == null) return false;
            return caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET);
        } catch (Exception e) {
            Log.w(TAG, "hasActiveNetwork error: " + e.getMessage());
            return true;
        }
    }

    private static synchronized void updateWifiLock() {
        try {
            Context ctx = getContext();
            if (ctx == null) ctx = sMainInstance;
            if (ctx == null) return;
            WifiManager wm = (WifiManager) ctx.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm == null) return;

            if (sStreamingActive && (sIsForeground || StreamKeepAliveService.isActiveOrStarting())) {
                if (sWifiLock == null) {
                    int mode = WifiManager.WIFI_MODE_FULL_HIGH_PERF;
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                        mode = WifiManager.WIFI_MODE_FULL_LOW_LATENCY;
                    }
                    try {
                        sWifiLock = wm.createWifiLock(mode, "PSBox:StreamingLock");
                    } catch (Exception ex) {
                        Log.w(TAG, "Failed creating low-latency wifi lock, falling back to high-perf: " + ex.getMessage());
                        sWifiLock = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "PSBox:StreamingLock");
                    }
                    if (sWifiLock != null) {
                        sWifiLock.setReferenceCounted(false);
                    }
                }
                if (sWifiLock != null && !sWifiLock.isHeld()) {
                    sWifiLock.acquire();
                    Log.i(TAG, "Wi-Fi low-latency lock acquired");
                }
            } else {
                if (sWifiLock != null && sWifiLock.isHeld()) {
                    sWifiLock.release();
                    Log.i(TAG, "Wi-Fi low-latency lock released");
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "updateWifiLock error: " + e.getMessage());
        }
    }

    // --- 2b. Foreground Service Keep-Alive for Streaming & Cloud Queues ---
    public static void setStreamForegroundService(boolean active, String title, String detail) {
        try {
            Context ctx = getContext();
            if (ctx == null) ctx = sMainInstance;
            if (ctx == null) return;
            if (active) {
                StreamKeepAliveService.startOrUpdate(ctx, title, detail);
            } else {
                StreamKeepAliveService.stop(ctx);
            }
            updateWifiLock();
        } catch (Throwable t) {
            Log.w(TAG, "setStreamForegroundService error: " + t.getMessage());
        }
    }

    // --- 3. High Refresh Rate (120Hz / 60Hz Locking) ---
    public static boolean is120HzSupported() {
        try {
            Activity activity = (Activity) getContext();
            if (activity == null) return false;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                Display display = activity.getWindowManager().getDefaultDisplay();
                for (Display.Mode mode : display.getSupportedModes()) {
                    if (mode.getRefreshRate() >= 119.0f) {
                        return true;
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "is120HzSupported error: " + e.getMessage());
        }
        return false;
    }

    public static void setDisplayRefreshRate(float targetRate) {
        Activity activity = (Activity) getContext();
        if (activity == null) return;
        activity.runOnUiThread(() -> {
            try {
                Window window = activity.getWindow();
                if (window == null) return;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                    Display display = activity.getWindowManager().getDefaultDisplay();
                    Display.Mode[] modes = display.getSupportedModes();
                    Display.Mode bestMode = null;
                    for (Display.Mode mode : modes) {
                        if (Math.abs(mode.getRefreshRate() - targetRate) < 1.0f) {
                            if (bestMode == null ||
                                (mode.getPhysicalWidth() >= bestMode.getPhysicalWidth() &&
                                 mode.getPhysicalHeight() >= bestMode.getPhysicalHeight())) {
                                bestMode = mode;
                            }
                        }
                    }
                    WindowManager.LayoutParams lp = window.getAttributes();
                    int desiredModeId = (bestMode != null) ? bestMode.getModeId() : (targetRate <= 0.0f ? 0 : lp.preferredDisplayModeId);
                    if (lp.preferredDisplayModeId != desiredModeId) {
                        lp.preferredDisplayModeId = desiredModeId;
                        if (bestMode != null) {
                            Log.i(TAG, "Locking display mode to " + bestMode.getModeId() + " (" + bestMode.getRefreshRate() + " Hz)");
                        } else if (targetRate <= 0.0f) {
                            Log.i(TAG, "Resetting display mode to default");
                        }
                        window.setAttributes(lp);
                    }
                }
            } catch (Exception e) {
                Log.w(TAG, "setDisplayRefreshRate error: " + e.getMessage());
            }
        });
    }

    // --- 4. Runtime Permissions Flow ---
    private void checkAndRequestStartupPermissions() {
        List<String> perms = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
                perms.add(Manifest.permission.BLUETOOTH_CONNECT);
            }
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED) {
                perms.add(Manifest.permission.BLUETOOTH_SCAN);
            }
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                perms.add(Manifest.permission.POST_NOTIFICATIONS);
            }
        }
        if (!perms.isEmpty()) {
            Log.i(TAG, "Requesting startup permissions: " + perms);
            requestPermissions(perms.toArray(new String[0]), PERMISSION_REQUEST_BT);
        }
    }

    public static boolean hasRecordAudioPermission() {
        Activity activity = (Activity) getContext();
        if (activity == null) return false;
        return activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    public static void requestRecordAudioPermission() {
        Activity activity = (Activity) getContext();
        if (activity == null) return;
        if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            activity.requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, PERMISSION_REQUEST_AUDIO);
        }
    }

    public static boolean hasTouchscreen() {
        Activity activity = (Activity) getContext();
        if (activity == null) return false;
        PackageManager pm = activity.getPackageManager();
        if (pm == null) return false;
        boolean isTv = pm.hasSystemFeature(PackageManager.FEATURE_TELEVISION)
                    || pm.hasSystemFeature(PackageManager.FEATURE_LEANBACK);
        if (isTv) return false;
        return pm.hasSystemFeature(PackageManager.FEATURE_TOUCHSCREEN);
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == PERMISSION_REQUEST_BT) {
            for (int i = 0; i < permissions.length; i++) {
                Log.i(TAG, "Permission " + permissions[i] + ": " +
                      (grantResults.length > i && grantResults[i] == PackageManager.PERMISSION_GRANTED ? "GRANTED" : "DENIED"));
            }
        }
    }

    // --- 5. Device Vibration / Haptics ---
    private static Vibrator sVibrator = null;
    private static boolean sVibratorInitialized = false;
    private static boolean sHasVibrator = false;
    private static boolean sHasAmplitudeControl = false;

    private static VibrationEffect sEffectClick = null;
    private static VibrationEffect sEffectTick = null;
    private static VibrationEffect sEffectHeavyClick = null;

    private static synchronized Vibrator getDeviceVibrator(Context ctx) {
        if (sVibratorInitialized) return sVibrator;
        if (ctx == null) return null;
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                VibratorManager vm = (VibratorManager) ctx.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
                if (vm != null) sVibrator = vm.getDefaultVibrator();
            }
            if (sVibrator == null) {
                sVibrator = (Vibrator) ctx.getSystemService(Context.VIBRATOR_SERVICE);
            }
            if (sVibrator != null) {
                sHasVibrator = sVibrator.hasVibrator();
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    sHasAmplitudeControl = sVibrator.hasAmplitudeControl();
                }
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                sEffectClick = VibrationEffect.createPredefined(VibrationEffect.EFFECT_CLICK);
                sEffectTick = VibrationEffect.createPredefined(VibrationEffect.EFFECT_TICK);
                sEffectHeavyClick = VibrationEffect.createPredefined(VibrationEffect.EFFECT_HEAVY_CLICK);
            }
            sVibratorInitialized = true;
        } catch (Exception e) {
            Log.w(TAG, "vibrator init error: " + e.getMessage());
        }
        return sVibrator;
    }

    public static void vibrateDevice(int large, int small, int durationMs) {
        try {
            Activity activity = (Activity) getContext();
            Vibrator vib = getDeviceVibrator(activity);
            if (vib == null || !sHasVibrator) return;
            int amp = Math.max(large, (small * 3) / 4);
            if (amp <= 0 || durationMs <= 0) {
                vib.cancel();
                return;
            }
            int clampedAmp = Math.min(255, Math.max(1, amp));
            long dur = Math.min(5000L, Math.max(15L, (long) durationMs));
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                int actualAmp = sHasAmplitudeControl ? clampedAmp : VibrationEffect.DEFAULT_AMPLITUDE;
                vib.vibrate(VibrationEffect.createOneShot(dur, actualAmp));
            } else {
                vib.vibrate(dur);
            }
        } catch (Exception e) {
            // ignore
        }
    }

    public static void performHaptic(int type) {
        try {
            Activity activity = (Activity) getContext();
            if (activity == null) return;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                Vibrator vib = getDeviceVibrator(activity);
                if (vib != null && sHasVibrator) {
                    VibrationEffect effect = (type == 1) ? sEffectTick :
                                             (type == 2) ? sEffectHeavyClick :
                                                           sEffectClick;
                    if (effect != null) {
                        vib.vibrate(effect);
                        return;
                    }
                }
            }
            View decor = activity.getWindow().getDecorView();
            if (decor != null) {
                decor.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            }
        } catch (Exception ignored) {
        }
    }

    // --- 6. In-App Update APK Installation ---
    // Returns: 0 = failed, 1 = PackageInstaller launched, 2 = requesting MANAGE_UNKNOWN_APP_SOURCES permission.
    public static int installUpdateApkStatus(String apkPath) {
        try {
            Context ctx = getContext();
            if (ctx == null || apkPath == null || apkPath.isEmpty()) return 0;
            File apkFile = new File(apkPath);
            if (!apkFile.exists() || !apkFile.isFile()) {
                Log.e(TAG, "installUpdateApk: file not found: " + apkPath);
                return 0;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                PackageManager pm = ctx.getPackageManager();
                if (pm != null && !pm.canRequestPackageInstalls()) {
                    sPendingUpdateApkPath = apkPath;
                    Log.i(TAG, "installUpdateApk: requesting MANAGE_UNKNOWN_APP_SOURCES permission");
                    Intent settingsIntent = new Intent(
                        Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + ctx.getPackageName())
                    );
                    settingsIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    ctx.startActivity(settingsIntent);
                    return 2;
                }
            }
            sPendingUpdateApkPath = null;
            Uri apkUri = UpdateApkProvider.getUriForFile(apkFile);
            Intent installIntent = new Intent(Intent.ACTION_VIEW);
            installIntent.setDataAndType(apkUri, "application/vnd.android.package-archive");
            installIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(installIntent);
            Log.i(TAG, "installUpdateApk: launched package installer for " + apkUri);
            return 1;
        } catch (Exception e) {
            Log.e(TAG, "installUpdateApk error: " + e.getMessage());
            return 0;
        }
    }

    public static boolean installUpdateApk(String apkPath) {
        return installUpdateApkStatus(apkPath) != 0;
    }

    // --- 7. Native Android System Keyboard Dialog (xCloud ShowVirtualKeyboard) ---
    public static boolean showSystemKeyboard(final String title, final String initialText, final int maxLength, final int kind) {
        final Context ctx = getContext();
        if (!(ctx instanceof Activity)) return false;
        final Activity activity = (Activity) ctx;
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    if (sKeyboardDialog != null && sKeyboardDialog.isShowing()) {
                        sKeyboardDialog.dismiss();
                    }
                    final boolean[] delivered = {false};
                    final EditText edit = new EditText(activity);
                    edit.setSingleLine(true);
                    edit.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
                    int inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
                    if (kind == 1) inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD;
                    else if (kind == 2) inputType = InputType.TYPE_CLASS_NUMBER;
                    else if (kind == 3) inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS;
                    else if (kind == 4) inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
                    edit.setInputType(inputType);
                    if (maxLength > 0) {
                        edit.setFilters(new InputFilter[]{new InputFilter.LengthFilter(maxLength)});
                    }
                    if (initialText != null && !initialText.isEmpty()) {
                        edit.setText(initialText);
                        edit.setSelection(initialText.length());
                    }

                    AlertDialog.Builder builder = new AlertDialog.Builder(activity);
                    if (title != null && !title.isEmpty()) {
                        builder.setTitle(title);
                    }
                    builder.setView(edit);
                    builder.setCancelable(true);
                    builder.setPositiveButton(android.R.string.ok, new DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(DialogInterface dialog, int which) {
                            if (!delivered[0]) {
                                delivered[0] = true;
                                nativeOnSystemKeyboardResult(true, edit.getText().toString());
                            }
                        }
                    });
                    builder.setNegativeButton(android.R.string.cancel, new DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(DialogInterface dialog, int which) {
                            if (!delivered[0]) {
                                delivered[0] = true;
                                nativeOnSystemKeyboardResult(false, "");
                            }
                        }
                    });
                    builder.setOnCancelListener(new DialogInterface.OnCancelListener() {
                        @Override
                        public void onCancel(DialogInterface dialog) {
                            if (!delivered[0]) {
                                delivered[0] = true;
                                nativeOnSystemKeyboardResult(false, "");
                            }
                        }
                    });

                    final AlertDialog dialog = builder.create();
                    sKeyboardDialog = dialog;
                    edit.setOnEditorActionListener((v, actionId, event) -> {
                        if (actionId == EditorInfo.IME_ACTION_DONE ||
                            (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER && event.getAction() == KeyEvent.ACTION_DOWN)) {
                            if (!delivered[0]) {
                                delivered[0] = true;
                                nativeOnSystemKeyboardResult(true, edit.getText().toString());
                            }
                            dialog.dismiss();
                            return true;
                        }
                        return false;
                    });
                    dialog.setOnDismissListener(d -> {
                        if (sKeyboardDialog == dialog) sKeyboardDialog = null;
                        if (!delivered[0]) {
                            delivered[0] = true;
                            nativeOnSystemKeyboardResult(false, "");
                        }
                        InputMethodManager imm = (InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE);
                        if (imm != null) {
                            imm.hideSoftInputFromWindow(edit.getWindowToken(), 0);
                        }
                    });
                    if (dialog.getWindow() != null) {
                        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
                    }
                    dialog.show();
                    edit.requestFocus();
                } catch (Exception e) {
                    Log.e(TAG, "showSystemKeyboard error: " + e.getMessage());
                    nativeOnSystemKeyboardResult(false, "");
                }
            }
        });
        return true;
    }
}
