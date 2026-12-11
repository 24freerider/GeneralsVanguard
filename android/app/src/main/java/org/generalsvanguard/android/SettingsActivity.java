package org.generalsvanguard.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;
import android.widget.LinearLayout;
import android.widget.EditText;
import android.widget.AdapterView;
import android.view.View;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.nio.file.Path;
import java.nio.file.Files;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Map;

/** Some of the desktop launcher's settings, written where the game reads them. */
public final class SettingsActivity extends Activity {
    // Frame-rate choices, as the launcher's list: the value passed with -fps, 0 = game default, -1 = no cap.
    private static final int[] FPS_VALUES = {GameSettings.FPS_DEFAULT, 30, 60, 90, 120, GameSettings.FPS_UNLIMITED};
    // Options.ini StaticGameLOD names (GameLOD.cpp); null keeps whatever the game has (Custom included).
    private static final String[] DETAIL_VALUES = {null, "Low", "Medium", "High", "VeryHigh"};

    private Map<String, String> options;
    private Spinner fps;
    private Spinner detail;
    private Spinner renderer;
    private Spinner renderScale;
    private SeekBar textScale;
    private SeekBar interfaceScale;
    private Switch attackMove;
    private Switch alternateMouse;
    private Switch dxvkHud;
    private Switch detailedLogging;
    private Switch governor;
    private Switch ground;
    private Switch fxLight;
    private Switch fog;
    private Switch money;
    private Switch onePan;
    private Switch debugMenu;
    private SeekBar zoom;
    private TextView zoomLabel;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            options = GameSettings.read(GameSettings.optionsFile(this));
        } catch (IOException error) {
            Log.w("Vanguard", "Options.ini could not be read", error);
            options = new LinkedHashMap<>();
        }

        LinearLayout page = Ui.page(this);
        Ui.title(this, page, getString(R.string.settings), getString(R.string.settings_note));

        LinearLayout perf = Ui.card(this, page);
        Ui.heading(this, perf).setText(R.string.section_performance);
        fps = Ui.spinner(this, perf, R.string.fps_limit, R.array.fps_choices);
        int held = GameSettings.fpsLimit(this);
        for (int i = 0; i < FPS_VALUES.length; ++i) {
            if (FPS_VALUES[i] == held) {
                fps.setSelection(i);
            }
        }
        detail = Ui.spinner(this, perf, R.string.detail, R.array.detail_choices);
        String lod = options.get("StaticGameLOD");
        for (int i = 1; i < DETAIL_VALUES.length; ++i) {
            if (DETAIL_VALUES[i].equalsIgnoreCase(lod)) {
                detail.setSelection(i);
            }
        }
        governor = Ui.toggle(this, perf, R.string.look_governor, R.string.look_governor_note,
            GameSettings.bool(options, "GXLookGovernor", true));

        LinearLayout gfx = Ui.card(this, page);
        Ui.heading(this, gfx).setText(R.string.section_graphics);
        renderer = Ui.spinner(this, gfx, R.string.renderer, R.array.renderer_choices);
        renderer.setSelection(GameSettings.renderer(this));
        TextView gpu = Ui.text(this, gfx, 13, Ui.MUTED);
        new Thread(() -> {
            String name = Diagnostics.gpu();
            runOnUiThread(() -> {
                if (!isDestroyed()) {
                    gpu.setText(getString(R.string.gpu_name, name));
                }
            });
        }, "launcher-gpu").start();
        LinearLayout gles = Ui.card(this, gfx);
        renderScale = Ui.spinner(this, gles, R.string.render_scale, R.array.render_scale_choices);
        renderScale.setSelection(GameSettings.renderScale(this));
        LinearLayout vulkan = Ui.card(this, gfx);
        Ui.button(this, vulkan, R.string.dxvk_config, false, v -> editDxvkConfig());
        dxvkHud = Ui.toggle(this, vulkan, R.string.dxvk_hud, R.string.dxvk_hud_note,
            GameSettings.bool(options, "GXAndroidDxvkHud", false));
        renderer.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                gles.setVisibility(position == GameSettings.VULKAN ? View.GONE : View.VISIBLE);
                vulkan.setVisibility(position == GameSettings.VULKAN ? View.VISIBLE : View.GONE);
            }

            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        Ui.button(this, gfx, R.string.pc_graphics_preset, false, v -> {
            renderer.setSelection(GameSettings.VULKAN);
            detail.setSelection(DETAIL_VALUES.length - 1);
            governor.setChecked(false);
            renderScale.setSelection(0);
            ground.setChecked(true);
            fxLight.setChecked(true);
        });
        ground = Ui.toggle(this, gfx, R.string.ground, R.string.ground_note,
            GameSettings.bool(options, "GXGround", true));
        fxLight = Ui.toggle(this, gfx, R.string.fx_light, R.string.fx_light_note,
            GameSettings.bool(options, "GXFxLight", false));
        fog = Ui.toggle(this, gfx, R.string.fog, R.string.fog_note,
            GameSettings.bool(options, "GXFogInterpolation", true));

        LinearLayout play = Ui.card(this, page);
        Ui.heading(this, play).setText(R.string.section_gameplay);
        int textPercent = GameSettings.integer(options, "ResolutionFontAdjustment", 70);
        textScale = sizeSlider(play, R.string.game_text_size, 0, 150, textPercent < 0 ? 70 : textPercent, 1);
        interfaceScale = sizeSlider(play, R.string.game_interface_scale, 100, 200,
            GameSettings.integer(options, "GXUiScale", 100), 10);
        alternateMouse = Ui.toggle(this, play, R.string.alternate_mouse, R.string.alternate_mouse_note,
            GameSettings.bool(options, "UseAlternateMouse", false));
        attackMove = Ui.toggle(this, play, R.string.double_click_attack_move, R.string.double_click_attack_move_note,
            GameSettings.bool(options, "UseDoubleClickAttackMove", false));
        onePan = Ui.toggle(this, play, R.string.one_pan, R.string.one_pan_note,
            GameSettings.bool(options, "GXTouchOneFingerPan", true));
        money = Ui.toggle(this, play, R.string.money, R.string.money_note,
            GameSettings.bool(options, "ShowMoneyPerMinute", false));
        zoomLabel = Ui.text(this, play, 15, Ui.TEXT);
        zoom = new SeekBar(this);
        zoom.setMax(28); // 2 to 30 percent, LookAtXlat's range
        zoom.setProgress(Math.max(2, Math.min(30, GameSettings.integer(options, "GXWheelZoomPercent", 10))) - 2);
        zoom.setProgressTintList(android.content.res.ColorStateList.valueOf(Ui.ACCENT));
        zoom.setThumbTintList(android.content.res.ColorStateList.valueOf(Ui.ACCENT));
        zoom.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) { showZoom(); }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        play.addView(zoom);
        showZoom();

        LinearLayout adv = Ui.card(this, page);
        Ui.heading(this, adv).setText(R.string.section_advanced);
        detailedLogging = Ui.toggle(this, adv, R.string.detailed_graphics_logging, R.string.detailed_graphics_logging_note,
            GameSettings.bool(options, "GXAndroidDetailedLogging", false));
        debugMenu = Ui.toggle(this, adv, R.string.debug_menu, R.string.debug_menu_note,
            GameSettings.bool(options, "DebugMenu", false));

        Ui.button(this, page, R.string.save, true, v -> save());
        Ui.button(this, page, R.string.reset, false, v -> {
            fps.setSelection(0);
            detail.setSelection(0);
            renderer.setSelection(0);
            renderScale.setSelection(0);
            textScale.setProgress(70);
            interfaceScale.setProgress(0);
            alternateMouse.setChecked(false);
            attackMove.setChecked(false);
            dxvkHud.setChecked(false);
            detailedLogging.setChecked(false);
            governor.setChecked(true);
            ground.setChecked(true);
            fxLight.setChecked(false);
            fog.setChecked(true);
            money.setChecked(false);
            onePan.setChecked(true);
            zoom.setProgress(10 - 2);
            debugMenu.setChecked(false);
        });
        Ui.button(this, page, R.string.share_diagnostics, false, v -> shareDiagnostics());
    }

    private SeekBar sizeSlider(LinearLayout parent, int label, int min, int max, int current, int step) {
        TextView title = Ui.text(this, parent, 15, Ui.TEXT);
        SeekBar slider = new SeekBar(this);
        slider.setId(label);
        title.setLabelFor(label);
        slider.setMax((max - min) / step);
        slider.setProgress(Math.max(min, Math.min(max, current)) / step - min / step);
        title.setText(getString(label, min + slider.getProgress() * step));
        slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar view, int value, boolean user) {
                title.setText(getString(label, min + value * step));
            }
            @Override public void onStartTrackingTouch(SeekBar view) {}
            @Override public void onStopTrackingTouch(SeekBar view) {}
        });
        parent.addView(slider);
        return slider;
    }

    private void editDxvkConfig() {
        Path config = GameSettings.dxvkConfig(this);
        EditText editor = new EditText(this);
        editor.setTypeface(android.graphics.Typeface.MONOSPACE);
        editor.setInputType(android.text.InputType.TYPE_CLASS_TEXT
            | android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        editor.setMinLines(6);
        editor.setMaxLines(12);
        try {
            Path bundled = getFilesDir().toPath().resolve("GameData").resolve("dxvk.conf");
            Path source = Files.isRegularFile(config) ? config : bundled;
            if (Files.isRegularFile(source)) {
                editor.setText(new String(Files.readAllBytes(source), StandardCharsets.UTF_8));
            }
        } catch (IOException error) {
            Toast.makeText(this, error.getLocalizedMessage(), Toast.LENGTH_LONG).show();
            return;
        }

        new AlertDialog.Builder(this).setTitle(R.string.dxvk_config).setView(editor)
            .setPositiveButton(R.string.save, (d, w) -> writeDxvkConfig(config, editor.getText().toString()))
            .setNeutralButton(R.string.reset, (d, w) -> writeDxvkConfig(config, ""))
            .setNegativeButton(R.string.action_cancel, null).show();
    }

    private void writeDxvkConfig(Path config, String contents) {
        try {
            if (contents.trim().isEmpty()) {
                Files.deleteIfExists(config);
            } else {
                Files.createDirectories(config.getParent());
                Path temporary = config.resolveSibling("dxvk.conf.tmp");
                Files.write(temporary, contents.getBytes(StandardCharsets.UTF_8));
                Files.move(temporary, config, java.nio.file.StandardCopyOption.REPLACE_EXISTING,
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE);
            }
            Toast.makeText(this, R.string.saved, Toast.LENGTH_SHORT).show();
        } catch (IOException error) {
            Toast.makeText(this, getString(R.string.save_failed, error.getLocalizedMessage()), Toast.LENGTH_LONG).show();
        }
    }

    /** Device, GPU, settings and the recent log, to send with a bug report. */
    private void shareDiagnostics() {
        Toast.makeText(this, R.string.collecting, Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            String report = Diagnostics.report(this);
            runOnUiThread(() -> {
                if (isDestroyed()) {
                    return;
                }
                new AlertDialog.Builder(this)
                    .setTitle(R.string.share_diagnostics)
                    .setPositiveButton(R.string.copy_diagnostics, (dialog, button) -> {
                        Diagnostics.copy(this, R.string.share_diagnostics, report);
                        Toast.makeText(this, R.string.diagnostics_copied, Toast.LENGTH_SHORT).show();
                    })
                    .setNeutralButton(R.string.send_diagnostics, (dialog, button) -> {
                        Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain")
                            .putExtra(Intent.EXTRA_SUBJECT, "Generals Vanguard Android diagnostics")
                            .putExtra(Intent.EXTRA_TEXT, report);
                        startActivity(Intent.createChooser(send, getString(R.string.share_diagnostics)));
                    })
                    .setNegativeButton(R.string.action_cancel, null)
                    .show();
            });
        }, "diagnostics").start();
    }

    private void showZoom() {
        zoomLabel.setText(getString(R.string.zoom_step, zoom.getProgress() + 2));
    }

    private void save() {
        Map<String, String> changes = new LinkedHashMap<>();
        String lod = DETAIL_VALUES[detail.getSelectedItemPosition()];
        if (lod != null) {
            changes.put("StaticGameLOD", lod);
        }
        changes.put("ResolutionFontAdjustment", Integer.toString(textScale.getProgress()));
        changes.put("GXUiScale", Integer.toString(100 + interfaceScale.getProgress() * 10));
        changes.put("UseAlternateMouse", alternateMouse.isChecked() ? "yes" : "no");
        changes.put("UseDoubleClickAttackMove", attackMove.isChecked() ? "yes" : "no");
        changes.put("GXAndroidDxvkHud", dxvkHud.isChecked() ? "yes" : "no");
        changes.put("GXAndroidDetailedLogging", detailedLogging.isChecked() ? "yes" : "no");
        changes.put("GXLookGovernor", governor.isChecked() ? "yes" : "no");
        changes.put("GXGround", ground.isChecked() ? "yes" : "no");
        changes.put("GXFxLight", fxLight.isChecked() ? "yes" : "no");
        changes.put("GXFogInterpolation", fog.isChecked() ? "yes" : "no");
        changes.put("GXTouchOneFingerPan", onePan.isChecked() ? "yes" : "no");
        changes.put("ShowMoneyPerMinute", money.isChecked() ? "yes" : "no");
        // DebugFloatButton.cpp reads exactly "yes".
        changes.put("DebugMenu", debugMenu.isChecked() ? "yes" : "no");
        changes.put("GXWheelZoomPercent", Integer.toString(zoom.getProgress() + 2));
        Path file = GameSettings.optionsFile(this);
        try {
            // The running game writes Options.ini too; end it first so it cannot undo this.
            GameSettings.stopGame(this);
            GameSettings.write(file, changes);
            GameSettings.setFpsLimit(this, FPS_VALUES[fps.getSelectedItemPosition()]);
            GameSettings.setRenderer(this, renderer.getSelectedItemPosition());
            GameSettings.setRenderScale(this, renderScale.getSelectedItemPosition());
            Toast.makeText(this, R.string.saved, Toast.LENGTH_SHORT).show();
            finish();
        } catch (IOException error) {
            Log.e("Vanguard", "Options.ini could not be written", error);
            Toast.makeText(this, getString(R.string.save_failed, error.getLocalizedMessage()),
                Toast.LENGTH_LONG).show();
        }
    }

}
