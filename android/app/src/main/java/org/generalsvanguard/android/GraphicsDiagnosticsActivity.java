package org.generalsvanguard.android;

import android.app.Activity;
import android.os.Bundle;
import android.widget.LinearLayout;
import android.widget.Spinner;
import android.widget.Switch;

/** Visual overrides for comparing the same scene across game launches. */
public final class GraphicsDiagnosticsActivity extends Activity {
    private static final int[] OVERRIDES = {-1, 1, 0};

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);

        LinearLayout page = Ui.page(this);
        Ui.title(this, page, getString(R.string.graphics_diagnostics), getString(R.string.graphics_diagnostics_note));
        LinearLayout capture = Ui.card(this, page);
        Switch window = Ui.toggle(this, capture, R.string.diagnostic_window, R.string.diagnostic_window_note,
            Diagnostics.windowEnabled(this));
        Ui.enable(Ui.button(this, capture, R.string.copy_game_log, false,
            v -> Diagnostics.copyLastGameLog(this)), Diagnostics.hasSessionLog(this));

        LinearLayout graphics = Ui.card(this, page);
        Spinner renderer = Ui.spinner(this, graphics, R.string.renderer, R.array.renderer_choices);
        renderer.setSelection(GameSettings.renderer(this));
        Ui.text(this, graphics, 13, Ui.MUTED).setText(R.string.diagnostics_water_note);

        int[] values = Diagnostics.graphicsOverrides(this);
        Spinner[] options = new Spinner[values.length];
        for (Diagnostics.GraphicsOption option : Diagnostics.GraphicsOption.values()) {
            int i = option.ordinal();
            Spinner select = Ui.spinner(this, graphics, option.label, R.array.graphics_override_choices);
            select.setSelection(values[i] == 1 ? 1 : values[i] == 0 ? 2 : 0);
            options[i] = select;
        }

        Ui.button(this, page, R.string.save, true, v -> {
            for (int i = 0; i < options.length; i++) {
                values[i] = OVERRIDES[options[i].getSelectedItemPosition()];
            }
            Diagnostics.saveGraphics(this, values, window.isChecked());
            GameSettings.setRenderer(this, renderer.getSelectedItemPosition());
            finish();
        });
        Ui.button(this, page, R.string.diagnostics_reset_overrides, false, v -> {
            for (Spinner option : options) {
                option.setSelection(0);
            }
        });
    }
}
