package org.generalsvanguard.android;

import java.io.BufferedInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.Iterator;
import java.util.List;
import java.util.Locale;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class GameDataImporter {
    private GameDataImporter() {}

    static boolean isGameDataMarker(String name) {
        return "INIZH.big".equalsIgnoreCase(name);
    }

    static boolean hasGameData(Path root) {
        return findMarker(root) != null;
    }

    private static Path findMarker(Path root) {
        try (Stream<Path> files = Files.list(root)) {
            return files.filter(file -> isGameDataMarker(file.getFileName().toString())
                && Files.isRegularFile(file)).findFirst().orElse(null);
        } catch (IOException error) {
            return null;
        }
    }

    static final String IMPORT_LOG = ".vanguard-zips.txt";

    static Path vanguardDirectory(Path data) {
        try {
            return existingChild(data, "GeneralsXPatch");
        } catch (IOException error) {
            return data.resolve("GeneralsXPatch");
        }
    }

    /** TRUE when GameData holds a GeneralsXPatch folder (any letter case) with a .big archive. */
    static boolean hasVanguardData(Path data) {
        try {
            Path patch = vanguardDirectory(data);
            if (!Files.isDirectory(patch)) {
                return false;
            }
            try (Stream<Path> files = Files.list(patch)) {
                return files.anyMatch(f -> f.getFileName().toString().toLowerCase(Locale.ROOT).endsWith(".big"));
            }
        } catch (IOException error) {
            return false;
        }
    }

    /** The names of the Vanguard ZIPs added so far, for the setup screen. */
    static String importedZips(Path data) {
        try {
            return String.join(", ", Files.readAllLines(data.resolve(IMPORT_LOG)));
        } catch (IOException error) {
            return "";
        }
    }

    static final String ORDINAL_FILE = ".vanguard-manifest-ordinal";

    static List<String> importedZipNames(Path data) {
        try {
            return Files.readAllLines(data.resolve(IMPORT_LOG));
        } catch (IOException error) {
            return new ArrayList<>();
        }
    }

    /** The newest signed manifest the data came from; an older one is a rollback (gxlaunch.c). */
    static long manifestOrdinal(Path data) {
        try {
            return Long.parseLong(new String(Files.readAllBytes(data.resolve(ORDINAL_FILE))).trim());
        } catch (IOException | NumberFormatException error) {
            return 0;
        }
    }

    static synchronized void recordZip(Path privateStorage, String name) throws IOException {
        if (name == null || name.isEmpty()) {
            return;
        }
        Path log = privateStorage.resolve("GameData").resolve(IMPORT_LOG);
        List<String> names = Files.exists(log) ? new ArrayList<>(Files.readAllLines(log)) : new ArrayList<>();
        names.remove(name);
        names.add(name);
        Files.write(log, names);
    }

    static void importZip(InputStream source, Path privateStorage) throws IOException {
        importData(privateStorage, "Place INIZH.big at the root of the ZIP.",
            staging -> unzip(source, staging));
    }

    /**
     * Adds files to GameData, before or after the base game: a Vanguard data ZIP (gxreq_*.zip, gxopt_*.zip,
     * gxmdl_*.zip) or a folder of loose overrides. Files with the same path are replaced,
     * matching directory names case-insensitively as the game does.
     */
    static void updateFromZip(InputStream source, Path privateStorage) throws IOException {
        updateFromZip(source, privateStorage, null);
    }

    static void updateFromVerifiedZip(VanguardDownloader.VerifiedInput source, Path privateStorage)
            throws IOException {
        updateFromZip(source, privateStorage, source);
    }

    private static synchronized void updateFromZip(InputStream source, Path privateStorage,
            VanguardDownloader.VerifiedInput verified) throws IOException {
        Path data = privateStorage.resolve("GameData");
        Path staging = Files.createTempDirectory(privateStorage, ".update-");
        try {
            unzip(source, staging);
            if (verified != null) {
                verified.verify();
            }
            Path root = contentRoot(staging);
            if (isEmpty(root)) {
                throw new IOException("The ZIP is empty.");
            }
            if (!hasGameData(data) && gameDataRoot(staging) != null) {
                throw new IOException("Use Import Zero Hour ZIP for an archive containing INIZH.big.");
            }
            Files.createDirectories(data);
            mergeInto(root, data, true, null);
        } finally {
            deleteTree(staging);
        }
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
            Path root = gameDataRoot(staging);
            if (root == null) {
                throw new IOException(missingMarker);
            }
            if (Files.notExists(data)) {
                Files.move(root, data, StandardCopyOption.ATOMIC_MOVE);
            } else {
                // Loaded Vanguard files are overrides. Keep them when adding the base game,
                // and publish the base-game marker only after the remaining files arrive.
                Path marker = findMarker(root);
                mergeInto(root, data, false, marker);
                Files.move(marker, data.resolve(marker.getFileName()), StandardCopyOption.ATOMIC_MOVE);
            }
        } finally {
            deleteTree(staging);
        }
    }

    private static void unzip(InputStream source, Path staging) throws IOException {
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(source))) {
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                // Windows ZIPs (PowerShell Compress-Archive) separate folders with '\\', so a
                // folder entry ends in '\\' and ZipEntry.isDirectory() does not see it.
                String name = entry.getName().replace('\\', '/');
                Path target = staging.resolve(name).normalize();
                if (!target.startsWith(staging)) {
                    throw new IOException("The ZIP contains an invalid path.");
                }
                if (name.endsWith("/") || target.equals(staging)) {
                    Files.createDirectories(target);
                } else {
                    Files.createDirectories(target.getParent());
                    Files.copy(zip, target, StandardCopyOption.REPLACE_EXISTING);
                }
            }
        }
    }

    /** The staged folder holding INIZH.big: the root, or a single wrapping folder. */
    private static Path gameDataRoot(Path staging) throws IOException {
        Path root = staging;
        for (int depth = 0; depth < 3; ++depth) {
            if (hasGameData(root)) {
                return root;
            }
            Path only = onlyDirectory(root);
            if (only == null) {
                return null;
            }
            root = only;
        }
        return null;
    }

    /** Skips folders that only wrap the content, such as gxreq_1234abcd/ around GeneralsXPatch/. */
    private static Path contentRoot(Path staging) throws IOException {
        Path root = staging;
        for (int depth = 0; depth < 3; ++depth) {
            Path only = onlyDirectory(root);
            if (only == null || isGameFolderName(only.getFileName().toString())) {
                return root;
            }
            root = only;
        }
        return root;
    }

    private static boolean isGameFolderName(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.equals("data") || lower.equals("generalsxpatch") || lower.equals("maps")
            || lower.equals("window") || lower.equals("art") || lower.equals("fonts");
    }

    private static Path onlyDirectory(Path dir) throws IOException {
        Path only = null;
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(dir)) {
            for (Path entry : entries) {
                if (!Files.isDirectory(entry) || only != null) {
                    return null;
                }
                only = entry;
            }
        }
        return only;
    }

    private static boolean isEmpty(Path dir) throws IOException {
        try (Stream<Path> files = Files.walk(dir)) {
            return files.noneMatch(Files::isRegularFile);
        }
    }

    private static void mergeInto(Path source, Path target, boolean replace, Path deferred) throws IOException {
        List<Path> children = new ArrayList<>();
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(source)) {
            for (Path entry : entries) {
                if (!entry.equals(deferred)) {
                    children.add(entry);
                }
            }
        }
        for (Path child : children) {
            Path destination = existingChild(target, child.getFileName().toString());
            if (Files.isDirectory(child)) {
                if (Files.exists(destination) && !Files.isDirectory(destination)) {
                    if (!replace) {
                        continue;
                    }
                    Files.delete(destination);
                }
                Files.createDirectories(destination);
                mergeInto(child, destination, replace, deferred);
            } else if (replace || Files.notExists(destination)) {
                if (Files.isDirectory(destination)) {
                    throw new IOException(destination.getFileName() + " is a folder in the game data.");
                }
                // Same file system: the replacement is atomic, so a crash leaves the old or the new file.
                Files.move(child, destination, StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE);
            }
        }
    }

    /** The entry of dir whose name equals name ignoring case, else dir/name. */
    private static Path existingChild(Path dir, String name) throws IOException {
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(dir)) {
            for (Path entry : entries) {
                if (entry.getFileName().toString().equalsIgnoreCase(name)) {
                    return entry;
                }
            }
        }
        return dir.resolve(name);
    }

    static void deleteTree(Path root) throws IOException {
        if (!Files.exists(root)) {
            return;
        }
        try (Stream<Path> files = Files.walk(root)) {
            Iterator<Path> entries = files.sorted(Comparator.reverseOrder()).iterator();
            while (entries.hasNext()) {
                Files.delete(entries.next());
            }
        }
    }
}
