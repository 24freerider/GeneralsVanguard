package org.generalsvanguard.android;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

/** Signed pack identities are recorded only after the prepared files reach GameData. */
final class VanguardInstalledPacks {
    private static final String RECEIPTS = ".vanguard-installed-packs";
    private static final String PENDING = ".vanguard-update-pending";

    private VanguardInstalledPacks() {}

    static List<VanguardDownloader.Artifact> missing(Path data, VanguardDownloader.Manifest manifest)
            throws IOException {
        if (manifest.ordinal < Math.max(GameDataImporter.manifestOrdinal(data), pendingOrdinal(data))) {
            throw new IOException("The published Vanguard manifest is older than the installed update.");
        }
        if (!GameDataImporter.hasVanguardData(data)) {
            return manifest.data();
        }
        Properties receipts = readReceipts(data);
        List<String> legacy = GameDataImporter.importedZipNames(data);
        List<VanguardDownloader.Artifact> missing = new ArrayList<>();
        for (VanguardDownloader.Artifact artifact : manifest.data()) {
            String recorded = receipts.getProperty(artifact.tier());
            // Older APKs saved only filenames. The publisher names each data tier by its content.
            boolean present = recorded == null ? legacy.contains(artifact.name)
                : artifact.identity().equals(recorded);
            if (!present) {
                missing.add(artifact);
            }
        }
        return missing;
    }

    static boolean pending(Path data) {
        return Files.exists(data.resolve(PENDING));
    }

    private static long pendingOrdinal(Path data) throws IOException {
        try {
            return Long.parseLong(Files.readAllLines(data.resolve(PENDING)).get(0));
        } catch (NoSuchFileException error) {
            return 0;
        } catch (RuntimeException error) {
            throw new IOException("The unfinished Vanguard update could not be read.", error);
        }
    }

    static void begin(Path data, long ordinal) throws IOException {
        Files.createDirectories(data);
        write(data, PENDING, file -> Files.write(file, java.util.Collections.singletonList(Long.toString(ordinal))));
    }

    static void finish(Path data, VanguardDownloader.Manifest manifest) throws IOException {
        Properties receipts = new Properties();
        for (VanguardDownloader.Artifact artifact : manifest.data()) {
            receipts.setProperty(artifact.tier(), artifact.identity());
        }
        write(data, RECEIPTS, file -> {
            try (OutputStream output = Files.newOutputStream(file)) {
                receipts.store(output, null);
            }
        });
        write(data, GameDataImporter.ORDINAL_FILE, file ->
            Files.write(file, java.util.Collections.singletonList(Long.toString(manifest.ordinal))));
        Files.deleteIfExists(data.resolve(PENDING));
    }

    private static Properties readReceipts(Path data) throws IOException {
        Properties receipts = new Properties();
        try (InputStream input = Files.newInputStream(data.resolve(RECEIPTS))) {
            receipts.load(input);
        } catch (NoSuchFileException ignored) {
            // An install made by an older APK uses the original ZIP log.
        }
        return receipts;
    }

    private interface FileWrite {
        void run(Path file) throws IOException;
    }

    private static void write(Path data, String name, FileWrite writer) throws IOException {
        Path temporary = Files.createTempFile(data, ".vanguard-state-", ".tmp");
        try {
            writer.run(temporary);
            Files.move(temporary, data.resolve(name), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } finally {
            Files.deleteIfExists(temporary);
        }
    }
}
