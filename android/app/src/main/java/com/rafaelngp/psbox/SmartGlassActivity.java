package com.rafaelngp.psbox;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Point;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

import java.lang.ref.WeakReference;

/**
 * Companion SmartGlass Activity hosted on whichever Android display is NOT running
 * MainActivity (works symmetrically on Display 0 and Display 2 of dual-screen handhelds
 * like Anbernic RG DS, where Display 0 does not carry FLAG_PRESENTATION).
 */
public class SmartGlassActivity extends Activity {
    private static final String TAG = "PSBoxSmartGlass";
    private static final String SMARTGLASS_URL = "http://127.0.0.1:8080/?dualscreen=1";
    private static final long RETRY_DELAY_MS = 750L;

    private static volatile WeakReference<SmartGlassActivity> sInstance = new WeakReference<>(null);

    private final Handler handler = new Handler(Looper.getMainLooper());
    private WebView webView;
    private boolean destroyed = false;
    private boolean loadedOnce = false;
    private boolean pageError = false;

    private final Runnable retryLoad = new Runnable() {
        @Override
        public void run() {
            if (destroyed || webView == null) return;
            Log.i(TAG, "retrying SmartGlass WebUI load");
            pageError = false;
            webView.loadUrl(SMARTGLASS_URL);
        }
    };

    private class DualScreenJsBridge {
        @JavascriptInterface
        public void swapScreens() {
            MainActivity.requestSwapScreens();
        }

        @JavascriptInterface
        public int getDisplayId() {
            return currentDisplayId();
        }
    }

    public static void closeIfRunning() {
        SmartGlassActivity inst = sInstance.get();
        if (inst != null && !inst.isFinishing() && !inst.isDestroyed()) {
            inst.runOnUiThread(() -> {
                try {
                    inst.finish();
                } catch (Throwable ignored) {
                }
            });
        }
    }

    public static int getRunningDisplayId() {
        SmartGlassActivity inst = sInstance.get();
        if (inst == null || inst.isFinishing() || inst.isDestroyed()) {
            return Display.INVALID_DISPLAY;
        }
        return inst.currentDisplayId();
    }

    private int currentDisplayId() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Display d = getDisplay();
            if (d != null) return d.getDisplayId();
        }
        WindowManager wm = getWindowManager();
        if (wm != null) {
            @SuppressWarnings("deprecation")
            Display d = wm.getDefaultDisplay();
            if (d != null) return d.getDisplayId();
        }
        return Display.DEFAULT_DISPLAY;
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sInstance = new WeakReference<>(this);

        Window win = getWindow();
        if (win != null) {
            win.requestFeature(Window.FEATURE_NO_TITLE);
            win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            win.getDecorView().setBackgroundColor(Color.parseColor("#0b0d10"));
        }

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.parseColor("#0b0d10"));

        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#0b0d10"));
        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setUseWideViewPort(true);
        settings.setLoadWithOverviewMode(false);
        settings.setBuiltInZoomControls(false);
        settings.setDisplayZoomControls(false);
        settings.setSupportZoom(false);
        settings.setCacheMode(WebSettings.LOAD_NO_CACHE);

        Display d = null;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            d = getDisplay();
        } else if (getWindowManager() != null) {
            @SuppressWarnings("deprecation")
            Display def = getWindowManager().getDefaultDisplay();
            d = def;
        }
        if (d != null) {
            Point sz = new Point();
            @SuppressWarnings("deprecation")
            int unused = 0;
            d.getRealSize(sz);
            int minDim = Math.min(sz.x, sz.y);
            if (minDim > 0 && minDim <= 540) {
                settings.setTextZoom(112);
            } else if (minDim > 0 && minDim <= 800) {
                settings.setTextZoom(105);
            }
        }

        webView.addJavascriptInterface(new DualScreenJsBridge(), "AndroidDualScreen");

        webView.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                if (request == null || request.getUrl() == null) return true;
                String host = request.getUrl().getHost();
                return !("127.0.0.1".equals(host) || "localhost".equals(host));
            }

            @Override
            public void onPageStarted(WebView view, String url, Bitmap favicon) {
                super.onPageStarted(view, url, favicon);
                if (url != null && url.startsWith("http://127.0.0.1:8080")) {
                    pageError = false;
                }
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                if (!pageError && url != null && url.startsWith("http://127.0.0.1:8080")) {
                    loadedOnce = true;
                    handler.removeCallbacks(retryLoad);
                    Log.i(TAG, "SmartGlass WebUI loaded on display " + currentDisplayId());
                }
            }

            @Override
            public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
                super.onReceivedError(view, request, error);
                if (request != null && request.isForMainFrame() && !destroyed) {
                    pageError = true;
                    view.loadDataWithBaseURL(null,
                            "<html><body style='background:#0b0d10;color:#9ca3af;font-family:sans-serif;"
                                    + "display:flex;align-items:center;justify-content:center;height:100vh;margin:0'>"
                                    + "<div style='text-align:center'><div style='font-size:20px;color:#e5e7eb;margin-bottom:8px'>"
                                    + "PSBox SmartGlass</div><div style='font-size:15px'>Conectando...</div></div></body></html>",
                            "text/html", "utf-8", null);
                    handler.removeCallbacks(retryLoad);
                    handler.postDelayed(retryLoad, RETRY_DELAY_MS);
                }
            }
        });

        root.addView(webView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(root);

        applyImmersive();
        webView.loadUrl(SMARTGLASS_URL);
        Log.i(TAG, "SmartGlassActivity created on display " + currentDisplayId());
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersive();
        if (webView != null) {
            webView.onResume();
            if (!loadedOnce) {
                handler.removeCallbacks(retryLoad);
                handler.postDelayed(retryLoad, 300L);
            }
        }
    }

    @Override
    protected void onPause() {
        if (webView != null) webView.onPause();
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersive();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event != null && isGamepadKeyEvent(event)) {
            if (MainActivity.forwardGamepadKeyEvent(event)) return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event != null && isGamepadMotionEvent(event)) {
            if (MainActivity.forwardGamepadMotionEvent(event)) return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private static boolean isGamepadMotionEvent(MotionEvent event) {
        int src = event.getSource();
        return (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    private static boolean isGamepadKeyEvent(KeyEvent event) {
        int src = event.getSource();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK ||
            (src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) {
            return true;
        }
        int kc = event.getKeyCode();
        if (kc == KeyEvent.KEYCODE_DPAD_UP || kc == KeyEvent.KEYCODE_DPAD_DOWN ||
            kc == KeyEvent.KEYCODE_DPAD_LEFT || kc == KeyEvent.KEYCODE_DPAD_RIGHT ||
            kc == KeyEvent.KEYCODE_DPAD_CENTER) {
            return true;
        }
        return KeyEvent.isGamepadButton(kc);
    }

    private void applyImmersive() {
        Window win = getWindow();
        if (win == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController ctrl = win.getInsetsController();
            if (ctrl != null) {
                ctrl.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                ctrl.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            View decor = win.getDecorView();
            if (decor != null) {
                decor.setSystemUiVisibility(
                        View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_FULLSCREEN
                                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
            }
        }
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        handler.removeCallbacksAndMessages(null);
        if (webView != null) {
            try {
                webView.stopLoading();
                webView.loadUrl("about:blank");
                webView.destroy();
            } catch (Throwable ignored) {
            }
            webView = null;
        }
        if (sInstance.get() == this) {
            sInstance = new WeakReference<>(null);
        }
        super.onDestroy();
    }
}
