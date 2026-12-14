package io.github.iluaii.mira;

import android.os.Bundle;
import android.os.SystemClock;
import android.service.wallpaper.WallpaperService;
import android.view.MotionEvent;
import android.view.SurfaceHolder;

public class MiraWallpaper extends WallpaperService {
    @Override
    public void onCreate() {
        super.onCreate();
        Prefs.applyAll(this);
    }

    @Override
    public Engine onCreateEngine() {
        return new MiraEngine();
    }

    class MiraEngine extends Engine {
        private long h;
        private boolean shown;
        private long lastDown, lastMotion;
        private float lastX, lastY;

        @Override
        public void onCreate(SurfaceHolder holder) {
            super.onCreate(holder);
            setTouchEventsEnabled(true);
            setOffsetNotificationsEnabled(false);
        }

        @Override
        public void onSurfaceCreated(SurfaceHolder holder) {
            super.onSurfaceCreated(holder);
            h = Native.create(holder.getSurface());
            Native.visible(h, isVisible());
        }

        @Override
        public void onSurfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            super.onSurfaceChanged(holder, format, width, height);
            Native.resize(h);
        }

        @Override
        public void onSurfaceDestroyed(SurfaceHolder holder) {
            Native.destroy(h);
            h = 0;
            super.onSurfaceDestroyed(holder);
        }

        @Override
        public void onVisibilityChanged(boolean visible) {
            Native.visible(h, visible);
            if (visible != shown) {
                shown = visible;
                Sound.visible(MiraWallpaper.this, visible);
            }
        }

        @Override
        public void onTouchEvent(MotionEvent e) {
            if (h == 0) return;
            lastMotion = SystemClock.uptimeMillis();
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    down(e.getX(), e.getY());
                    break;
                case MotionEvent.ACTION_MOVE:
                    Native.touch(h, 1, e.getX(), e.getY());
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    Native.touch(h, 2, e.getX(), e.getY());
                    break;
                default:
                    break;
            }
        }

        /** launchers that keep the touches to themselves still send taps */
        @Override
        public Bundle onCommand(String action, int x, int y, int z, Bundle extras, boolean resultRequested) {
            if (h != 0 && "android.wallpaper.tap".equals(action)
                    && SystemClock.uptimeMillis() - lastMotion > 400) {
                down(x, y);
                Native.touch(h, 2, x, y);
            }
            return null;
        }

        private void down(float x, float y) {
            long now = SystemClock.uptimeMillis();
            float dx = x - lastX, dy = y - lastY;
            boolean twice = now - lastDown < 350 && dx * dx + dy * dy < 150f * 150f;
            Native.touch(h, 0, x, y);
            if (twice) {
                Native.touch(h, 3, x, y);
                lastDown = 0;
            } else {
                lastDown = now;
            }
            lastX = x;
            lastY = y;
        }

        @Override
        public void onDestroy() {
            if (shown) {
                shown = false;
                Sound.visible(MiraWallpaper.this, false);
            }
            if (h != 0) Native.destroy(h);
            h = 0;
            super.onDestroy();
        }
    }
}
