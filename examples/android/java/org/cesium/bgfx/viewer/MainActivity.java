package org.cesium.bgfx.viewer;

import android.os.Bundle;
import android.view.ViewGroup;
import android.widget.RelativeLayout;
import java.io.File;
import java.nio.file.Files;
import org.libsdl.app.SDLActivity;

/** SDL activity that renders at a fraction of the screen resolution (the compositor scales it up). */
public class MainActivity extends SDLActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        float scale = 0.5f; // override with files/scale.txt, e.g. 0.75 or 1
        try {
            File f = new File(getExternalFilesDir(null), "scale.txt");
            if (f.exists()) {
                scale = Float.parseFloat(new String(Files.readAllBytes(f.toPath())).trim());
            }
        } catch (Exception ignored) {
        }
        if (scale >= 1.0f || scale <= 0.1f) {
            return;
        }
        final float s = scale;
        // Keep the view the size of its parent: a fixed buffer size must not shrink the view.
        mSurface.setLayoutParams(new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        // Follow the view's real size on every layout (rotation, system bars): the fixed
        // size does not change the view's size, only the buffer drawn into it.
        mSurface.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            int w = r - l;
            int h = b - t;
            if (w > 0 && h > 0) {
                mSurface.getHolder().setFixedSize(Math.round(w * s), Math.round(h * s));
            }
        });
    }
}
