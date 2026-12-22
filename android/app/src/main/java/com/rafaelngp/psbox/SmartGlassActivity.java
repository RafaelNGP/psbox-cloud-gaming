package com.rafaelngp.psbox;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.Log;
import android.util.TypedValue;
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
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebBackForwardList;
import android.webkit.WebChromeClient;
import android.webkit.WebHistoryItem;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.ByteArrayInputStream;
import java.lang.ref.WeakReference;
import java.net.URLEncoder;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

import org.json.JSONObject;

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
    private LinearLayout bootSplashView;
    private boolean uiReadyNotified = false;
    private Runnable dismissSplashFallback = null;
    private LinearLayout inAppBrowserContainer;
    private WebView taWebView;
    private TextView taTitleView;
    private Button taBackBtn;
    private Button taCloseBtn;
    private ProgressBar taProgressBar;
    private boolean taClearHistoryOnFinish = false;
    private boolean inAppBrowserVisible = false;
    private WebView guideExtractorWebView;
    private String activeGuideReqId = null;
    private String activeGuideMode = null;
    private int guidePollAttempt = 0;
    private Runnable guidePollRunnable = null;
    private Runnable guideTimeoutRunnable = null;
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
    private static native boolean nativeLoftTvBack();
    private static native boolean nativeIsSecondaryImeActive();
    private static native String nativeGetSecondaryImeInitialText();
    private static native int nativeGetSecondaryImeMaxLen();
    private static native void nativeOnSecondaryImeChanged(String text, boolean submitted);
    private static native String nativeGetWebServerToken();

    private static String buildSmartGlassUrl() {
        try {
            String tok = nativeGetWebServerToken();
            if (tok != null && !tok.isEmpty()) {
                return SMARTGLASS_URL + "&token=" + tok;
            }
        } catch (UnsatisfiedLinkError ignored) {
        }
        return SMARTGLASS_URL;
    }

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
                    boolean recreating = (webView == null);
                    nativeLayerVisible = false;
                    lastSecondaryGen = 0L;
                    if (nativeLoftView != null) nativeLoftView.setVisibility(View.GONE);
                    ensureWebViewCreated();
                    if (recreating) {
                        showBootSplashInternal();
                    }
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
                if (inAppBrowserVisible && inAppBrowserContainer != null) {
                    inAppBrowserContainer.setVisibility(View.GONE);
                    if (taWebView != null) {
                        taWebView.stopLoading();
                        taWebView.onPause();
                    }
                    inAppBrowserVisible = false;
                }
                if (nativeLoftView != null) {
                    nativeLoftView.setVisibility(View.VISIBLE);
                    nativeLoftView.bringToFront();
                }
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
            final long nextDelay = (nowMs - lastFrameChangeMs < 250L) ? 33L : 250L;
            handler.postDelayed(this, nextDelay);
        }
    };

    private final Runnable retryLoad = new Runnable() {
        @Override
        public void run() {
            if (destroyed || webView == null) return;
            Log.i(TAG, "retrying SmartGlass WebUI load");
            pageError = false;
            webView.loadUrl(buildSmartGlassUrl());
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

        @JavascriptInterface
        public void openInAppBrowser(final String url, final String title) {
            handler.post(() -> openInAppBrowserInternal(url, title, null));
        }

        @JavascriptInterface
        public void openInAppBrowserWithBack(final String url, final String title, final String backLabel) {
            handler.post(() -> openInAppBrowserInternal(url, title, backLabel));
        }

        @JavascriptInterface
        public void closeInAppBrowser() {
            handler.post(() -> closeInAppBrowserInternal());
        }

        @JavascriptInterface
        public void fetchAchievementGuide(final String reqId, final String query) {
            handler.post(() -> startGuideSearchInternal(reqId, query));
        }

        @JavascriptInterface
        public void fetchGuideArticle(final String reqId, final String url) {
            handler.post(() -> startGuideArticleInternal(reqId, url));
        }

        @JavascriptInterface
        public void cancelGuideFetch() {
            handler.post(() -> stopGuideExtractorInternal());
        }

        @JavascriptInterface
        public void notifyUiReady() {
            handler.post(() -> dismissBootSplashInternal());
        }
    }

    private static void applyCleanBrowserUserAgent(WebSettings s) {
        if (s == null) return;
        try {
            String ua = s.getUserAgentString();
            if (ua != null && !ua.isEmpty()) {
                ua = ua.replace("; wv)", ")").replace("Version/4.0 ", "");
                s.setUserAgentString(ua);
            }
        } catch (Throwable ignored) {
        }
    }

    private static boolean isStaticNoiseResource(Uri uri) {
        if (uri == null) return false;
        String path = uri.getPath();
        if (path == null || path.isEmpty()) return false;
        String p = path.toLowerCase(Locale.ROOT);
        return p.endsWith(".png") || p.endsWith(".jpg") || p.endsWith(".jpeg")
                || p.endsWith(".gif") || p.endsWith(".webp") || p.endsWith(".svg")
                || p.endsWith(".ico") || p.endsWith(".avif") || p.endsWith(".bmp")
                || p.endsWith(".woff") || p.endsWith(".woff2") || p.endsWith(".ttf")
                || p.endsWith(".otf") || p.endsWith(".eot")
                || p.endsWith(".mp4") || p.endsWith(".webm") || p.endsWith(".mp3")
                || p.endsWith(".m4a") || p.endsWith(".ogg");
    }

    private static final String GUIDE_SEARCH_EXTRACT_JS =
            "(function(){try{" +
            "var out={ok:true,featured:'',results:[]};" +
            "var featEl=document.querySelector('[data-testid=\"about-module\"],.module--about,.js-about-item-abstr,.zci__body');" +
            "if(featEl){var ft=(featEl.innerText||'').replace(/\\s+/g,' ').trim();if(ft.length>40&&ft.length<900)out.featured=ft;}" +
            "var cards=document.querySelectorAll('article[data-testid=\"result\"],.result:not(.result--ad)');" +
            "var seen={};" +
            "for(var i=0;i<cards.length&&out.results.length<7;i++){" +
            "  var c=cards[i];" +
            "  if(c.closest('[data-testid=\"ad\"],.results--ads,.ads-container'))continue;" +
            "  if(c.querySelector('[data-testid=\"ad-badge\"],.badge--ad'))continue;" +
            "  var a=c.querySelector('a[data-testid=\"result-title-a\"],h2 a,a.result__a');" +
            "  if(!a||!a.href)continue;" +
            "  var href=a.href;" +
            "  if(!/^https?:\\/\\//i.test(href))continue;" +
            "  if(/duckduckgo\\.com\\/y\\.js/i.test(href))continue;" +
            "  if(seen[href])continue;seen[href]=1;" +
            "  var title=(a.innerText||a.textContent||'').replace(/\\s+/g,' ').trim();" +
            "  if(!title)continue;" +
            "  var snEl=c.querySelector('[data-result=\"snippet\"],.result__snippet,div[data-testid=\"result-snippet\"]');" +
            "  var snippet=snEl?(snEl.innerText||snEl.textContent||'').replace(/\\s+/g,' ').trim():'';" +
            "  if(!snippet){" +
            "    var raw=(c.innerText||'').replace(/\\s+/g,' ').trim();" +
            "    snippet=raw.replace(title,'').trim();" +
            "  }" +
            "  if(snippet.length>420)snippet=snippet.slice(0,420)+'...';" +
            "  var host='';try{host=new URL(href).hostname.replace(/^www\\./i,'');}catch(e){}" +
            "  out.results.push({title:title,url:href,domain:host,snippet:snippet});" +
            "}" +
            "return out;" +
            "}catch(e){return {ok:false,error:String(e),results:[]};}})();";

    private static final String GUIDE_ARTICLE_EXTRACT_JS =
            "(function(){try{" +
            "var bodyTxt=(document.body&&document.body.innerText?document.body.innerText:'');" +
            "var low=(document.title+' '+bodyTxt.slice(0,900)).toLowerCase();" +
            "if(low.indexOf('just a moment')>=0||low.indexOf('checking your browser')>=0||" +
            "   low.indexOf('cf-browser-verification')>=0||low.indexOf('verificação de segurança')>=0||" +
            "   low.indexOf('verify you are human')>=0||low.indexOf('attention required! | cloudflare')>=0){" +
            "  return {ok:false,blocked:true,url:location.href,blocks:[]};" +
            "}" +
            "var root=document.querySelector('.solution,.walkthrough,.guide-content,.mw-parser-output,article,main,[role=\"main\"]')||document.body;" +
            "if(!root)return {ok:false,blocked:false,url:location.href,blocks:[]};" +
            "var clone=root.cloneNode(true);" +
            "var drop=clone.querySelectorAll('script,style,noscript,nav,header,footer,aside,form,button,iframe,svg,.ad,.ads,.advertisement,.cookie,.cookies,.consent,.sidebar,.toc,.navbox,.mw-editsection,[class*=\"social\"],[class*=\"share\"],[class*=\"comment\"],[class*=\"related\"],[class*=\"newsletter\"]');" +
            "for(var i=0;i<drop.length;i++){try{drop[i].remove();}catch(e){}}" +
            "var nodes=clone.querySelectorAll('h2,h3,p,li');" +
            "var blocks=[];var seen={};var totalChars=0;" +
            "for(var j=0;j<nodes.length&&blocks.length<16&&totalChars<3200;j++){" +
            "  var el=nodes[j];var tag=el.tagName.toLowerCase();" +
            "  var txt=(el.innerText||el.textContent||'').replace(/\\s+/g,' ').trim();" +
            "  if(!txt)continue;" +
            "  if((tag==='h2'||tag==='h3')&&(txt.length<4||txt.length>90))continue;" +
            "  if((tag==='p'||tag==='li')&&txt.length<28)continue;" +
            "  if(/^(sign in|log in|cookie|privacy policy|terms of|subscribe|advertisement|menu|skip to)/i.test(txt))continue;" +
            "  var key=txt.slice(0,60).toLowerCase();" +
            "  if(seen[key])continue;seen[key]=1;" +
            "  if(txt.length>480)txt=txt.slice(0,480)+'...';" +
            "  blocks.push({t:(tag==='h2'||tag==='h3')?'h':(tag==='li'?'li':'p'),v:txt});" +
            "  totalChars+=txt.length;" +
            "}" +
            "return {ok:blocks.length>0,blocked:false,title:(document.title||'').trim(),url:location.href,blocks:blocks};" +
            "}catch(e){return {ok:false,blocked:false,error:String(e),blocks:[]};}})();";

    @SuppressLint("SetJavaScriptEnabled")
    private void ensureGuideExtractorCreated() {
        if (destroyed || root == null || guideExtractorWebView != null) return;
        guideExtractorWebView = new WebView(this);
        guideExtractorWebView.setVisibility(View.INVISIBLE);
        guideExtractorWebView.setFocusable(false);
        guideExtractorWebView.setFocusableInTouchMode(false);
        guideExtractorWebView.setClickable(false);
        guideExtractorWebView.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);

        WebSettings s = guideExtractorWebView.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setLoadsImagesAutomatically(false);
        s.setBlockNetworkImage(true);
        s.setSupportMultipleWindows(false);
        s.setJavaScriptCanOpenWindowsAutomatically(false);
        s.setMediaPlaybackRequiresUserGesture(true);
        applyCleanBrowserUserAgent(s);

        guideExtractorWebView.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                if (request == null || request.getUrl() == null) return true;
                return !isAllowedTaBrowserUrl(request.getUrl());
            }

            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                if (request != null && request.getUrl() != null) {
                    Uri u = request.getUrl();
                    boolean isMain = request.isForMainFrame();
                    if (isBlockedAdUrl(u, isMain) || (!isMain && isStaticNoiseResource(u))) {
                        return new WebResourceResponse(
                                "text/plain", "utf-8", 204, "No Content", null,
                                new ByteArrayInputStream(new byte[0]));
                    }
                }
                return super.shouldInterceptRequest(view, request);
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                if (destroyed || activeGuideReqId == null || url == null || "about:blank".equalsIgnoreCase(url)) {
                    return;
                }
                final String reqId = activeGuideReqId;
                Log.i(TAG, "guideExtractor onPageFinished mode=" + activeGuideMode + " url=" + url);
                if ("search".equals(activeGuideMode)) {
                    scheduleGuideSearchPoll(reqId);
                } else if ("article".equals(activeGuideMode)) {
                    if (guidePollRunnable != null) handler.removeCallbacks(guidePollRunnable);
                    guidePollRunnable = () -> {
                        if (destroyed || !reqId.equals(activeGuideReqId) || guideExtractorWebView == null) return;
                        guideExtractorWebView.evaluateJavascript(GUIDE_ARTICLE_EXTRACT_JS, val -> {
                            if (!reqId.equals(activeGuideReqId)) return;
                            String safe = (val != null && val.trim().startsWith("{"))
                                    ? val.trim()
                                    : "{\"ok\":false,\"blocked\":false,\"blocks\":[]}";
                            Log.i(TAG, "guideExtractor article done len=" + safe.length());
                            deliverGuideResult("__onNativeGuideArticle", reqId, safe);
                        });
                    };
                    handler.postDelayed(guidePollRunnable, 350L);
                }
            }
        });

        // Add behind the opaque SmartGlass webView at full viewport size so Chromium
        // never throttles Blink layout/JS timers while staying 100% invisible to the user.
        root.addView(guideExtractorWebView, 0, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void scheduleGuideSearchPoll(final String reqId) {
        if (guidePollRunnable != null) handler.removeCallbacks(guidePollRunnable);
        guidePollRunnable = new Runnable() {
            @Override
            public void run() {
                if (destroyed || !reqId.equals(activeGuideReqId) || guideExtractorWebView == null) return;
                guidePollAttempt++;
                guideExtractorWebView.evaluateJavascript(GUIDE_SEARCH_EXTRACT_JS, val -> {
                    if (!reqId.equals(activeGuideReqId)) return;
                    boolean hasResults = val != null && val.contains("\"url\":\"http");
                    if (hasResults || guidePollAttempt >= 24) {
                        String safe = (val != null && val.trim().startsWith("{"))
                                ? val.trim()
                                : "{\"ok\":false,\"results\":[]}";
                        Log.i(TAG, "guideExtractor search done attempt=" + guidePollAttempt + " len=" + safe.length());
                        deliverGuideResult("__onNativeGuideSearch", reqId, safe);
                    } else {
                        handler.postDelayed(guidePollRunnable, 250L);
                    }
                });
            }
        };
        handler.postDelayed(guidePollRunnable, 250L);
    }

    private void stopGuideExtractorInternal() {
        activeGuideReqId = null;
        activeGuideMode = null;
        guidePollAttempt = 0;
        if (guidePollRunnable != null) {
            handler.removeCallbacks(guidePollRunnable);
            guidePollRunnable = null;
        }
        if (guideTimeoutRunnable != null) {
            handler.removeCallbacks(guideTimeoutRunnable);
            guideTimeoutRunnable = null;
        }
        if (guideExtractorWebView != null) {
            try {
                guideExtractorWebView.stopLoading();
                guideExtractorWebView.loadUrl("about:blank");
                guideExtractorWebView.onPause();
                guideExtractorWebView.setVisibility(View.INVISIBLE);
            } catch (Throwable ignored) {
            }
        }
    }

    private void deliverGuideResult(final String jsFn, final String reqId, final String jsonPayload) {
        stopGuideExtractorInternal();
        if (destroyed || webView == null) return;
        try {
            String script = "window." + jsFn + " && window." + jsFn + "("
                    + JSONObject.quote(reqId) + "," + jsonPayload + ");";
            webView.evaluateJavascript(script, null);
        } catch (Throwable ignored) {
        }
    }

    private void startGuideSearchInternal(final String reqId, final String query) {
        if (destroyed || reqId == null || reqId.isEmpty() || query == null || query.trim().isEmpty()) return;
        ensureGuideExtractorCreated();
        if (guideExtractorWebView == null) return;
        stopGuideExtractorInternal();
        activeGuideReqId = reqId;
        activeGuideMode = "search";
        guidePollAttempt = 0;

        String url;
        try {
            url = "https://duckduckgo.com/?q=" + URLEncoder.encode(query.trim(), "UTF-8")
                    + "&kae=d&k1=-1&kp=-1&kax=-1&kak=-1&kap=-1&kao=-1";
        } catch (Throwable t) {
            deliverGuideResult("__onNativeGuideSearch", reqId, "{\"ok\":false,\"results\":[]}");
            return;
        }

        guideTimeoutRunnable = () -> {
            if (reqId.equals(activeGuideReqId)) {
                Log.w(TAG, "guideExtractor search timed out for req=" + reqId);
                deliverGuideResult("__onNativeGuideSearch", reqId, "{\"ok\":false,\"timeout\":true,\"results\":[]}");
            }
        };
        handler.postDelayed(guideTimeoutRunnable, 9500L);

        try {
            guideExtractorWebView.setVisibility(View.VISIBLE);
            guideExtractorWebView.onResume();
            guideExtractorWebView.loadUrl(url);
            // Also start polling early (at 1.1s) in case SPA results populate before onPageFinished
            handler.postDelayed(() -> {
                if (reqId.equals(activeGuideReqId) && guidePollRunnable == null) {
                    scheduleGuideSearchPoll(reqId);
                }
            }, 1100L);
        } catch (Throwable t) {
            deliverGuideResult("__onNativeGuideSearch", reqId, "{\"ok\":false,\"results\":[]}");
        }
    }

    private void startGuideArticleInternal(final String reqId, final String url) {
        if (destroyed || reqId == null || reqId.isEmpty() || url == null || url.trim().isEmpty()) return;
        Uri parsed;
        try {
            parsed = Uri.parse(url.trim());
        } catch (Throwable t) {
            deliverGuideResult("__onNativeGuideArticle", reqId, "{\"ok\":false,\"blocked\":false,\"blocks\":[]}");
            return;
        }
        if (!isAllowedTaBrowserUrl(parsed)) {
            deliverGuideResult("__onNativeGuideArticle", reqId, "{\"ok\":false,\"blocked\":false,\"blocks\":[]}");
            return;
        }
        ensureGuideExtractorCreated();
        if (guideExtractorWebView == null) return;
        stopGuideExtractorInternal();
        activeGuideReqId = reqId;
        activeGuideMode = "article";
        guidePollAttempt = 0;

        guideTimeoutRunnable = () -> {
            if (reqId.equals(activeGuideReqId)) {
                Log.w(TAG, "guideExtractor article timed out for req=" + reqId);
                deliverGuideResult("__onNativeGuideArticle", reqId, "{\"ok\":false,\"timeout\":true,\"blocks\":[]}");
            }
        };
        handler.postDelayed(guideTimeoutRunnable, 6500L);

        try {
            guideExtractorWebView.setVisibility(View.VISIBLE);
            guideExtractorWebView.onResume();
            guideExtractorWebView.loadUrl(url.trim());
        } catch (Throwable t) {
            deliverGuideResult("__onNativeGuideArticle", reqId, "{\"ok\":false,\"blocks\":[]}");
        }
    }

    private static final Set<String> AD_BLOCK_DOMAINS = new HashSet<>(Arrays.asList(
            "doubleclick.net",
            "googlesyndication.com",
            "googleadservices.com",
            "googletagmanager.com",
            "google-analytics.com",
            "adservice.google.com",
            "fundingchoicesmessages.google.com",
            "freestar.com",
            "freestar.io",
            "pub.network",
            "snigelweb.com",
            "nitropay.com",
            "playwire.com",
            "intergi.com",
            "proper.io",
            "venatusmedia.com",
            "ezoic.net",
            "mediavine.com",
            "adthrive.com",
            "raptive.com",
            "cafemedia.com",
            "vdo.ai",
            "primis.tech",
            "anyclip.com",
            "connatix.com",
            "ex.co",
            "amazon-adsystem.com",
            "adnxs.com",
            "pubmatic.com",
            "rubiconproject.com",
            "openx.net",
            "criteo.com",
            "criteo.net",
            "casalemedia.com",
            "indexww.com",
            "smartadserver.com",
            "yieldmo.com",
            "sharethrough.com",
            "33across.com",
            "lijit.com",
            "sovrn.com",
            "adsrvr.org",
            "bidswitch.net",
            "demdex.net",
            "krxd.net",
            "bluekai.com",
            "rlcdn.com",
            "id5-sync.com",
            "liveramp.com",
            "tapad.com",
            "gumgum.com",
            "triplelift.com",
            "teads.tv",
            "spotxchange.com",
            "springserve.com",
            "kargo.com",
            "undertone.com",
            "mediagrid.com",
            "improvedigital.com",
            "districtm.io",
            "sonobi.com",
            "rhythmone.com",
            "emxdgt.com",
            "richaudience.com",
            "adform.net",
            "serving-sys.com",
            "flashtalking.com",
            "adroll.com",
            "media.net",
            "ads.yahoo.com",
            "gemini.yahoo.com",
            "bat.bing.com",
            "clarity.ms",
            "taboola.com",
            "outbrain.com",
            "mgid.com",
            "revcontent.com",
            "zergnet.com",
            "zemanta.com",
            "nativo.com",
            "dianomi.com",
            "moatads.com",
            "doubleverify.com",
            "adsafeprotected.com",
            "quantserve.com",
            "scorecardresearch.com",
            "comscore.com",
            "hotjar.com",
            "fullstory.com",
            "newrelic.com",
            "nr-data.net",
            "permutive.com",
            "chartbeat.com",
            "chartbeat.net",
            "onesignal.com",
            "pushwoosh.com",
            "popads.net",
            "popcash.net",
            "propellerads.com",
            "exoclick.com",
            "juicyads.com",
            "adsterra.com",
            "improving.duckduckgo.com",
            "ad.doubleclick.net",
            "ads.pubmatic.com",
            "pagead2.googlesyndication.com",
            "tpc.googlesyndication.com",
            "securepubads.g.doubleclick.net",
            "connect.facebook.net"
    ));

    private static final String AD_BLOCK_CSS_JS =
            "(function(){try{" +
            "if(document.getElementById('psbox-adblock'))return;" +
            "var s=document.createElement('style');s.id='psbox-adblock';" +
            "s.textContent=" +
            "'ins.adsbygoogle,[id^=\"div-gpt-ad\"],[id*=\"google_ads\"],[class*=\"adsbygoogle\"]," +
            "[class*=\"freestar\"],[id*=\"freestar\"],[data-freestar-ad],.TA_ad,.ad-slot," +
            ".ad-container,.ad-wrapper,.ad-banner,.advert,.advertisement,.sponsored-results," +
            "[data-ad-slot],[data-ad-unit],[data-testid=\"ad\"],.result--ad,.badge--ad," +
            ".results--ads,#ads,.ads-container,.top-ads-container,.bottom-ad,.sticky-ad," +
            ".ad-leaderboard,.ad-sidebar,.taboola,.outbrain,.OUTBRAIN," +
            "iframe[src*=\"doubleclick\"],iframe[src*=\"googlesyndication\"],iframe[src*=\"adnxs\"]," +
            "iframe[src*=\"criteo\"],iframe[src*=\"taboola\"],iframe[src*=\"outbrain\"]" +
            "{display:none!important;height:0!important;min-height:0!important;margin:0!important;" +
            "padding:0!important;overflow:hidden!important;visibility:hidden!important;}';" +
            "(document.head||document.documentElement).appendChild(s);" +
            "}catch(e){}})();";

    private static boolean isBlockedAdHost(String host) {
        if (host == null || host.isEmpty()) return false;
        String h = host.toLowerCase(Locale.ROOT);
        if (h.startsWith("ads.") || h.startsWith("ad.") || h.startsWith("adserver.")
                || h.startsWith("adservice.") || h.startsWith("pagead.")) {
            return true;
        }
        int dot = 0;
        while (dot >= 0) {
            String candidate = (dot == 0) ? h : h.substring(dot + 1);
            if (AD_BLOCK_DOMAINS.contains(candidate)) {
                return true;
            }
            dot = h.indexOf('.', dot == 0 ? 0 : dot + 1);
        }
        return false;
    }

    private static boolean isBlockedAdUrl(Uri uri, boolean isMainFrame) {
        if (uri == null) return false;
        String host = uri.getHost();
        if (isBlockedAdHost(host)) return true;
        if (isMainFrame) return false;
        String h = (host != null) ? host.toLowerCase(Locale.ROOT) : "";
        String path = uri.getPath();
        String p = (path != null) ? path.toLowerCase(Locale.ROOT) : "";
        if ((h.equals("duckduckgo.com") || h.endsWith(".duckduckgo.com")) && p.equals("/y.js")) {
            return true;
        }
        if ((h.equals("bing.com") || h.endsWith(".bing.com")) && p.startsWith("/aclick")) {
            return true;
        }
        return p.contains("/pagead/") || p.contains("/gpt/pubads")
                || p.contains("/prebid") || p.contains("/adserver/")
                || p.contains("adsbygoogle") || p.contains("freestar");
    }

    private static boolean isAllowedTaBrowserUrl(Uri uri) {
        if (uri == null) return false;
        String scheme = uri.getScheme();
        if (!"https".equalsIgnoreCase(scheme) && !"http".equalsIgnoreCase(scheme)) {
            return false;
        }
        String host = uri.getHost();
        if (host == null || host.isEmpty()) return false;
        return !isBlockedAdUrl(uri, true);
    }

    private boolean canTaWebViewGoBack() {
        if (taWebView == null || !taWebView.canGoBack()) return false;
        try {
            WebBackForwardList list = taWebView.copyBackForwardList();
            if (list == null) return false;
            int idx = list.getCurrentIndex();
            if (idx <= 0) return false;
            WebHistoryItem prev = list.getItemAtIndex(idx - 1);
            if (prev == null) return false;
            String prevUrl = prev.getUrl();
            return prevUrl != null && !prevUrl.isEmpty() && !"about:blank".equalsIgnoreCase(prevUrl);
        } catch (Throwable ignored) {
            return false;
        }
    }

    private void updateTaNavUi() {
        if (taCloseBtn != null) {
            taCloseBtn.setVisibility(canTaWebViewGoBack() ? View.VISIBLE : View.GONE);
        }
    }

    private int dp(int v) {
        return Math.max(1, Math.round(v * getResources().getDisplayMetrics().density));
    }

    private Button makeTopBarButton(String label, int bgColor) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(Color.parseColor("#f8fafc"));
        b.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 12f);
        b.setPadding(dp(8), 0, dp(8), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(bgColor);
        bg.setCornerRadius(dp(6));
        bg.setStroke(1, Color.parseColor("#2e3a54"));
        b.setBackground(bg);
        return b;
    }

    @SuppressLint("SetJavaScriptEnabled")
    private void ensureInAppBrowserCreated() {
        if (destroyed || root == null || inAppBrowserContainer != null) return;

        inAppBrowserContainer = new LinearLayout(this);
        inAppBrowserContainer.setOrientation(LinearLayout.VERTICAL);
        inAppBrowserContainer.setBackgroundColor(Color.parseColor("#0b0d10"));
        inAppBrowserContainer.setVisibility(View.GONE);

        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setBackgroundColor(Color.parseColor("#0d111a"));
        topBar.setPadding(dp(6), dp(3), dp(6), dp(3));

        taBackBtn = makeTopBarButton("← Voltar", Color.parseColor("#107C41"));
        taBackBtn.setOnClickListener(v -> {
            if (canTaWebViewGoBack()) {
                taWebView.goBack();
            } else {
                closeInAppBrowserInternal();
            }
        });
        LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30));
        backLp.rightMargin = dp(6);
        topBar.addView(taBackBtn, backLp);

        taTitleView = new TextView(this);
        taTitleView.setTextColor(Color.parseColor("#f0f3f8"));
        taTitleView.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 13f);
        taTitleView.setSingleLine(true);
        taTitleView.setEllipsize(TextUtils.TruncateAt.END);
        taTitleView.setText("Achievement Guide");
        LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        titleLp.leftMargin = dp(2);
        titleLp.rightMargin = dp(5);
        topBar.addView(taTitleView, titleLp);

        Button reloadBtn = makeTopBarButton("↻", Color.parseColor("#1c2130"));
        reloadBtn.setOnClickListener(v -> {
            if (taWebView != null) {
                taWebView.reload();
            }
        });
        LinearLayout.LayoutParams reloadLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30));
        topBar.addView(reloadBtn, reloadLp);

        taCloseBtn = makeTopBarButton("✕", Color.parseColor("#1c2130"));
        taCloseBtn.setVisibility(View.GONE);
        taCloseBtn.setOnClickListener(v -> closeInAppBrowserInternal());
        LinearLayout.LayoutParams closeLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(30));
        closeLp.leftMargin = dp(5);
        topBar.addView(taCloseBtn, closeLp);

        inAppBrowserContainer.addView(topBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(38)));

        taProgressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        taProgressBar.setMax(100);
        taProgressBar.setProgress(0);
        taProgressBar.setProgressTintList(ColorStateList.valueOf(Color.parseColor("#22c55e")));
        taProgressBar.setProgressBackgroundTintList(ColorStateList.valueOf(Color.parseColor("#182030")));
        taProgressBar.setVisibility(View.GONE);
        inAppBrowserContainer.addView(taProgressBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));

        taWebView = new WebView(this);
        taWebView.setBackgroundColor(Color.parseColor("#0b0d10"));
        WebSettings s = taWebView.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setTextZoom(100);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setSupportZoom(true);
        s.setSupportMultipleWindows(false);
        s.setJavaScriptCanOpenWindowsAutomatically(false);
        s.setMediaPlaybackRequiresUserGesture(true);
        applyCleanBrowserUserAgent(s);
        try {
            CookieManager.getInstance().setAcceptThirdPartyCookies(taWebView, false);
        } catch (Throwable ignored) {
        }

        taWebView.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onProgressChanged(WebView view, int newProgress) {
                if (taProgressBar == null) return;
                if (newProgress >= 100 || !inAppBrowserVisible) {
                    taProgressBar.setVisibility(View.GONE);
                } else {
                    if (taProgressBar.getVisibility() != View.VISIBLE) {
                        taProgressBar.setVisibility(View.VISIBLE);
                    }
                    taProgressBar.setProgress(Math.max(8, newProgress));
                }
            }
        });

        taWebView.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                if (request == null || request.getUrl() == null) return true;
                return !isAllowedTaBrowserUrl(request.getUrl());
            }

            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                if (request != null && request.getUrl() != null
                        && isBlockedAdUrl(request.getUrl(), request.isForMainFrame())) {
                    return new WebResourceResponse(
                            "text/plain", "utf-8", 204, "No Content", null,
                            new ByteArrayInputStream(new byte[0]));
                }
                return super.shouldInterceptRequest(view, request);
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                if (taClearHistoryOnFinish && url != null && !"about:blank".equalsIgnoreCase(url)) {
                    try {
                        view.clearHistory();
                    } catch (Throwable ignored) {
                    }
                    taClearHistoryOnFinish = false;
                }
                if (url != null && !"about:blank".equalsIgnoreCase(url)) {
                    try {
                        view.evaluateJavascript(AD_BLOCK_CSS_JS, null);
                    } catch (Throwable ignored) {
                    }
                }
                updateTaNavUi();
            }

            @Override
            public void doUpdateVisitedHistory(WebView view, String url, boolean isReload) {
                super.doUpdateVisitedHistory(view, url, isReload);
                updateTaNavUi();
            }
        });

        inAppBrowserContainer.addView(taWebView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        int insertIdx = nativeLoftView != null ? root.indexOfChild(nativeLoftView) : -1;
        if (insertIdx < 0) insertIdx = root.getChildCount();
        root.addView(inAppBrowserContainer, insertIdx, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void openInAppBrowserInternal(String url, String title, String backLabel) {
        if (destroyed || nativeLayerVisible) return;
        ensureInAppBrowserCreated();
        if (inAppBrowserContainer == null || taWebView == null) return;

        String targetUrl = "https://duckduckgo.com/?kae=d&k1=-1&kp=-1";
        if (url != null && !url.isEmpty()) {
            try {
                Uri parsed = Uri.parse(url);
                if (isAllowedTaBrowserUrl(parsed)) {
                    targetUrl = url;
                }
            } catch (Throwable ignored) {
            }
        }
        if (taBackBtn != null) {
            taBackBtn.setText((backLabel != null && !backLabel.trim().isEmpty())
                    ? backLabel.trim() : "← Voltar");
        }
        if (taTitleView != null) {
            taTitleView.setText((title != null && !title.trim().isEmpty())
                    ? title.trim() : "Achievement Guide");
        }
        if (taCloseBtn != null) {
            taCloseBtn.setVisibility(View.GONE);
        }
        if (taProgressBar != null) {
            taProgressBar.setProgress(12);
            taProgressBar.setVisibility(View.VISIBLE);
        }
        taClearHistoryOnFinish = true;
        inAppBrowserVisible = true;
        inAppBrowserContainer.setVisibility(View.VISIBLE);
        if (nativeLoftView != null && nativeLoftView.getVisibility() == View.VISIBLE) {
            nativeLoftView.bringToFront();
        }
        if (resumed) {
            taWebView.onResume();
        }
        try {
            taWebView.stopLoading();
            taWebView.clearHistory();
        } catch (Throwable ignored) {
        }
        taWebView.loadUrl(targetUrl);
    }

    private void closeInAppBrowserInternal() {
        inAppBrowserVisible = false;
        taClearHistoryOnFinish = false;
        if (taProgressBar != null) {
            taProgressBar.setVisibility(View.GONE);
        }
        if (taCloseBtn != null) {
            taCloseBtn.setVisibility(View.GONE);
        }
        if (taWebView != null) {
            try {
                taWebView.stopLoading();
                taWebView.loadUrl("about:blank");
                taWebView.clearHistory();
                taWebView.onPause();
            } catch (Throwable ignored) {
            }
        }
        if (inAppBrowserContainer != null) {
            inAppBrowserContainer.setVisibility(View.GONE);
        }
    }

    public static void closeIfRunning() {
        SmartGlassActivity inst = sInstance.get();
        if (inst != null && !inst.isFinishing() && !inst.isDestroyed()) {
            inst.runOnUiThread(() -> {
                try {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
                        inst.finishAndRemoveTask();
                    } else {
                        inst.finish();
                    }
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

    private void ensureBootSplashCreated() {
        if (destroyed || root == null || bootSplashView != null) return;

        bootSplashView = new LinearLayout(this);
        bootSplashView.setOrientation(LinearLayout.VERTICAL);
        bootSplashView.setGravity(Gravity.CENTER);
        bootSplashView.setClickable(true);
        bootSplashView.setFocusable(false);
        GradientDrawable bg = new GradientDrawable(
                GradientDrawable.Orientation.TL_BR,
                new int[]{Color.parseColor("#070b09"), Color.parseColor("#0c1510"), Color.parseColor("#060a08")});
        bootSplashView.setBackground(bg);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setPadding(dp(26), dp(20), dp(26), dp(20));
        GradientDrawable cardBg = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{Color.parseColor("#131d18"), Color.parseColor("#0b110e")});
        cardBg.setCornerRadius(dp(14));
        cardBg.setStroke(dp(1), Color.parseColor("#444ade80"));
        card.setBackground(cardBg);

        TextView title = new TextView(this);
        title.setText("PSBOX SMARTGLASS");
        title.setTextColor(Color.parseColor("#eef5f1"));
        title.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 17f);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        title.setLetterSpacing(0.06f);
        title.setGravity(Gravity.CENTER);
        card.addView(title);

        String lang = Locale.getDefault().getLanguage().toLowerCase(Locale.ROOT);
        String subText = "Initializing...";
        if (lang.startsWith("pt")) subText = "Inicializando...";
        else if (lang.startsWith("es")) subText = "Inicializando...";
        else if (lang.startsWith("fr")) subText = "Initialisation...";
        else if (lang.startsWith("de")) subText = "Initialisierung...";
        else if (lang.startsWith("it")) subText = "Inizializzazione...";

        TextView sub = new TextView(this);
        sub.setText(subText);
        sub.setTextColor(Color.parseColor("#86efac"));
        sub.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 13f);
        sub.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(6);
        subLp.bottomMargin = dp(12);
        card.addView(sub, subLp);

        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        bar.setIndeterminateTintList(ColorStateList.valueOf(Color.parseColor("#22c55e")));
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(dp(160), dp(6));
        card.addView(bar, barLp);

        bootSplashView.addView(card, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(bootSplashView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void showBootSplashInternal() {
        ensureBootSplashCreated();
        if (bootSplashView != null) {
            bootSplashView.setVisibility(View.VISIBLE);
            bootSplashView.bringToFront();
            if (nativeLoftView != null && nativeLoftView.getVisibility() == View.VISIBLE) {
                nativeLoftView.bringToFront();
            }
        }
    }

    private void dismissBootSplashInternal() {
        uiReadyNotified = true;
        if (dismissSplashFallback != null) {
            handler.removeCallbacks(dismissSplashFallback);
            dismissSplashFallback = null;
        }
        if (bootSplashView != null) {
            bootSplashView.setVisibility(View.GONE);
        }
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sInstance = new WeakReference<>(this);
        LauncherActivity.finishIfRunning();

        Window win = getWindow();
        if (win != null) {
            win.requestFeature(Window.FEATURE_NO_TITLE);
            win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            win.getDecorView().setBackgroundColor(Color.parseColor("#070b09"));
        }

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.parseColor("#070b09"));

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
            ensureBootSplashCreated();
            ensureWebViewCreated();
            showBootSplashInternal();
        }
        Log.i(TAG, "SmartGlassActivity created on display " + currentDisplayId());
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    private void ensureWebViewCreated() {
        if (destroyed || webView != null || root == null) return;
        uiReadyNotified = false;
        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#070b09"));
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

        DualScreenJsBridge jsBridge = new DualScreenJsBridge();
        webView.addJavascriptInterface(jsBridge, "AndroidDualScreen");
        webView.addJavascriptInterface(jsBridge, "DualScreenBridge");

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
                    if (!uiReadyNotified) {
                        if (dismissSplashFallback != null) handler.removeCallbacks(dismissSplashFallback);
                        dismissSplashFallback = () -> dismissBootSplashInternal();
                        handler.postDelayed(dismissSplashFallback, 1500L);
                    }
                    Log.i(TAG, "SmartGlass WebUI loaded on display " + currentDisplayId());
                }
            }

            @Override
            public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
                super.onReceivedError(view, request, error);
                if (request != null && request.isForMainFrame() && !destroyed) {
                    pageError = true;
                    showBootSplashInternal();
                    handler.removeCallbacks(retryLoad);
                    handler.postDelayed(retryLoad, RETRY_DELAY_MS);
                }
            }
        });

        // Insert WebView behind nativeLoftView (index 0)
        root.addView(webView, 0, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        webView.loadUrl(buildSmartGlassUrl());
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
        if (taWebView != null && inAppBrowserVisible && !nativeLayerVisible) {
            taWebView.onResume();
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
        if (taWebView != null) taWebView.onPause();
        stopGuideExtractorInternal();
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersive();
    }

    @Override
    public void onBackPressed() {
        if (nativeLoftTvBack()) return;
        if (inAppBrowserVisible && !nativeLayerVisible) {
            if (canTaWebViewGoBack()) {
                taWebView.goBack();
            } else {
                closeInAppBrowserInternal();
            }
            return;
        }
        super.onBackPressed();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event != null && isGamepadKeyEvent(event)) {
            if (MainActivity.forwardGamepadKeyEvent(event)) return true;
        }
        if (event != null && event.getKeyCode() == KeyEvent.KEYCODE_BACK && inAppBrowserVisible && !nativeLayerVisible) {
            if (event.getAction() == KeyEvent.ACTION_UP) {
                onBackPressed();
            }
            return true;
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
        if (taWebView != null) {
            try {
                taWebView.stopLoading();
                taWebView.loadUrl("about:blank");
                if (inAppBrowserContainer != null) {
                    inAppBrowserContainer.removeView(taWebView);
                }
                taWebView.destroy();
            } catch (Throwable ignored) {
            }
            taWebView = null;
        }
        if (guideExtractorWebView != null) {
            try {
                stopGuideExtractorInternal();
                if (root != null) {
                    root.removeView(guideExtractorWebView);
                }
                guideExtractorWebView.destroy();
            } catch (Throwable ignored) {
            }
            guideExtractorWebView = null;
        }
        if (inAppBrowserContainer != null && root != null) {
            try {
                root.removeView(inAppBrowserContainer);
            } catch (Throwable ignored) {
            }
            inAppBrowserContainer = null;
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
