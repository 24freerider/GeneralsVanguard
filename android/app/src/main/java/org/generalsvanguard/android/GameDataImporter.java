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

    static boolean hasGameData(Path root) {
        try (Stream<Path> files = Files.list(root)) {
            return files.anyMatch(file -> file.getFileName().toString().equalsIgnoreCase("INIZH.big")
                && Files.isRegularFile(file));
        } catch (IOException error) {
            return false;
        }
    }

    static synchronized void importZip(InputStream source, Path privateStorage) throws IOException {
        Path data = privateStorage.resolve("GameData");
        if (hasGameData(data)) {
            return;
        }
        Path staging = Files.createTempDirectory(privateStorage, ".import-");
        try {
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
            if (!hasGameData(staging)) {
                throw new IOException("Place INIZH.big at the root of the ZIP.");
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
