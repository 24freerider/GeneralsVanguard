package org.generalsvanguard.android;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.widget.LinearLayout;
import java.nio.file.Path;

/** The optional Open World mode shares the imported archives with Zero Hour. */
final class OpenWorld {
    static final String EXTRA_ENABLED = "open_world";
    static final String LIBRARY = "openworld";
    private static final String ENABLED = "enabled";

    private OpenWorld() {}

    private static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences("open_world", Context.MODE_PRIVATE);
    }

    static boolean enabled(Context context) {
        return OpenWorldRuntime.BUNDLED && preferences(context).getBoolean(ENABLED, false);
    }

    static Path directory(Context context) {
        return context.getFilesDir().toPath().resolve("OpenWorld");
    }

    static void addToggle(Activity launcher, LinearLayout card) {
        if (OpenWorldRuntime.BUNDLED) {
            Ui.toggle(launcher, card, R.string.open_world, R.string.open_world_note, enabled(launcher))
                .setOnCheckedChangeListener((view, enabled) ->
                    preferences(launcher).edit().putBoolean(ENABLED, enabled).apply());
        }
    }
}
