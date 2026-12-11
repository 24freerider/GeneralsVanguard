package org.generalsvanguard.android;

import android.content.Context;
import android.content.SharedPreferences;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The settings the desktop launcher offers, kept where the game reads them: Profile/Options.ini
 * ("Key = Value" lines, UserPreferences) for the game's own keys, and the command line for the
 * frame-rate cap (-fps N / -noFPSLimit), as the launcher passes it.
 */
final class GameSettings {
    private static final String PREFS = "launcher";
    private static final String FPS = "fps";
    private static final String RENDERER = "renderer";
    static final String[] RENDERERS = {"gles", "gles_angle", "vulkan"};
    static final int VULKAN = 2;
    static final int[] RENDER_SCALES = {100, 77, 67, 59, 50};

    /** No cap chosen: the game's own default. */
    static final int FPS_DEFAULT = 0;
    /** -noFPSLimit. */
    static final int FPS_UNLIMITED = -1;

    private GameSettings() {
    }

    static Path optionsFile(Context context) {
        return context.getFilesDir().toPath().resolve("Profile").resolve("Options.ini");
    }

    private static SharedPreferences prefs(Context context) {
        // The game runs in its own process; MODE_MULTI_PROCESS is gone, so read the file fresh there.
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static int fpsLimit(Context context) {
        return prefs(context).getInt(FPS, FPS_DEFAULT);
    }

    static void setFpsLimit(Context context, int fps) {
        prefs(context).edit().putInt(FPS, fps).commit();
    }

    static int renderer(Context context) {
        SharedPreferences settings = prefs(context);
        String renderer = settings.getString(RENDERER, null);
        for (int i = 0; i < RENDERERS.length; i++) {
            if (RENDERERS[i].equals(renderer)) {
                return i;
            }
        }
        return settings.getBoolean("renderer_vulkan", false) ? VULKAN : 0;
    }

    static void setRenderer(Context context, int renderer) {
        prefs(context).edit().putString(RENDERER, RENDERERS[renderer]).apply();
    }

    static int renderScale(Context context) {
        return Math.max(0, Math.min(RENDER_SCALES.length - 1, prefs(context).getInt("render_scale", 0)));
    }

    static void setRenderScale(Context context, int scale) {
        prefs(context).edit().putInt("render_scale", scale).apply();
    }

    static Path dxvkConfig(Context context) {
        return optionsFile(context).resolveSibling("dxvk.conf");
    }

    /** The game's command line for the chosen cap. */
    static String[] arguments(Context context) {
        int fps = fpsLimit(context);
        if (fps == FPS_UNLIMITED) {
            return new String[] {"-noFPSLimit"};
        }
        if (fps > 0) {
            return new String[] {"-fps", Integer.toString(fps)};
        }
        return new String[0];
    }

    /** Options.ini as the game reads it: later lines win, keys are kept as written. */
    static Map<String, String> read(Path file) throws IOException {
        Map<String, String> values = new LinkedHashMap<>();
        if (!Files.exists(file)) {
            return values;
        }
        for (String line : Files.readAllLines(file, StandardCharsets.ISO_8859_1)) {
            if (line.startsWith("ï»¿")) {
                line = line.substring(3); // UTF-8 BOM read as Latin-1
            }
            int eq = line.indexOf('=');
            if (eq <= 0) {
                continue;
            }
            String key = line.substring(0, eq).trim();
            String value = line.substring(eq + 1).trim();
            if (!key.isEmpty() && !value.isEmpty()) {
                values.put(key, value);
            }
        }
        return values;
    }

    /**
     * Sets the given keys and keeps every other line. A null value removes the key, so the game
     * falls back to its own default.
     */
    static void write(Path file, Map<String, String> changes) throws IOException {
        List<String> out = new ArrayList<>();
        Map<String, String> pending = new LinkedHashMap<>(changes);
        if (Files.exists(file)) {
            for (String line : Files.readAllLines(file, StandardCharsets.ISO_8859_1)) {
                int eq = line.indexOf('=');
                String key = eq > 0 ? line.substring(0, eq).trim().replace("ï»¿", "") : null;
                if (key != null && changes.containsKey(key)) {
                    String value = pending.remove(key);
                    if (value != null) {
                        out.add(key + " = " + value);
                    }
                    // A repeated key, or one being removed, is dropped.
                } else {
                    out.add(line);
                }
            }
        }
        for (Map.Entry<String, String> e : pending.entrySet()) {
            if (e.getValue() != null) {
                out.add(e.getKey() + " = " + e.getValue());
            }
        }
        Files.createDirectories(file.getParent());
        Path temp = file.resolveSibling(file.getFileName() + ".tmp");
        StringBuilder text = new StringBuilder();
        for (String line : out) {
            text.append(line).append('\n');
        }
        Files.write(temp, text.toString().getBytes(StandardCharsets.ISO_8859_1));
        Files.move(temp, file, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    /** UserPreferences::getBool: 1, t, true, y, yes, ok are on. */
    static boolean bool(Map<String, String> values, String key, boolean fallback) {
        String v = values.get(key);
        if (v == null) {
            return fallback;
        }
        v = v.toLowerCase(java.util.Locale.ROOT);
        return v.equals("1") || v.equals("t") || v.equals("true") || v.equals("y") || v.equals("yes") || v.equals("ok");
    }

    /** The game runs in its own process and reads its settings at start: end it so they apply. */
    static boolean stopGame(Context context) {
        android.app.ActivityManager manager =
            (android.app.ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        List<android.app.ActivityManager.RunningAppProcessInfo> processes = manager.getRunningAppProcesses();
        boolean stopped = false;
        if (processes != null) {
            for (android.app.ActivityManager.RunningAppProcessInfo info : processes) {
                if (info.processName.endsWith(":game") && info.uid == android.os.Process.myUid()) {
                    android.os.Process.killProcess(info.pid);
                    stopped = true;
                }
            }
        }
        return stopped;
    }

    static int integer(Map<String, String> values, String key, int fallback) {
        try {
            String v = values.get(key);
            return v == null ? fallback : Integer.parseInt(v.trim());
        } catch (NumberFormatException e) {
            return fallback;
        }
    }
}
