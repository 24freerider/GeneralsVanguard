package org.generalsvanguard.android;

import java.io.BufferedInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Comparator;
import java.util.Iterator;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class GameDataImporter {
    private GameDataImporter() {}

    static boolean isGameDataMarker(String name) {
        return "INIZH.big".equalsIgnoreCase(name);
    }

    static boolean hasGameData(Path root) {
        try (Stream<Path> files = Files.list(root)) {
            return files.anyMatch(file -> isGameDataMarker(file.getFileName().toString())
                && Files.isRegularFile(file));
        } catch (IOException error) {
            return false;
        }
    }

    static void importZip(InputStream source, Path privateStorage) throws IOException {
        importData(privateStorage, "Place INIZH.big at the root of the ZIP.", staging -> {
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(source))) {
                ZipEntry entry;
                while ((entry = zip.getNextEntry()) != null) {
                    Path target = staging.resolve(entry.getName().replace('\\', '/')).normalize();
                    if (!target.startsWith(staging) || target.equals(staging)) {
                        throw new IOException("The ZIP contains an invalid path.");
                    }
                    if (entry.isDirectory()) {
                        Files.createDirectories(target);
                    } else {
                        Files.createDirectories(target.getParent());
                        Files.copy(zip, target);
                    }
                }
            }
        });
    }

    interface DataCopy {
        void copyTo(Path staging) throws IOException;
    }

    static synchronized void importData(Path privateStorage, String missingMarker, DataCopy dataCopy)
            throws IOException {
        Path data = privateStorage.resolve("GameData");
        if (hasGameData(data)) {
            return;
        }
        Path staging = Files.createTempDirectory(privateStorage, ".import-");
        try {
            dataCopy.copyTo(staging);
            if (!hasGameData(staging)) {
                throw new IOException(missingMarker);
            }
            Files.move(staging, data, StandardCopyOption.ATOMIC_MOVE);
        } finally {
            if (Files.exists(staging)) {
                try (Stream<Path> files = Files.walk(staging)) {
                    Iterator<Path> entries = files.sorted(Comparator.reverseOrder()).iterator();
                    while (entries.hasNext()) {
                        Files.delete(entries.next());
                    }
                }
            }
        }
    }
}
