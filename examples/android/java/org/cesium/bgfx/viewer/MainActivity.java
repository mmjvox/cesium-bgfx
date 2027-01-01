package org.cesium.bgfx.viewer;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.libsdl.app.SDLActivity;

/**
 * The viewer as an Android app. SDLActivity runs the native viewer; this class adds
 * <ul>
 *   <li>a panel (the round button at the top right) to paste a Cesium ion token and load with it,</li>
 *   <li>buttons that send the viewer's keyboard shortcuts (home view, quality, scene mode, clock, ...),</li>
 *   <li>a resolution slider: the viewer renders at a fraction of the screen size, which the system
 *       scales up (the main lever for the frame rate on phones).</li>
 * </ul>
 * The token and settings are kept in the app's private storage. "Load" writes the viewer's options to
 * files/args.txt and restarts the app, because the native viewer reads them once at start-up.
 */
public class MainActivity extends SDLActivity {
    private static final String PREFS = "viewer";
    private static final int[] QUALITY_KEYS = {
        KeyEvent.KEYCODE_0, KeyEvent.KEYCODE_1, KeyEvent.KEYCODE_2, KeyEvent.KEYCODE_3, KeyEvent.KEYCODE_4};
    private static final String[] QUALITY_NAMES = {"Auto", "Low", "Medium", "High", "Ultra"};

    private final Handler ui = new Handler(Looper.getMainLooper());
    private SharedPreferences prefs;
    private float scale = 0.5f;
    private int quality = 1; // index into QUALITY_NAMES, applied at the next Load

