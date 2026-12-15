package com.rafaelngp.psbox;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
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
    private FrameLayout root;
    private WebView webView;
    private NativeLoftView nativeLoftView;
    private Bitmap secondaryBitmap;
    private long lastSecondaryGen = 0L;
    private boolean nativeLayerVisible = false;
    private boolean resumed = false;
    private boolean destroyed = false;
    private boolean loadedOnce = false;
    private boolean pageError = false;
    private static final long WEBVIEW_IDLE_RELEASE_MS = 45000L;

    private final Runnable releaseIdleWebView = new Runnable() {
        @Override
        public void run() {
            if (destroyed || !nativeLayerVisible || webView == null) return;
            try {
                handler.removeCallbacks(retryLoad);
                webView.resumeTimers();
                webView.stopLoading();
                webView.loadUrl("about:blank");
                if (root != null) root.removeView(webView);
                webView.destroy();
                webView = null;
                loadedOnce = false;
                pageError = false;
                Log.i(TAG, "Released idle SmartGlass WebView while in native Loft to free RAM");
            } catch (Throwable ignored) {
            }
        }
    };

    private static native void nativeSetSecondaryAttached(boolean attached);
    private static native long nativeGetSecondaryFrameGen();
    private static native boolean nativeCopySecondaryBitmap(Bitmap bitmap);
    private static native void nativeSecondaryTouch(int action, float nx, float ny);
    private static native boolean nativeIsSecondaryImeActive();
    private static native String nativeGetSecondaryImeInitialText();
    private static native int nativeGetSecondaryImeMaxLen();
    private static native void nativeOnSecondaryImeChanged(String text, boolean submitted);

    private EditText imeEdit;
    private boolean secondaryImeVisible = false;
    private boolean imeSuppressWatcher = false;

    private void syncSecondaryIme(boolean wantIme) {
        if (wantIme == secondaryImeVisible) return;
        secondaryImeVisible = wantIme;
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (wantIme) {
            if (imeEdit == null && root != null) {
                imeEdit = new EditText(this);
                imeEdit.setBackgroundColor(Color.parseColor("#0f172a"));
                imeEdit.setTextColor(Color.parseColor("#f8fafc"));
                imeEdit.setHintTextColor(Color.parseColor("#94a3b8"));
                imeEdit.setTextSize(16f);
                imeEdit.setPadding(24, 18, 24, 18);
                imeEdit.setGravity(Gravity.TOP | Gravity.START);
                imeEdit.setSingleLine(false);
                imeEdit.setMaxLines(3);
                imeEdit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
                imeEdit.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
                imeEdit.addTextChangedListener(new TextWatcher() {
                    @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                    @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                    @Override public void afterTextChanged(Editable s) {
                        if (imeSuppressWatcher || !secondaryImeVisible) return;
                        try {
                            nativeOnSecondaryImeChanged(s != null ? s.toString() : "", false);
                        } catch (UnsatisfiedLinkError ignored) {}
                    }
                });
                imeEdit.setOnEditorActionListener((v, actionId, event) -> {
                    if (actionId == EditorInfo.IME_ACTION_DONE || actionId == EditorInfo.IME_ACTION_SEND) {
                        try {
                            nativeOnSecondaryImeChanged(imeEdit.getText() != null ? imeEdit.getText().toString() : "", true);
                        } catch (UnsatisfiedLinkError ignored) {}
                        return true;
                    }
                    return false;
                });
                FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP);
                root.addView(imeEdit, lp);
            }
            if (imeEdit != null) {
                int maxLen = 500;
                String initTxt = "";
                try {
                    maxLen = nativeGetSecondaryImeMaxLen();
                    String s = nativeGetSecondaryImeInitialText();
                    if (s != null) initTxt = s;
                } catch (UnsatisfiedLinkError ignored) {}
                imeEdit.setFilters(new InputFilter[]{new InputFilter.LengthFilter(maxLen > 0 ? maxLen : 500)});
                imeSuppressWatcher = true;
                imeEdit.setText(initTxt);
                imeEdit.setSelection(initTxt.length());
                imeSuppressWatcher = false;
                imeEdit.setVisibility(View.VISIBLE);
                imeEdit.bringToFront();
                imeEdit.requestFocus();
                if (imm != null) {
                    imm.showSoftInput(imeEdit, InputMethodManager.SHOW_IMPLICIT);
                }
                handler.postDelayed(() -> {
                    if (secondaryImeVisible && imeEdit != null) {
                        imeEdit.requestFocus();
                        InputMethodManager imm2 = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                        if (imm2 != null) imm2.showSoftInput(imeEdit, InputMethodManager.SHOW_IMPLICIT);
                    }
                }, 140L);
            }
        } else {
            if (imeEdit != null) {
                if (imm != null) {
                    imm.hideSoftInputFromWindow(imeEdit.getWindowToken(), 0);
                }
                imeEdit.clearFocus();
                imeEdit.setVisibility(View.GONE);
            }
        }
    }

    private class NativeLoftView extends View {
        private final Rect dstRect = new Rect();

        NativeLoftView(Context ctx) {
            super(ctx);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            if (secondaryBitmap != null && !secondaryBitmap.isRecycled()) {
                dstRect.set(0, 0, getWidth(), getHeight());
                canvas.drawBitmap(secondaryBitmap, null, dstRect, null);
            }
        }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent ev) {
            if (!nativeLayerVisible || ev == null) return false;
            int w = getWidth();
            int h = getHeight();
            if (w <= 0 || h <= 0) return false;
            int act;
            int masked = ev.getActionMasked();
            if (masked == MotionEvent.ACTION_DOWN) act = 0;
            else if (masked == MotionEvent.ACTION_MOVE) act = 1;
            else if (masked == MotionEvent.ACTION_UP || masked == MotionEvent.ACTION_CANCEL) act = 2;
            else return true;
            float nx = Math.max(0f, Math.min(1f, ev.getX() / (float) w));
            float ny = Math.max(0f, Math.min(1f, ev.getY() / (float) h));
            try {
                nativeSecondaryTouch(act, nx, ny);
            } catch (UnsatisfiedLinkError ignored) {
            }
            lastFrameChangeMs = SystemClock.uptimeMillis();
            handler.removeCallbacks(pollSecondaryFrame);
            handler.postDelayed(pollSecondaryFrame, 16L);
            return true;
        }
    }

    private long lastFrameChangeMs = 0L;

    private final Runnable pollSecondaryFrame = new Runnable() {
        @Override
        public void run() {
            if (destroyed || !resumed) return;
            boolean wantIme = false;
            try {
                wantIme = nativeIsSecondaryImeActive();
            } catch (UnsatisfiedLinkError ignored) {
            }
            syncSecondaryIme(wantIme);
            long gen = 0L;
            try {
                gen = nativeGetSecondaryFrameGen();
            } catch (UnsatisfiedLinkError ignored) {
            }
            if (gen == 0L) {
                handler.removeCallbacks(releaseIdleWebView);
                if (nativeLayerVisible || webView == null) {
                    nativeLayerVisible = false;
                    lastSecondaryGen = 0L;
                    if (nativeLoftView != null) nativeLoftView.setVisibility(View.GONE);
                    ensureWebViewCreated();
                    if (webView != null) {
                        webView.setVisibility(View.VISIBLE);
                        webView.onResume();
                        webView.resumeTimers();
                    }
                }
                handler.postDelayed(this, 120L);
                return;
            }
            final long nowMs = SystemClock.uptimeMillis();
            if (!nativeLayerVisible) {
                nativeLayerVisible = true;
                lastFrameChangeMs = nowMs;
                if (nativeLoftView != null) nativeLoftView.setVisibility(View.VISIBLE);
                if (webView != null) {
                    webView.setVisibility(View.GONE);
                    webView.onPause();
                    webView.pauseTimers();
                    handler.removeCallbacks(releaseIdleWebView);
                    handler.postDelayed(releaseIdleWebView, WEBVIEW_IDLE_RELEASE_MS);
                }
            }
            if (gen != lastSecondaryGen) {
                if (secondaryBitmap == null || secondaryBitmap.isRecycled()) {
                    secondaryBitmap = Bitmap.createBitmap(640, 480, Bitmap.Config.ARGB_8888);
                }
                try {
                    if (nativeCopySecondaryBitmap(secondaryBitmap)) {
                        lastSecondaryGen = gen;
                        lastFrameChangeMs = nowMs;
                        if (nativeLoftView != null) nativeLoftView.invalidate();
                    }
                } catch (UnsatisfiedLinkError ignored) {
                }
            }
            final long nextDelay = (nowMs - lastFrameChangeMs < 600L) ? 24L : 160L;
            handler.postDelayed(this, nextDelay);
        }
    };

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

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.parseColor("#0b0d10"));

        nativeLoftView = new NativeLoftView(this);
        nativeLoftView.setVisibility(View.GONE);
        root.addView(nativeLoftView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        setContentView(root);
        applyImmersive();

        long initialGen = 0L;
        try {
            initialGen = nativeGetSecondaryFrameGen();
        } catch (UnsatisfiedLinkError ignored) {
        }
        if (initialGen == 0L) {
            ensureWebViewCreated();
        }
        Log.i(TAG, "SmartGlassActivity created on display " + currentDisplayId());
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    private void ensureWebViewCreated() {
        if (destroyed || webView != null || root == null) return;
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

        // Insert WebView behind nativeLoftView (index 0)
        root.addView(webView, 0, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        webView.loadUrl(SMARTGLASS_URL);
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        applyImmersive();
        try {
            nativeSetSecondaryAttached(true);
        } catch (UnsatisfiedLinkError ignored) {
        }
        if (webView != null && !nativeLayerVisible) {
            webView.onResume();
            if (!loadedOnce) {
                handler.removeCallbacks(retryLoad);
                handler.postDelayed(retryLoad, 300L);
            }
        }
        handler.removeCallbacks(pollSecondaryFrame);
        handler.post(pollSecondaryFrame);
    }

    @Override
    protected void onPause() {
        resumed = false;
        handler.removeCallbacks(pollSecondaryFrame);
        try {
            nativeSetSecondaryAttached(false);
        } catch (UnsatisfiedLinkError ignored) {
        }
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
        resumed = false;
        handler.removeCallbacksAndMessages(null);
        try {
            nativeSetSecondaryAttached(false);
        } catch (UnsatisfiedLinkError ignored) {
        }
        if (secondaryBitmap != null) {
            secondaryBitmap.recycle();
            secondaryBitmap = null;
        }
        if (webView != null) {
            try {
                webView.resumeTimers();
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
