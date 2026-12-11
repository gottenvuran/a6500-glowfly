package dev.glowfly;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;

/** Glowfly for the Sony a6500: shows the native 320x240 game at 640x480 (scaled in C, written straight to the
 *  surface; a Canvas path remains as a fallback) and feeds it button and touch presses. */
public class GlowflyActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "Glowfly";
    static final int W = 320, H = 240;       // native frame; drawn 2x onto the 640x480 screen

    // a6500 scan codes (Sony buttons report keyCode 0)
    static final int SC_SHUTTER_HALF = 516, SC_SHUTTER_HALF_2 = 517, SC_SHUTTER_FULL = 518;
    static final int SC_CENTER = 232, SC_UP = 103, SC_C1 = 622, SC_MENU = 514;

    static { System.loadLibrary("glowfly"); }
    private static native void nativeInit(String saveDir);
    /** Steps and draws a frame; returns 1 if it already went to the screen, 0 if `frame` must be drawn. */
    private static native int nativeTick(Bitmap frame, long nanos);
    private static native void nativeSetSurface(android.view.Surface s);
    private static native void nativeFlap();

    private static boolean started;
    private SurfaceHolder holder;
    private volatile boolean surfaceReady;
    private volatile SonyAudio audio;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        SurfaceView v = new SurfaceView(this);
        holder = v.getHolder();
        holder.addCallback(this);
        v.setOnTouchListener(new View.OnTouchListener() {
            public boolean onTouch(View view, MotionEvent e) {
                int a = e.getActionMasked();
                if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) nativeFlap();
                return true;
            }
        });
        setContentView(v);
    }

    @Override
    protected void onResume() {
        super.onResume();
        Intent i = new Intent("com.android.server.DAConnectionManagerService.AppInfoReceive");
        i.putExtra("package_name", getComponentName().getPackageName());
        i.putExtra("class_name", getComponentName().getClassName());
        sendBroadcast(i);
        setAutoPowerOff(false);
    }

    @Override
    protected void onPause() {
        // The firmware audio session must be closed before the process goes away, or sound stays off
        // until the camera restarts.
        if (audio != null) { audio.stop(); audio = null; }
        setAutoPowerOff(true);
        super.onPause();
    }

    @Override
    protected void onStop() {
        super.onStop();
        android.os.Process.killProcess(android.os.Process.myPid());   // simplest: always start fresh
    }

    private void setAutoPowerOff(boolean enable) {
        Intent i = new Intent("com.android.server.DAConnectionManagerService.apo");
        i.putExtra("apo_info", enable ? "APO/NORMAL" : "APO/NO");
        sendBroadcast(i);
    }

    @Override public void surfaceCreated(SurfaceHolder h) {}

    @Override
    public void surfaceChanged(SurfaceHolder h, int format, int w, int hgt) {
        Log.i(TAG, "surface " + w + "x" + hgt + " format=" + format);
        nativeSetSurface(h.getSurface());
        surfaceReady = true;
        if (!started) {
            started = true;
            new Thread(new Runnable() { public void run() { gameLoop(); } }, "game").start();
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder h) {
        surfaceReady = false;
        nativeSetSurface(null);   // waits for a frame in progress, so the surface is not used after this
    }

    private void gameLoop() {
        Bitmap frame = Bitmap.createBitmap(W, H, Bitmap.Config.RGB_565);   // matches the camera surface
        nativeInit(getFilesDir().getAbsolutePath());
        audio = new SonyAudio();
        audio.start();
        android.graphics.Rect dst = null;
        while (true) {
            long a = System.nanoTime();
            int shown = nativeTick(frame, a);
            work += System.nanoTime() - a;
            if (!surfaceReady) { try { Thread.sleep(30); } catch (InterruptedException e) {} continue; }
            if (shown != 0) { logFrame(); continue; }
            Canvas c = holder.lockCanvas();
            if (c == null) continue;
            long d0 = System.nanoTime();
            if (dst == null) {
                int x = (c.getWidth() - 2 * W) / 2, y = (c.getHeight() - 2 * H) / 2;
                dst = new android.graphics.Rect(x, y, x + 2 * W, y + 2 * H);
            }
            c.drawBitmap(frame, null, dst, null);   // no Paint: nearest-neighbour, keeps the pixel art sharp
            draw += System.nanoTime() - d0;
            holder.unlockCanvasAndPost(c);
            logFrame();
        }
    }

    private long frames, t0 = System.currentTimeMillis(), work, draw;

    private void logFrame() {
        if (++frames % 300 != 0) return;
        long t = System.currentTimeMillis();
        Log.i(TAG, "fps=" + (300000 / Math.max(1, t - t0)) + " tick ms/frame (incl. display wait)=" + work / 300 / 1e6
                + " canvas ms/frame=" + draw / 300 / 1e6);
        t0 = t;
        work = draw = 0;
    }

    private boolean isFlapKey(int sc) {
        return sc == SC_SHUTTER_FULL || sc == SC_CENTER || sc == SC_C1 || sc == SC_UP;
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent e) {
        int sc = e.getScanCode();
        if (isFlapKey(sc)) { if (e.getRepeatCount() == 0) nativeFlap(); return true; }
        if (sc == SC_SHUTTER_HALF || sc == SC_SHUTTER_HALF_2) return true;   // half press: nothing
        return super.onKeyDown(keyCode, e);
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent e) {
        int sc = e.getScanCode();
        if (sc == SC_MENU) { finish(); return true; }
        if (isFlapKey(sc) || sc == SC_SHUTTER_HALF || sc == SC_SHUTTER_HALF_2) return true;
        return super.onKeyUp(keyCode, e);
    }
}
