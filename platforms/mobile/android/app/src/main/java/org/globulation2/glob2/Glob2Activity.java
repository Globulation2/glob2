package org.globulation2.glob2;

import org.libsdl.app.SDLActivity;
import android.os.Bundle;
import android.os.Build;
import android.view.WindowInsets;
import android.graphics.Insets;

public final class Glob2Activity extends SDLActivity {
    public static boolean verifyServerCertificates(byte[][] chain, String hostname) { return CertificateTrust.verify(chain, hostname); }
    private android.widget.LinearLayout assetPreparation;

    // Called by the native startup thread. All view state stays on the UI thread.
    public void setPreparingAssets(boolean preparing) {
        runOnUiThread(() -> {
            if (mLayout == null || isFinishing() || isDestroyed()) return;
            if (!preparing) {
                if (assetPreparation != null) mLayout.removeView(assetPreparation);
                assetPreparation = null;
                return;
            }
            if (assetPreparation != null) return;
            assetPreparation = new android.widget.LinearLayout(this);
            assetPreparation.setOrientation(android.widget.LinearLayout.VERTICAL);
            assetPreparation.setGravity(android.view.Gravity.CENTER);
            assetPreparation.setBackgroundColor(android.graphics.Color.rgb(16, 31, 34));
            assetPreparation.setClickable(true);
            int padding = Math.round(24 * getResources().getDisplayMetrics().density);
            assetPreparation.setPadding(padding, padding, padding, padding);
            android.widget.ProgressBar progress = new android.widget.ProgressBar(this);
            progress.setIndeterminate(true);
            assetPreparation.addView(progress);
            android.widget.TextView label = new android.widget.TextView(this);
            label.setText(R.string.preparing_game);
            label.setTextColor(android.graphics.Color.WHITE);
            label.setTextSize(20);
            label.setGravity(android.view.Gravity.CENTER);
            label.setPadding(0, padding, 0, 0);
            label.setAccessibilityLiveRegion(android.view.View.ACCESSIBILITY_LIVE_REGION_POLITE);
            assetPreparation.addView(label);
            mLayout.addView(assetPreparation, new android.widget.RelativeLayout.LayoutParams(
                android.view.ViewGroup.LayoutParams.MATCH_PARENT,
                android.view.ViewGroup.LayoutParams.MATCH_PARENT));
        });
    }

    // Called by the native game thread. Controls that hug a side edge (the
    // phone palette rail) ask Android 10+ not to start a Back gesture there.
    // Rectangles are window pixels, four values each: left, top, right, bottom.
    public void setGestureExclusion(int[] rects) {
        final int[] values = rects == null ? new int[0] : rects.clone();
        runOnUiThread(() -> {
            if (Build.VERSION.SDK_INT < 29 || mLayout == null || isFinishing() || isDestroyed()) return;
            java.util.List<android.graphics.Rect> list = new java.util.ArrayList<>();
            for (int i = 0; i + 3 < values.length; i += 4)
                list.add(new android.graphics.Rect(values[i], values[i + 1], values[i + 2], values[i + 3]));
            mLayout.setSystemGestureExclusionRects(list);
        });
    }

    // Device profile inputs, read once by the native startup thread:
    // {isLowRamDevice, memory class MiB, large memory class MiB, total memory bytes}.
    public long[] getMemoryProfile() {
        long[] values = new long[] {0, 0, 0, 0};
        android.app.ActivityManager manager = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (manager == null) return values;
        android.app.ActivityManager.MemoryInfo info = new android.app.ActivityManager.MemoryInfo();
        manager.getMemoryInfo(info);
        values[0] = manager.isLowRamDevice() ? 1 : 0;
        values[1] = manager.getMemoryClass();
        values[2] = manager.getLargeMemoryClass();
        values[3] = info.totalMem;
        return values;
    }

