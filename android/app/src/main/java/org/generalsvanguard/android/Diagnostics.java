package org.generalsvanguard.android;

import android.content.Context;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.SharedPreferences;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Build;
import android.widget.Toast;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.stream.Stream;

/** A plain-text report for bug reports: the device, its GPU, the settings and the app's recent log. */
final class Diagnostics {
    private static final int LOG_LIMIT = 120 * 1024;
    static final String EXTRA_WINDOW = "diagnostics_window";
    private static final String PREFS = "diagnostics";
    private static final String SESSION_START = "session_start";

    static final String EXTRA_GRAPHICS = "diagnostics_graphics";
    private static final String SESSION_GRAPHICS = "session_graphics";

    enum GraphicsOption {
        WATER_STYLE(R.string.diagnostics_water_style, "GX_WATER_RA3"),
        SHORE(R.string.diagnostics_soft_shore, "GX_ANDROID_SOFT_SHORES"),
        HEAT(R.string.diagnostics_heat_effects, "GX_ANDROID_HEAT_EFFECTS"),
        WATER_MOTION(R.string.diagnostics_water_motion, "GX_WATER_LIVE"),
        SHADOWS(R.string.diagnostics_shadows, "GX_ANDROID_DRAW_SHADOWS"),
        FOG_FILTER(R.string.diagnostics_fog_filter, "GX_ANDROID_FOG_FILTER"),
        TEXT_FILTER(R.string.diagnostics_text_filter, "GX_ANDROID_TEXT_SMOOTH"),
        FX_LIGHT(R.string.fx_light, "GX_FX_LIGHT"),
        CAMEO_DIMMING(R.string.diagnostics_locked_icons, "GX_ANDROID_DIM_CAMEOS"),
        SOFTWARE_TEXTURES(R.string.diagnostics_software_textures, "GX_ANDROID_SOFTWARE_BC");

        final int label;
        final String key;

        GraphicsOption(int label, String key) {
            this.label = label;
            this.key = key;
        }
    }

    private Diagnostics() {
    }

    static boolean windowEnabled(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(EXTRA_WINDOW, false);
    }

    static void startSession(Context context, boolean enabled, int renderer, int[] values, boolean openWorld) {
        SharedPreferences.Editor edit = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit();
        edit.putLong(SESSION_START, enabled ? System.currentTimeMillis() : 0L);
        edit.putBoolean(OpenWorld.EXTRA_ENABLED, openWorld);
        if (enabled) {
            edit.putString(SESSION_GRAPHICS, graphicsSummary(context, renderer, values));
        } else {
            edit.remove(SESSION_GRAPHICS);
        }
        edit.apply();
    }

    static int[] graphicsOverrides(Context context) {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        GraphicsOption[] options = GraphicsOption.values();
        int[] values = new int[options.length];
        for (GraphicsOption option : options) {
            values[option.ordinal()] = preferences.getInt(option.key, -1);
        }
        return values;
    }

    static void saveGraphics(Context context, int[] values, boolean window) {
        SharedPreferences.Editor edit = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit();
        for (GraphicsOption option : GraphicsOption.values()) {
            int value = values[option.ordinal()];
            if (value < 0) {
                edit.remove(option.key);
            } else {
                edit.putInt(option.key, value);
            }
        }
        edit.putBoolean(EXTRA_WINDOW, window).apply();
    }

    private static String graphicsSummary(Context context, int renderer, int[] values) {
        StringBuilder text = new StringBuilder("Renderer: ");
        text.append(context.getResources().getTextArray(R.array.renderer_choices)[renderer]).append('\n');
        for (GraphicsOption option : GraphicsOption.values()) {
            int value = values[option.ordinal()];
            text.append(option.key).append(" = ").append(value < 0 ? "default" : Integer.toString(value))
                .append('\n');
        }
        return text.toString();
    }

    private static boolean lastSessionOpenWorld(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getBoolean(OpenWorld.EXTRA_ENABLED, false);
    }

    private static Path profile(Context context, boolean openWorld) {
        return openWorld ? OpenWorld.directory(context).resolve("Profile")
                         : GameSettings.optionsFile(context).getParent();
    }

    static boolean hasSessionLog(Context context) {
        long start = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getLong(SESSION_START, 0L);
        if (start == 0L) {
            return false;
        }
        try {
            Path file = profile(context, lastSessionOpenWorld(context)).resolve("generals-stderr.log");
            return Files.getLastModifiedTime(file).toMillis() >= start && Files.size(file) > 0;
        } catch (IOException ignored) {
            return false;
        }
    }

    static String gameLogTail(Context context, int limit, boolean openWorld) throws IOException {
        return readTail(profile(context, openWorld).resolve("generals-stderr.log"), limit);
    }

