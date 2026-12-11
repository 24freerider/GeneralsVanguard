package org.generalsvanguard.android;

import android.content.Context;
import com.chaquo.python.PyObject;
import com.chaquo.python.Python;
import com.chaquo.python.android.AndroidPlatform;
import java.io.IOException;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.Path;

/** Runs in :game, on SDL's entry thread before the native engine starts. */
final class OpenWorldRuntime {
    static final boolean BUNDLED = true;
    private static PyObject stop;

    private OpenWorldRuntime() {}

    static void start(Context context) throws IOException {
        Path root = OpenWorld.directory(context);
        Path options = Files.createDirectories(root.resolve("Profile")).resolve("Options.ini");
        Path stockOptions = GameSettings.optionsFile(context);
        if (Files.isRegularFile(stockOptions)) {
            try {
                Files.copy(stockOptions, options);
            } catch (FileAlreadyExistsException previousSession) {
                // Keep the mod profile's settings after the first launch.
            }
        }
        if (!Python.isStarted()) {
            Python.start(new AndroidPlatform(context));
        }
        PyObject bootstrap = Python.getInstance().getModule("vanguard_openworld");
        stop = bootstrap.callAttr("start", root.toString(),
            context.getFilesDir().toPath().resolve("GameData").toString(), BuildConfig.OPEN_WORLD_PROTOCOL);
    }

    static void stop() {
        if (stop != null) {
            stop.call();
            stop = null;
        }
    }
}
