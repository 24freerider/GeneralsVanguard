package org.generalsvanguard.android;

import android.app.AlertDialog;
import android.content.Context;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.Display;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;
import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

public final class GameActivity extends SDLActivity {
    static final String EXTRA_RENDERER = "game_renderer";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        // SDLActivity queues its default window style during setup. Apply the
        // game style on the UI thread after that message.
        getWindow().getDecorView().post(this::enterImmersiveMode);
        if (getIntent().getBooleanExtra(Diagnostics.EXTRA_WINDOW, false)
                && mLayout instanceof RelativeLayout) {
            Button diagnostics = new Button(this);
            diagnostics.setText(R.string.diagnostics_short);
            RelativeLayout.LayoutParams position = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
            position.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            position.addRule(RelativeLayout.CENTER_HORIZONTAL);
            mLayout.addView(diagnostics, position);
            diagnostics.setOnClickListener(v -> showDiagnosticWindow());
        }
    }

    private void showDiagnosticWindow() {
        TextView log = new TextView(this);
        log.setTextIsSelectable(true);
        log.setTypeface(android.graphics.Typeface.MONOSPACE);
        int pad = Ui.dp(this, 16);
        log.setPadding(pad, pad, pad, pad);
        log.setText(R.string.collecting);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(log);
        AlertDialog dialog = new AlertDialog.Builder(this).setTitle(R.string.diagnostic_window)
            .setView(scroll).setPositiveButton(R.string.action_ok, null).show();
        new Thread(() -> {
            String tail;
            try {
                tail = Diagnostics.gameLogTail(this, 16 * 1024, openWorld());
            } catch (IOException error) {
                tail = getString(R.string.game_log_unavailable);
            }
            String result = tail;
            runOnUiThread(() -> {
                if (dialog.isShowing() && !isDestroyed()) {
                    log.setText(result);
                }
            });
        }, "game-log-preview").start();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            enterImmersiveMode();
        }
    }

    private void enterImmersiveMode() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        Display display = getWindowManager().getDefaultDisplay();
        Display.Mode current = display.getMode();
        Display.Mode preferred = current;
        // Ask for the closest mode to 120 Hz at the current resolution.
        // Android can choose a lower rate based on power or thermal policy.
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth()
                    && mode.getPhysicalHeight() == current.getPhysicalHeight()
                    && Math.abs(mode.getRefreshRate() - 120) < Math.abs(preferred.getRefreshRate() - 120)) {
                preferred = mode;
            }
        }
        WindowManager.LayoutParams attributes = getWindow().getAttributes();
        attributes.preferredDisplayModeId = preferred.getModeId();
        getWindow().setAttributes(attributes);
        return super.createSDLSurface(context);
    }

    /** The launcher's command-line settings (frame-rate cap), chosen in SettingsActivity. */
    @Override
    protected String[] getArguments() {
        int renderer = getIntent().getIntExtra(EXTRA_RENDERER, 0);
        nativeSetenv("VANGUARD_ANDROID_RENDERER", GameSettings.RENDERERS[renderer]);
        nativeSetenv("VANGUARD_ANDROID_RENDER_SCALE",
            Integer.toString(GameSettings.RENDER_SCALES[GameSettings.renderScale(this)]));
        try {
            Map<String, String> graphics = GameSettings.read(GameSettings.optionsFile(this));
            if (renderer == GameSettings.VULKAN && GameSettings.bool(graphics, "GXAndroidDxvkHud", false)) {
                nativeSetenv("DXVK_HUD", "devinfo,fps,frametimes");
            }
            if (GameSettings.bool(graphics, "GXAndroidDetailedLogging", false)) {
                nativeSetenv("VANGUARD_ANDROID_DIAGNOSTICS", "1");
            }
            int interfaceSize = GameSettings.integer(graphics, "GXUiScale", 100);
            if (interfaceSize != 100) {
                nativeSetenv("GX_UI_LAYOUT", "uniform");
                nativeSetenv("GX_UI_SCALE", Double.toString(interfaceSize / 100.0));
            }
        } catch (IOException error) {
            android.util.Log.w("Vanguard", "Could not read the graphics preferences", error);
        }
        if (renderer == GameSettings.VULKAN) {
            Path dxvk = GameSettings.dxvkConfig(this);
            if (Files.isRegularFile(dxvk)) {
                nativeSetenv("DXVK_CONFIG_FILE", dxvk.toString());
            }
        }
        nativeSetenv("VANGUARD_ANDROID_DIAGNOSTICS",
            getIntent().getBooleanExtra(Diagnostics.EXTRA_WINDOW, false) ? "1" : "0");
        int[] overrides = getIntent().getIntArrayExtra(Diagnostics.EXTRA_GRAPHICS);
        for (Diagnostics.GraphicsOption option : Diagnostics.GraphicsOption.values()) {
            int i = option.ordinal();
            int value = overrides != null && i < overrides.length ? overrides[i] : -1;
            nativeSetenv(option.key, value < 0 ? "" : Integer.toString(value));
        }
        return GameSettings.arguments(this);
    }

    private boolean openWorld() {
        return OpenWorldRuntime.BUNDLED && getIntent().getBooleanExtra(OpenWorld.EXTRA_ENABLED, false);
    }

    @Override
    protected void main() {
        if (!openWorld()) {
            super.main();
            return;
        }
        try {
            OpenWorldRuntime.start(this);
        } catch (IOException | RuntimeException error) {
            android.util.Log.e("Vanguard", "Could not start Open World", error);
            runOnUiThread(() -> {
                Toast.makeText(this, R.string.open_world_start_failed, Toast.LENGTH_LONG).show();
                finish();
                // Open World has already loaded its engine into this isolated process.
                android.os.Process.killProcess(android.os.Process.myPid());
            });
            return;
        }
        try {
            nativeSetenv("VANGUARD_OPENWORLD_DIR", OpenWorld.directory(this).toString());
            super.main();
        } finally {
            OpenWorldRuntime.stop();
        }
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", openWorld() ? OpenWorld.LIBRARY : "main"};
    }

    @Override
    public void onBackPressed() {
        long time = SystemClock.uptimeMillis();
        dispatchKeyEvent(new KeyEvent(time, time, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ESCAPE, 0));
        dispatchKeyEvent(new KeyEvent(time, time, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ESCAPE, 0));
    }
}
