package com.rafaelngp.psbox;

import android.annotation.SuppressLint;
import android.app.Presentation;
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

/**
 * Companion SmartGlass WebUI shown automatically on secondary Android displays
 * (dual-screen handhelds such as Anbernic RG DS / Ayaneo Pocket DS / Surface Duo,
 * or external USB-C displays). Hosts the local embedded PSBox web server
 * (http://127.0.0.1:8080/?dualscreen=1) while forwarding physical gamepad keys
 * back to the main SDL activity so gameplay on the primary display never loses input.
 */
public class DualScreenPresentation extends Presentation {
    private static final String TAG = "PSBoxDualScreen";
    private static final String SMARTGLASS_URL = "http://127.0.0.1:8080/?dualscreen=1";
    private static final long RETRY_DELAY_MS = 750L;

    private final MainActivity parentActivity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private WebView webView;
    private boolean dismissed = false;
    private boolean loadedOnce = false;
    private boolean pageError = false;

    private final Runnable retryLoad = new Runnable() {
        @Override
        public void run() {
            if (dismissed || webView == null) return;
            Log.i(TAG, "retrying SmartGlass WebUI load on secondary display");
            pageError = false;
            webView.loadUrl(SMARTGLASS_URL);
        }
    };

    private class DualScreenJsBridge {
        @JavascriptInterface
        public void swapScreens() {
            if (parentActivity != null) {
                parentActivity.runOnUiThread(() -> parentActivity.swapScreens());
            }
        }
    }

    public DualScreenPresentation(MainActivity outerContext, Display display) {
        super(outerContext, display);
        this.parentActivity = outerContext;
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        Window win = getWindow();
        if (win != null) {
            win.requestFeature(Window.FEATURE_NO_TITLE);
            win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            win.getDecorView().setBackgroundColor(Color.parseColor("#0b0d10"));
        }

        FrameLayout root = new FrameLayout(getContext());
        root.setBackgroundColor(Color.parseColor("#0b0d10"));

        webView = new WebView(getContext());
        webView.setBackgroundColor(Color.parseColor("#0b0d10"));
        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        // Do NOT use setLoadWithOverviewMode(true): on 4" 640x480 screens (e.g. RG DS)
        // overview mode zooms out to desktop width and makes text unreadable.
        settings.setUseWideViewPort(true);
        settings.setLoadWithOverviewMode(false);
        settings.setBuiltInZoomControls(false);
        settings.setDisplayZoomControls(false);
        settings.setSupportZoom(false);
        settings.setCacheMode(WebSettings.LOAD_NO_CACHE);

        // Adapt text zoom for compact 4"-5" screens so labels remain crisp and legible.
        Display d = getDisplay();
        if (d != null) {
            Point sz = new Point();
            @SuppressWarnings("deprecation")
            int unused = 0;
            d.getRealSize(sz);
            int minDim = Math.min(sz.x, sz.y);
            if (minDim > 0 && minDim <= 540) {
                settings.setTextZoom(115);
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
                    Log.i(TAG, "SmartGlass WebUI loaded on secondary display");
                }
            }

            @Override
            public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
                super.onReceivedError(view, request, error);
                if (request != null && request.isForMainFrame() && !dismissed) {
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
    }

    @Override
    protected void onStart() {
        super.onStart();
        applyImmersive();
        if (webView != null && !loadedOnce) {
            handler.removeCallbacks(retryLoad);
            handler.postDelayed(retryLoad, 300L);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersive();
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // Keep physical gamepad input routed to the main SDL activity on the primary screen
        // even after the player taps controls on the bottom SmartGlass screen.
        if (event != null && isGamepadKeyEvent(event) && parentActivity != null) {
            return parentActivity.dispatchKeyEvent(event);
        }
        return super.dispatchKeyEvent(event);
    }

    private static boolean isGamepadKeyEvent(KeyEvent event) {
        int src = event.getSource();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
            return true;
        }
        return KeyEvent.isGamepadButton(event.getKeyCode());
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

    public void cleanup() {
        dismissed = true;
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
        try {
            if (isShowing()) dismiss();
        } catch (Throwable ignored) {
        }
    }
}