    // SDL 3.4 turns every onTrimMemory level into one ungraded
    // SDL_EVENT_LOW_MEMORY. Pass the level too; the game thread queues it and
    // responds by severity (src/app/DeviceAdaptation.cpp).
    private static native void nativeTrimMemory(int level);
    private static native void nativeSystemLowMemory();
    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (!SDLActivity.mBrokenLibraries) nativeTrimMemory(level);
    }
    @Override
    public void onLowMemory() {
        super.onLowMemory();
        if (!SDLActivity.mBrokenLibraries) nativeSystemLowMemory();
    }

    private static volatile int[] uiInsets = new int[] {0, 0, 0, 0};
    public static int[] getUiInsets() { return uiInsets; }
    private static volatile int keyboardInset = 0;
    public static int getKeyboardInset() { return keyboardInset; }
    public static boolean hasPointer() {
        for (int id : android.view.InputDevice.getDeviceIds()) {
            android.view.InputDevice device = android.view.InputDevice.getDevice(id);
            if (device != null && device.supportsSource(android.view.InputDevice.SOURCE_MOUSE)) return true;
        }
        return false;
    }
    // The online sign-in page, in a Custom Tab where the browser has them (the null
    // session extra asks for one). It opens in the game's own task, so when its last
    // step opens glob2://signed-in, this singleTask activity returns to the front and
    // the tab goes away. Other browsers open the page normally.
    public boolean openSignInPage(String url) {
        android.content.Intent page = new android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.parse(url));
        Bundle session = new Bundle();
        session.putBinder("android.support.customtabs.extra.SESSION", null);
        page.putExtras(session);
        try { startActivity(page); }
        catch (android.content.ActivityNotFoundException | SecurityException refused) { return false; }
        return true;
    }

    // Invite links (glob2://join?... and the official https://.../j/... App
    // Link). The game thread takes the newest one with takeLaunchLink().
    private static final Object launchLinkLock = new Object();
    private static String launchLink;
    public static String takeLaunchLink() {
        synchronized (launchLinkLock) {
            String link = launchLink;
            launchLink = null;
            return link;
        }
    }
    private static void keepLaunchLink(android.content.Intent intent) {
        if (intent == null || !android.content.Intent.ACTION_VIEW.equals(intent.getAction()) || intent.getData() == null) return;
        String link = intent.getData().toString();
        if (link.length() > 2048 || "signed-in".equals(intent.getData().getHost())) return;
        synchronized (launchLinkLock) { launchLink = link; }
    }
    @Override
    protected void onNewIntent(android.content.Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        keepLaunchLink(intent);
    }

    @Override
    protected void onCreate(Bundle state) {
        keepLaunchLink(getIntent());
        // The release check (src/app/ReleaseCheck.h): release workflows start the
        // game with --es glob2.releaseCheck all (or a step list).
        String releaseCheck = getIntent() == null ? null : getIntent().getStringExtra("glob2.releaseCheck");
        if (releaseCheck != null && releaseCheck.matches("[a-z0-9,]{1,64}")) {
            try { android.system.Os.setenv("GLOB2_RELEASE_CHECK", releaseCheck, true); }
            catch (android.system.ErrnoException ignored) { }
        }
        super.onCreate(state);
        if (mLayout == null) return;
        mLayout.setOnApplyWindowInsetsListener((view, insets) -> {
            int left, top, right, bottom;
            if (Build.VERSION.SDK_INT >= 30) {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars()
                    | WindowInsets.Type.displayCutout());
                keyboardInset = insets.getInsets(WindowInsets.Type.ime()).bottom;
                left = safe.left; top = safe.top; right = safe.right; bottom = safe.bottom;
            } else {
                left = insets.getSystemWindowInsetLeft(); top = insets.getSystemWindowInsetTop();
                right = insets.getSystemWindowInsetRight(); bottom = insets.getStableInsetBottom();
                keyboardInset = insets.getSystemWindowInsetBottom() > bottom ? insets.getSystemWindowInsetBottom() : 0;
                if (Build.VERSION.SDK_INT >= 28 && insets.getDisplayCutout() != null) {
                    left = Math.max(left, insets.getDisplayCutout().getSafeInsetLeft());
                    top = Math.max(top, insets.getDisplayCutout().getSafeInsetTop());
                    right = Math.max(right, insets.getDisplayCutout().getSafeInsetRight());
                    bottom = Math.max(bottom, insets.getDisplayCutout().getSafeInsetBottom());
                }
            }
            // Publish immutable UI geometry; keep the game surface edge to edge.
            uiInsets = new int[] {left, top, right, bottom};
            return insets;
        });
        mLayout.requestApplyInsets();
    }

    // UI state belongs to the main looper. The reservation also prevents a second
    // native request from racing the first runOnUiThread callback.
    private final java.util.concurrent.atomic.AtomicBoolean documentBusy = new java.util.concurrent.atomic.AtomicBoolean();
    private static final int DOCUMENT_REQUEST = 4127;
    private static final int MAX_DOCUMENT_BYTES = 64 * 1024 * 1024;
    private long documentRequest;
    private byte[] documentExport;
    private java.io.File documentExportPath;
    private String documentError;
    private static native void documentResult(long request, int state, byte[] name, byte[] bytes);

    // Crash capture (platforms/mobile/android/CrashCapture.cpp): where the APK's
    // native libraries, Crashpad's handler among them, were extracted.
    public static String nativeLibraryDirectory(android.app.Activity activity) {
        return activity.getApplicationInfo().nativeLibraryDir;
    }

    // An uncaught Java exception is written to the game's reports/crashes/ as text
    // (<id>.java.txt) before Android's own handler ends the app; the next launch
    // offers it as a crash report. Called once by the native game thread.
    public static void captureJavaCrashes(String directory) {
        final Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, failure) -> {
            try {
                java.io.File folder = new java.io.File(directory);
                folder.mkdirs();
                String name = java.util.UUID.randomUUID().toString().replace("-", "");
                java.io.StringWriter text = new java.io.StringWriter();
                text.write("thread: " + thread.getName() + "\n");
                failure.printStackTrace(new java.io.PrintWriter(text, true));
                byte[] bytes = text.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8);
                java.io.File part = new java.io.File(folder, name + ".java.txt.part");
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(part)) {
                    out.write(bytes, 0, Math.min(bytes.length, 64 * 1024));
                }
                part.renameTo(new java.io.File(folder, name + ".java.txt"));
            } catch (Throwable ignored) {
                // Never let the report hide the crash itself.
            }
            if (previous != null) previous.uncaughtException(thread, failure);
        });
    }

    // Play Age Signals (platforms/mobile/android/AgeSignal.cpp). Only the Google Play
    // build has PlayAgeSignals; elsewhere this answers false and the game asks its own
    // question. Called by the native game thread.
    static native void ageSignalAnswered(int code);
    public static boolean requestAgeSignals(android.app.Activity activity) {
        final java.lang.reflect.Method request;
        try {
            request = Class.forName("org.globulation2.glob2.PlayAgeSignals")
                .getDeclaredMethod("request", android.app.Activity.class);
            request.setAccessible(true);
        } catch (ReflectiveOperationException absent) {
            return false;
        }
        activity.runOnUiThread(() -> {
            try {
                request.invoke(null, activity);
            } catch (ReflectiveOperationException | RuntimeException failure) {
                ageSignalAnswered(0);
            }
        });
        return true;
    }

    public boolean openDocument(long request) {
        if (!documentBusy.compareAndSet(false, true)) return false;
        runOnUiThread(() -> {
            documentRequest = request;
            try {
                android.content.Intent intent = new android.content.Intent(android.content.Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(android.content.Intent.CATEGORY_OPENABLE);
                intent.setType("*/*"); // Glob2 validates the extension and complete format after selection.
                startActivityForResult(intent, DOCUMENT_REQUEST);
            } catch (RuntimeException failure) {
                documentResult(request, 3, null, null);
                clearDocument();
            }
        });
        return true;
    }
    public boolean exportDocument(byte[] name, byte[] bytes, byte[] error) {
        if (bytes.length > MAX_DOCUMENT_BYTES || !documentBusy.compareAndSet(false, true)) return false;
        runOnUiThread(() -> {
            documentExport = bytes;
            documentError = new String(error, java.nio.charset.StandardCharsets.UTF_8);
            try {
                android.content.Intent intent = new android.content.Intent(android.content.Intent.ACTION_CREATE_DOCUMENT);
                intent.addCategory(android.content.Intent.CATEGORY_OPENABLE);
                intent.setType("application/octet-stream");
                intent.putExtra(android.content.Intent.EXTRA_TITLE, new String(name, java.nio.charset.StandardCharsets.UTF_8));
                startActivityForResult(intent, DOCUMENT_REQUEST);
            } catch (RuntimeException failure) { exportError(); clearDocument(); }
        });
        return true;
    }
    public boolean exportDocumentPath(byte[] path, byte[] error) {
        final java.io.File file = new java.io.File(new String(path, java.nio.charset.StandardCharsets.UTF_8));
        try {
            // Only application-owned files may be exposed through this bridge.
            String canonical = file.getCanonicalPath();
            boolean privateFile = canonical.startsWith(getFilesDir().getCanonicalPath() + java.io.File.separator) ||
                (getExternalFilesDir(null) != null && canonical.startsWith(getExternalFilesDir(null).getCanonicalPath() + java.io.File.separator));
            if (!privateFile || !file.isFile() || !documentBusy.compareAndSet(false, true)) return false;
        } catch (java.io.IOException e) { return false; }
        runOnUiThread(() -> {
            documentExportPath = file;
            documentError = new String(error, java.nio.charset.StandardCharsets.UTF_8);
            try {
                android.content.Intent intent = new android.content.Intent(android.content.Intent.ACTION_CREATE_DOCUMENT);
                intent.addCategory(android.content.Intent.CATEGORY_OPENABLE);
                intent.setType(file.getName().endsWith(".mp4") ? "video/mp4" : "application/json");
                intent.putExtra(android.content.Intent.EXTRA_TITLE, file.getName());
                startActivityForResult(intent, DOCUMENT_REQUEST);
            } catch (RuntimeException failure) { exportError(); clearDocument(); }
        });
        return true;
    }
    public void cancelDocument(long request) {
        runOnUiThread(() -> {
            if (request != 0 && request == documentRequest) {
                // Clear ownership first: the platform can deliver a late result.
                documentRequest = 0;
                finishActivity(DOCUMENT_REQUEST);
            }
        });
    }
    private void clearDocument() {
        documentRequest = 0;
        documentExport = null;
        documentExportPath = null;
        documentBusy.set(false);
    }
    private void exportError() {
        if (!isFinishing() && !isDestroyed()) new android.app.AlertDialog.Builder(this)
            .setMessage(documentError)
            .setPositiveButton(android.R.string.ok, null).show();
    }
    @Override
    protected void onActivityResult(int requestCode, int resultCode, android.content.Intent data) {
        if (requestCode != DOCUMENT_REQUEST) { super.onActivityResult(requestCode, resultCode, data); return; }
        final long request = documentRequest;
        final byte[] outgoing = documentExport;
        final java.io.File outgoingFile = documentExportPath;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            if (request != 0) documentResult(request, 2, null, null);
            clearDocument();
            return;
        }
        final android.net.Uri uri = data.getData();
        if (outgoing == null && outgoingFile == null && request == 0) { clearDocument(); return; }
        // Keep the reservation while provider I/O runs. Never block the game/UI
        // thread on a cloud provider, and bound data even if its size is unknown.
        new Thread(() -> {
            try {
                if (outgoing != null || outgoingFile != null) {
                    try (java.io.OutputStream stream = getContentResolver().openOutputStream(uri, "wt")) {
                        if (stream == null) throw new java.io.IOException("No output stream");
                        if (outgoing != null) stream.write(outgoing);
                        else try (java.io.InputStream input = new java.io.FileInputStream(outgoingFile)) {
                            byte[] buffer = new byte[65536];
                            for (int count; (count = input.read(buffer)) != -1;) stream.write(buffer, 0, count);
                        }
                        stream.flush();
                    }
                } else {
                    String name = "";
                    try (android.database.Cursor cursor = getContentResolver().query(uri,
                            new String[] {android.provider.OpenableColumns.DISPLAY_NAME, android.provider.OpenableColumns.SIZE}, null, null, null)) {
                        if (cursor != null && cursor.moveToFirst()) {
                            name = cursor.getString(0);
                            if (!cursor.isNull(1) && cursor.getLong(1) > MAX_DOCUMENT_BYTES) throw new java.io.IOException("File too large");
                        }
                    }
                    if (name == null || name.length() > 1024) throw new java.io.IOException("Invalid filename");
                    try (java.io.InputStream stream = getContentResolver().openInputStream(uri);
                         java.io.ByteArrayOutputStream output = new java.io.ByteArrayOutputStream()) {
                        if (stream == null) throw new java.io.IOException("No input stream");
                        byte[] buffer = new byte[65536];
                        int count;
                        while ((count = stream.read(buffer)) != -1) {
                            if (count > MAX_DOCUMENT_BYTES - output.size()) throw new java.io.IOException("File too large");
                            output.write(buffer, 0, count);
                        }
                        documentResult(request, 1, name.getBytes(java.nio.charset.StandardCharsets.UTF_8), output.toByteArray());
                    }
                }
            } catch (Exception | OutOfMemoryError failure) {
                if (outgoing == null && outgoingFile == null) documentResult(request, 3, null, null);
                else runOnUiThread(this::exportError);
            } finally { runOnUiThread(this::clearDocument); }
        }, "Glob2-document").start();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "SDL3", "main" };
    }
}