    private View panel;
    private EditText tokenField;
    private EditText assetField;
    private EditText extraField;
    private CheckBox hideHud;
    private TextView status;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        scale = prefs.getFloat("scale", 0.5f);
        quality = prefs.getInt("quality", 1);
        applyResolutionScale();
        buildUi();
        if (prefs.getString("token", "").isEmpty()) {
            panel.setVisibility(View.VISIBLE); // first run: ask for the token
        }
    }

    // ---------------------------------------------------------------- resolution

    /** Draws into a smaller buffer than the screen; the compositor scales it up. */
    private void applyResolutionScale() {
        // The view must stay the size of its parent, or the fixed buffer size would shrink the view.
        mSurface.setLayoutParams(new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        mSurface.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> setBufferSize(r - l, b - t));
    }

    private void setBufferSize(int w, int h) {
        if (w <= 0 || h <= 0) {
            return;
        }
        if (scale >= 0.999f) {
            mSurface.getHolder().setSizeFromLayout();
        } else {
            mSurface.getHolder().setFixedSize(Math.round(w * scale), Math.round(h * scale));
        }
    }

    // ---------------------------------------------------------------- keys

    private void tap(int keyCode) {
        onNativeKeyDown(keyCode);
        ui.postDelayed(() -> onNativeKeyUp(keyCode), 60);
    }

    /** A button that holds the key down while it is pressed (zoom, sun, ...). */
    private Button holdButton(String label, int keyCode) {
        Button b = button(label);
        b.setOnTouchListener((v, e) -> {
            if (e.getAction() == MotionEvent.ACTION_DOWN) {
                onNativeKeyDown(keyCode);
            } else if (e.getAction() == MotionEvent.ACTION_UP || e.getAction() == MotionEvent.ACTION_CANCEL) {
                onNativeKeyUp(keyCode);
            }
            return false;
        });
        return b;
    }

    private Button tapButton(String label, int keyCode) {
        Button b = button(label);
        b.setOnClickListener(v -> tap(keyCode));
        return b;
    }

    // ---------------------------------------------------------------- load / restart

    // Everything the panel controls is remembered: the text fields, the HUD switch, quality, resolution and
    // the scene mode are saved as they change, and args.txt (what the viewer starts with) is kept in step,
    // so the next start comes back the way the app was left.
    private void saveSettings() {
        if (assetField == null) {
            return;
        }
        prefs.edit()
                .putString("asset", assetField.getText().toString().trim())
                .putString("extra", extraField.getText().toString().trim())
                .putBoolean("hideHud", hideHud.isChecked())
                .putFloat("scale", scale)
                .putInt("quality", quality)
                .commit(); // synchronous: the process may be killed right after
    }

    private static final String[] MODE_ARGS = {"3d", "2d", "columbus"};

    /** Writes the options the viewer starts with from the saved settings. False (with a message) on failure. */
    private boolean writeArgs() {
        String token = prefs.getString("token", "");
        if (token.isEmpty()) {
            return true; // nothing to load yet
        }
        String asset = prefs.getString("asset", "");
        String extra = prefs.getString("extra", "");
        StringBuilder args = new StringBuilder("--renderer vk --msaa 1 --quality ")
                .append(QUALITY_NAMES[prefs.getInt("quality", 1)].toLowerCase()).append(" --mode ")
                .append(MODE_ARGS[prefs.getInt("mode", 0)]).append(" --ion-token ").append(token);
        if (!asset.isEmpty()) {
            args.append(" --ion-asset ").append(asset);
        }
        if (prefs.getBoolean("hideHud", false)) {
            args.append(" --no-hud");
        }
        if (!extra.isEmpty()) {
            args.append(' ').append(extra);
        }
        try (FileOutputStream out = new FileOutputStream(new File(getFilesDir(), "args.txt"))) {
            out.write(args.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            status.setText("Could not save the options: " + e.getMessage());
            return false;
        }
        return true;
    }

    private Button modeButton(String label, int key, int mode) {
        Button b = button(label);
        b.setOnClickListener(v -> {
            prefs.edit().putInt("mode", mode).commit();
            writeArgs();
            tap(key);
        });
        return b;
    }

    private void remember() {
        saveSettings();
        writeArgs();
    }

    private void load() {
        String token = tokenField.getText().toString().trim();
        if (token.isEmpty()) {
            status.setText("Paste a Cesium ion access token first.");
            return;
        }
        prefs.edit().putString("token", token).commit();
        saveSettings();
        if (!writeArgs()) {
            return;
        }
        status.setText("Loading...");
        restart();
    }

    /** The native viewer reads its options once, so a new load needs a new process. */
    private void restart() {
        Intent intent = new Intent(this, MainActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        startActivity(intent);
        ui.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 250);
    }

    private void clearToken() {
        tokenField.setText("");
        prefs.edit().remove("token").apply();
        new File(getFilesDir(), "args.txt").delete();
        status.setText("Token removed. Paste a new one and tap Load.");
    }

    private void pasteToken() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        ClipData clip = cm == null ? null : cm.getPrimaryClip();
        if (clip != null && clip.getItemCount() > 0 && clip.getItemAt(0).getText() != null) {
            tokenField.setText(clip.getItemAt(0).getText().toString().trim());
            status.setText("Pasted. Tap Load.");
        } else {
            status.setText("The clipboard is empty.");
        }
    }

    /** A token from an earlier adb-pushed args.txt, so upgrading does not lose it. */
    private String legacyToken() {
        try {
            File f = new File(getExternalFilesDir(null), "args.txt");
            if (f.exists()) {
                Matcher m = Pattern.compile("--ion-token\\s+(\\S+)")
                        .matcher(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8));
                if (m.find()) {
                    return m.group(1);
                }
            }
        } catch (Exception ignored) {
        }
        return "";
    }

    // ---------------------------------------------------------------- UI

    private int dp(float v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private Button button(String label) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(13);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(8), 0, dp(8), 0);
        return b;
    }

    private TextView label(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextColor(Color.rgb(160, 200, 230));
        t.setTextSize(12);
        t.setPadding(0, dp(10), 0, dp(2));
        return t;
    }

    private EditText field(String hint, String value, boolean multiline) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setText(value);
        e.setTextColor(Color.WHITE);
        e.setHintTextColor(Color.GRAY);
        e.setTextSize(13);
        GradientDrawable box = new GradientDrawable();
        box.setColor(Color.rgb(30, 42, 56));
        box.setCornerRadius(dp(6));
        box.setStroke(dp(1), Color.rgb(70, 95, 120));
        e.setBackground(box);
        e.setPadding(dp(10), dp(8), dp(10), dp(8));
        e.setSingleLine(!multiline);
        if (!multiline) {
            e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        }
        return e;
    }

    private LinearLayout row(View... views) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        for (View v : views) {
            r.addView(v, new LinearLayout.LayoutParams(0, dp(42), 1f));
        }
        return r;
    }

    private void buildUi() {
        FrameLayout root = new FrameLayout(this);

        // The round button that opens and closes the panel.
        Button toggle = new Button(this);
        toggle.setText("\u2630");
        toggle.setTextSize(18);
        toggle.setPadding(0, 0, 0, 0);
        GradientDrawable round = new GradientDrawable();
        round.setShape(GradientDrawable.OVAL);
        round.setColor(Color.argb(190, 16, 24, 32));
        toggle.setBackground(round);
        toggle.setTextColor(Color.WHITE);
        FrameLayout.LayoutParams tp = new FrameLayout.LayoutParams(dp(46), dp(46), Gravity.TOP | Gravity.END);
        tp.setMargins(0, dp(8), dp(8), 0);
        root.addView(toggle, tp);

        // The panel.
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(14), dp(10), dp(14), dp(14));

        TextView title = new TextView(this);
        title.setText("Cesium bgfx");
        title.setTextColor(Color.WHITE);
        title.setTextSize(18);
        content.addView(title);
        status = new TextView(this);
        status.setTextColor(Color.rgb(255, 214, 120));
        status.setTextSize(12);
        content.addView(status);

        // Token.
        content.addView(label("Cesium ion access token"));
        String token = prefs.getString("token", "");
        if (token.isEmpty()) {
            token = legacyToken();
        }
        tokenField = field("Paste your token here", token, false);
        tokenField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        content.addView(tokenField);
        CheckBox show = new CheckBox(this);
        show.setText("Show token");
        show.setTextColor(Color.LTGRAY);
        show.setTextSize(12);
        show.setOnCheckedChangeListener((v, checked) -> {
            int type = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                    | (checked ? InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD : InputType.TYPE_TEXT_VARIATION_PASSWORD);
            tokenField.setInputType(type);
            tokenField.setSelection(tokenField.getText().length());
        });
        Button paste = button("Paste");
        paste.setOnClickListener(v -> pasteToken());
        Button clear = button("Remove token");
        clear.setOnClickListener(v -> clearToken());
        Button loadBtn = button("Load");
        loadBtn.setOnClickListener(v -> {
            hideKeyboard();
            load();
        });
        content.addView(row(paste, clear, loadBtn));
        content.addView(show);

        // Advanced.
        content.addView(label("Cesium ion asset ID (empty = Google Photorealistic 3D Tiles)"));
        assetField = field("2275207", prefs.getString("asset", ""), false);
        assetField.setInputType(InputType.TYPE_CLASS_NUMBER);
        assetField.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence c, int a, int b, int d) {}
            public void onTextChanged(CharSequence c, int a, int b, int d) {}
            public void afterTextChanged(android.text.Editable e) { remember(); }
        });
        content.addView(assetField);
        content.addView(label("Extra viewer options (e.g. --lon 2.29 --lat 48.86 --sse 24)"));
        extraField = field("--help lists all options", prefs.getString("extra", ""), true);
        extraField.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence c, int a, int b, int d) {}
            public void onTextChanged(CharSequence c, int a, int b, int d) {}
            public void afterTextChanged(android.text.Editable e) { remember(); }
        });
        content.addView(extraField);
        hideHud = new CheckBox(this);
        hideHud.setText("Hide the HUD text (applies at the next start; data credits stay)");
        hideHud.setTextColor(Color.LTGRAY);
        hideHud.setTextSize(12);
        hideHud.setChecked(prefs.getBoolean("hideHud", false));
        hideHud.setOnCheckedChangeListener((v, checked) -> remember());
        content.addView(hideHud);

        // Quality.
        content.addView(label("Quality (applied now and remembered)"));
        Button[] q = new Button[QUALITY_NAMES.length];
        for (int i = 0; i < q.length; i++) {
            final int idx = i;
            q[i] = button(QUALITY_NAMES[i]);
            q[i].setOnClickListener(v -> {
                quality = idx;
                remember();
                tap(QUALITY_KEYS[idx]);
                status.setText("Quality: " + QUALITY_NAMES[idx]);
            });
        }
        content.addView(row(q));

        // Resolution.
        TextView resText = label("Resolution: " + Math.round(scale * 100) + "% of the screen (lower = smoother)");
        content.addView(resText);
        SeekBar res = new SeekBar(this);
        res.setMax(70); // 30%..100%
        res.setProgress(Math.round(scale * 100) - 30);
        res.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar s, int progress, boolean fromUser) {
                scale = (progress + 30) / 100f;
                resText.setText("Resolution: " + (progress + 30) + "% of the screen (lower = smoother)");
                if (fromUser) {
                    setBufferSize(mSurface.getWidth(), mSurface.getHeight());
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar s) {
            }

            @Override
            public void onStopTrackingTouch(SeekBar s) {
                remember();
            }
        });
        content.addView(res);

        // Camera and scene.
        content.addView(label("Camera"));
        content.addView(row(tapButton("Home", KeyEvent.KEYCODE_R), holdButton("Zoom +", KeyEvent.KEYCODE_E),
                holdButton("Zoom \u2212", KeyEvent.KEYCODE_Q), tapButton("Track", KeyEvent.KEYCODE_T)));
        content.addView(label("Scene"));
        content.addView(row(modeButton("3D", KeyEvent.KEYCODE_F1, 0), modeButton("2D", KeyEvent.KEYCODE_F2, 1),
                modeButton("Columbus", KeyEvent.KEYCODE_F3, 2)));
        content.addView(label("Sun"));
        content.addView(row(holdButton("\u25C0 Azimuth", KeyEvent.KEYCODE_LEFT_BRACKET),
                holdButton("Azimuth \u25B6", KeyEvent.KEYCODE_RIGHT_BRACKET),
                holdButton("Elev \u2212", KeyEvent.KEYCODE_MINUS), holdButton("Elev +", KeyEvent.KEYCODE_EQUALS)));
        content.addView(label("Clock"));
        content.addView(row(tapButton("Play/Pause", KeyEvent.KEYCODE_SPACE), tapButton("Slower", KeyEvent.KEYCODE_COMMA),
                tapButton("Faster", KeyEvent.KEYCODE_PERIOD), tapButton("Reverse", KeyEvent.KEYCODE_BACKSLASH)));

        Button close = button("Close panel");
        close.setOnClickListener(v -> {
            hideKeyboard();
            panel.setVisibility(View.GONE);
        });
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(44));
        cp.topMargin = dp(12);
        content.addView(close, cp);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(content);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.argb(225, 12, 18, 26));
        bg.setCornerRadius(dp(14));
        scroll.setBackground(bg);
        panel = scroll;
        panel.setVisibility(View.GONE);
        FrameLayout.LayoutParams pp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP);
        pp.setMargins(dp(8), dp(60), dp(8), dp(8));
        root.addView(panel, pp);

        toggle.setOnClickListener(v -> {
            boolean open = panel.getVisibility() == View.VISIBLE;
            if (open) {
                hideKeyboard();
            }
            panel.setVisibility(open ? View.GONE : View.VISIBLE);
        });

        addContentView(root, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        status.setText(token.isEmpty()
                ? "Paste your Cesium ion token and tap Load."
                : "Token saved. Tap Load to (re)start the viewer with these settings.");
    }

    private void hideKeyboard() {
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        View focus = getCurrentFocus();
        if (imm != null && focus != null) {
            imm.hideSoftInputFromWindow(focus.getWindowToken(), 0);
            focus.clearFocus();
        }
    }
}
