package org.generalsvanguard.android;

import android.content.Context;
import java.io.IOException;

final class OpenWorldRuntime {
    static final boolean BUNDLED = false;

    private OpenWorldRuntime() {}

    static void start(Context context) throws IOException {
        throw new IOException("Open World is not bundled");
    }

    static void stop() {}
}
