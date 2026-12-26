package org.viisports.quest;

import android.content.Context;
import android.view.SurfaceHolder;

import org.libsdl.app.SDLSurface;

/**
 * Stock SDLSurface plus the two calls Aurora needs around every surface change (aurora/android.h):
 * Aurora presents only while the surface is known to be usable and must never touch an
 * ANativeWindow SDL is replacing or destroying.
 *
 * The buffer is pinned to 1280x720: the Android surface is never shown in the headset, yet SDL
 * sizes it to the whole display (4128x2208 on a Quest 3). Aurora sizes its presentation snapshot
 * (the menu virtual screen's image) from it.
 */
public class QuestSurface extends SDLSurface {
    private static final int BUFFER_WIDTH = 1280;
    private static final int BUFFER_HEIGHT = 720;

    public QuestSurface(Context context) {
        super(context);
        getHolder().setFixedSize(BUFFER_WIDTH, BUFFER_HEIGHT);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        nativeBeginSurfaceMutation();
        try {
            super.surfaceChanged(holder, format, width, height);
        } finally {
            nativeEndSurfaceMutation(mIsSurfaceReady);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        nativeBeginSurfaceMutation();
        try {
            super.surfaceDestroyed(holder);
        } finally {
            nativeEndSurfaceMutation(false);
        }
    }

    private native void nativeBeginSurfaceMutation();
    private native void nativeEndSurfaceMutation(boolean ready);
}
