package com.rafaelngp.psbox;

import android.app.Activity;
import android.app.ActivityOptions;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.Window;

import java.lang.ref.WeakReference;

/**
 * Lightweight non-SDL trampoline Activity that receives MAIN/LAUNCHER intents.
 *
 * On dual-screen handhelds (e.g. Anbernic RG DS on Stock, GammaOS, or GammaOS Nano
 * where Display 0 is the bottom touchscreen and Display 2 is the top display),
 * this starts MainActivity (SDLActivity) directly on the top display in its own
 * STANDARD task. That avoids moving a HOME task across displays (which on GammaOS
 * Nano minimal-boot spawns a duplicate SDLActivity and kills the process) and
 * ensures MainActivity always opens on the top screen while SmartGlassActivity
 * opens on the bottom touchscreen.
 */
public class LauncherActivity extends Activity {
    private static final String TAG = "PSBoxLauncher";
    private static volatile WeakReference<LauncherActivity> sInstance = new WeakReference<>(null);
    private final Handler mHandler = new Handler(Looper.getMainLooper());
    private boolean mDispatched = false;

    public static void finishIfRunning() {
        LauncherActivity inst = sInstance.get();
        if (inst != null && !inst.isFinishing() && !inst.isDestroyed()) {
            inst.runOnUiThread(() -> {
                try {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
                        inst.finishAndRemoveTask();
                    } else {
                        inst.finish();
                    }
                    inst.overridePendingTransition(0, 0);
                } catch (Throwable ignored) {
                }
            });
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sInstance = new WeakReference<>(this);

        Window win = getWindow();
        if (win != null) {
            win.getDecorView().setBackgroundColor(Color.parseColor("#0b0d10"));
        }

        dispatchToMain(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        dispatchToMain(intent);
    }

    private Display findTopSecondaryDisplay() {
        DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return null;

        Display[] presentation = dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        if (presentation != null) {
            for (Display d : presentation) {
                if (d != null && d.isValid() && d.getState() != Display.STATE_OFF
                        && d.getDisplayId() != Display.DEFAULT_DISPLAY) {
                    return d;
                }
            }
        }
        Display[] all = dm.getDisplays();
        if (all != null) {
            for (Display d : all) {
                if (d != null && d.isValid() && d.getState() != Display.STATE_OFF
                        && d.getDisplayId() != Display.DEFAULT_DISPLAY) {
                    return d;
                }
            }
        }
        return null;
    }

    private void dispatchToMain(Intent sourceIntent) {
        if (mDispatched) return;
        mDispatched = true;

        Intent mainIntent = new Intent(this, MainActivity.class);
        if (sourceIntent != null && sourceIntent.getExtras() != null) {
            mainIntent.putExtras(sourceIntent.getExtras());
        }
        mainIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);

        Display topDisplay = null;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            topDisplay = findTopSecondaryDisplay();
        }

        if (topDisplay != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            int targetId = topDisplay.getDisplayId();
            try {
                ActivityOptions opts = ActivityOptions.makeBasic();
                opts.setLaunchDisplayId(targetId);
                startActivity(mainIntent, opts.toBundle());
                overridePendingTransition(0, 0);
                Log.i(TAG, "Launched MainActivity directly on top display " + targetId
                        + " (" + topDisplay.getName() + ")");
                // Finish once MainActivity/SmartGlass take over, with a safety timeout so
                // this trampoline never lingers on Display 0.
                mHandler.postDelayed(LauncherActivity::finishIfRunning, 1500L);
                return;
            } catch (Throwable t) {
                Log.w(TAG, "Failed launching MainActivity on display " + targetId
                        + ", falling back to default display: " + t.getMessage());
            }
        }

        // Single-screen device (or fallback): launch MainActivity on current display and finish immediately.
        try {
            startActivity(mainIntent);
            overridePendingTransition(0, 0);
        } catch (Throwable t) {
            Log.e(TAG, "Failed launching MainActivity: " + t.getMessage());
        }
        finishIfRunning();
    }

    @Override
    protected void onDestroy() {
        mHandler.removeCallbacksAndMessages(null);
        if (sInstance.get() == this) {
            sInstance = new WeakReference<>(null);
        }
        super.onDestroy();
    }
}