    static void copyLastGameLog(Context context) {
        try {
            if (hasSessionLog(context)) {
                String graphics = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                    .getString(SESSION_GRAPHICS, "");
                copy(context, R.string.copy_game_log, graphics + "\n" + gameLogTail(context, 96 * 1024, lastSessionOpenWorld(context)));
                Toast.makeText(context, R.string.diagnostics_copied, Toast.LENGTH_SHORT).show();
                return;
            }
        } catch (IOException ignored) {
            // The game can rotate the file between the check and the read.
        }
        Toast.makeText(context, R.string.game_log_unavailable, Toast.LENGTH_SHORT).show();
    }

    static void copy(Context context, int label, String text) {
        context.getSystemService(ClipboardManager.class).setPrimaryClip(
            ClipData.newPlainText(context.getString(label), text));
    }

    static String report(Context context) {
        StringBuilder out = new StringBuilder();
        out.append("Generals Vanguard Android diagnostics\n");
        try {
            out.append("App: ").append(context.getPackageManager()
                .getPackageInfo(context.getPackageName(), 0).versionName).append('\n');
        } catch (Exception ignored) {
            // Not fatal for a report.
        }
        out.append("Device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
            .append(" (").append(Build.DEVICE).append(")\n");
        out.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        out.append("Hardware: ").append(Build.HARDWARE);
        if (Build.VERSION.SDK_INT >= 31) {
            out.append(", SoC ").append(Build.SOC_MANUFACTURER).append(' ').append(Build.SOC_MODEL);
        }
        out.append('\n').append("GPU: ").append(gpu()).append('\n');
        out.append(graphicsSummary(context, GameSettings.renderer(context), graphicsOverrides(context)));
        out.append("Frame-rate setting: ").append(GameSettings.fpsLimit(context)).append('\n');

        out.append("\n--- Options.ini ---\n");
        Path profile = profile(context, lastSessionOpenWorld(context));
        appendFile(out, profile.resolve("Options.ini"), 16 * 1024);
        try (Stream<Path> files = Files.walk(profile, 2)) {
            files.filter(p -> p.getFileName().toString().endsWith(".log")).forEach(p -> {
                out.append("\n--- ").append(profile.relativize(p)).append(" ---\n");
                appendFile(out, p, 48 * 1024);
            });
        } catch (IOException | RuntimeException ignored) {
            // No profile yet.
        }

        out.append("\n--- logcat ---\n");
        out.append(logcat());
        return out.toString();
    }

    /** GL_RENDERER from a throwaway GLES context: the same chip the game's Vulkan driver runs on. */
    static String gpu() {
        EGLDisplay display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        if (display == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(display, null, 0, null, 0)) {
            return "unknown";
        }
        try {
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            int[] attributes = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
            if (!EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0) || count[0] == 0) {
                return "unknown";
            }
            EGLContext gl = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT,
                new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            EGLSurface surface = EGL14.eglCreatePbufferSurface(display, configs[0],
                new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            try {
                if (!EGL14.eglMakeCurrent(display, surface, surface, gl)) {
                    return "unknown";
                }
                return GLES20.glGetString(GLES20.GL_VENDOR) + " " + GLES20.glGetString(GLES20.GL_RENDERER)
                    + " / " + GLES20.glGetString(GLES20.GL_VERSION);
            } finally {
                EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                EGL14.eglDestroySurface(display, surface);
                EGL14.eglDestroyContext(display, gl);
            }
        } finally {
            EGL14.eglTerminate(display);
        }
    }

    private static void appendFile(StringBuilder out, Path file, int limit) {
        try {
            out.append(readTail(file, limit)).append('\n');
        } catch (IOException e) {
            out.append("(not there)\n");
        }
    }

    private static String readTail(Path file, int limit) throws IOException {
        try (RandomAccessFile input = new RandomAccessFile(file.toFile(), "r")) {
            long length = input.length();
            int count = (int) Math.min(length, limit);
            long omitted = length - count;
            byte[] data = new byte[count];
            input.seek(omitted);
            input.readFully(data);
            String tail = new String(data, StandardCharsets.UTF_8);
            // A bounded tail may begin in the middle of a UTF-8 character or line.
            int firstLine = tail.indexOf('\n');
            if (omitted > 0 && firstLine >= 0) {
                tail = tail.substring(firstLine + 1);
            }
            return omitted == 0 ? tail : "[... earlier log lines omitted ...]\n" + tail;
        }
    }

    /** The app's own log, both processes: an app may read the lines of its own uid. */
    private static String logcat() {
        try {
            java.lang.Process p = new ProcessBuilder("logcat", "-d", "-v", "time", "-t", "4000")
                .redirectErrorStream(true).start();
            StringBuilder text = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(),
                    StandardCharsets.UTF_8))) {
                String line;
                while ((line = r.readLine()) != null) {
                    text.append(line).append('\n');
                    if (text.length() > LOG_LIMIT * 2) {
                        text.delete(0, text.length() - LOG_LIMIT);
                    }
                }
            }
            p.waitFor();
            return text.length() > LOG_LIMIT ? text.substring(text.length() - LOG_LIMIT) : text.toString();
        } catch (IOException | InterruptedException e) {
            return "(logcat unavailable: " + e + ")\n";
        }
    }
}
