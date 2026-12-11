package org.generalsvanguard.android;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Writes the layout expected by MapCache: Profile/Maps/Name/Name.map. */
final class MapImporter {
    private static final long MAX_BYTES = 1024L * 1024 * 1024;
    private static final int MAX_FILES = 1024;
    private static final Set<String> SIDECARS = new HashSet<>(Arrays.asList("map.ini", "solo.ini", "map.str", "assetusage.txt"));
    private static final Set<String> ART = new HashSet<>(Arrays.asList(".tga", ".dds", ".bmp"));

    interface Source {
        void copyTo(Staging staging) throws IOException;
    }

    private MapImporter() {}

    static boolean isMap(String name) {
        return name != null && name.length() > 4 && lower(name).endsWith(".map");
    }

    static boolean isMapFile(String name) {
        String key = lower(name);
        int dot = key.lastIndexOf('.');
        return isMap(name) || SIDECARS.contains(key) || (dot >= 0 && ART.contains(key.substring(dot)));
    }

    static synchronized int install(Path maps, Source source) throws IOException {
        Files.createDirectories(maps);
        Path staging = Files.createTempDirectory(maps.getParent(), ".map-import-");
        try {
            Path input = Files.createDirectory(staging.resolve("input"));
            // Prepare each destination outside the scanned Maps directory. A failed import
            // never leaves a half-written .map or sidecar where the engine can see it.
            Path ready = Files.createDirectory(staging.resolve("ready"));
            Staging files = new Staging(input);
            source.copyTo(files);
            if (files.maps.isEmpty()) {
                throw new IOException("No Zero Hour .map files were found.");
            }
            Set<String> names = new HashSet<>();
            try (Stream<Path> existing = Files.list(maps)) {
                existing.forEach(path -> names.add(lower(path.getFileName().toString())));
            }
            Map<Path, Integer> siblings = new HashMap<>();
            for (Path map : files.maps) {
                siblings.merge(map.getParent(), 1, Integer::sum);
            }
            List<Path> prepared = new ArrayList<>();
            for (Path map : files.maps) {
                String filename = map.getFileName().toString();
                String stem = filename.substring(0, filename.length() - 4);
                if (!validComponent(stem) || !names.add(lower(stem))) {
                    throw new IOException("A map named " + stem + " already exists or has an invalid name.");
                }
                checkHeader(map);
                Path target = Files.createDirectory(ready.resolve(stem));
                prepared.add(target);
                Files.move(map, target.resolve(stem + ".map"));
                try (DirectoryStream<Path> children = Files.newDirectoryStream(map.getParent())) {
                    for (Path sidecar : children) {
                        if (!Files.isRegularFile(sidecar, LinkOption.NOFOLLOW_LINKS)) {
                            continue;
                        }
                        String destination = sidecarName(stem, sidecar.getFileName().toString(), siblings.get(map.getParent()) == 1);
                        if (destination != null) {
                            Files.copy(sidecar, target.resolve(destination));
                        }
                    }
                }
            }
            List<Path> installed = new ArrayList<>();
            try {
                for (Path map : prepared) {
                    Path target = maps.resolve(map.getFileName());
                    Files.move(map, target);
                    installed.add(target);
                }
            } catch (IOException error) {
                for (Path map : installed) {
                    try {
                        Files.move(map, ready.resolve(map.getFileName()));
                    } catch (IOException rollback) {
                        error.addSuppressed(rollback);
                    }
                }
                throw error;
            }
            return installed.size();
        } finally {
            GameDataImporter.deleteTree(staging);
        }
    }

    private static String sidecarName(String stem, String name, boolean single) {
        String key = lower(name);
        if (single && SIDECARS.contains(key)) {
            // The engine looks up this particular sidecar with mixed case on Android.
            return key.equals("assetusage.txt") ? "AssetUsage.txt" : key;
        }
        int dot = key.lastIndexOf('.');
        if (dot >= 0 && ART.contains(key.substring(dot))) {
            return key.substring(0, dot).equals(lower(stem)) ? stem + key.substring(dot) : single ? name : null;
        }
        return null;
    }

    private static void checkHeader(Path map) throws IOException {
        try (InputStream input = Files.newInputStream(map)) {
            byte[] magic = new byte[4];
            int read = 0;
            while (read < magic.length) {
                int next = input.read(magic, read, magic.length - read);
                if (next < 0) break;
                read += next;
            }
            if (read != 4 || !(Arrays.equals(magic, new byte[] {'C', 'k', 'M', 'p'})
                    || Arrays.equals(magic, new byte[] {'E', 'A', 'R', 0}))) {
                throw new IOException("Invalid Zero Hour map file: " + map.getFileName());
            }
        }
    }

    private static boolean validComponent(String name) {
        return name != null && !name.trim().isEmpty() && !name.equals(".") && !name.equals("..")
            && name.indexOf('/') < 0 && name.indexOf('\\') < 0 && name.indexOf(':') < 0
            && name.chars().noneMatch(Character::isISOControl);
    }

    private static String lower(String name) {
        return name.toLowerCase(Locale.ROOT);
    }

    static final class Staging {
        private final Path root;
        private final List<Path> maps = new ArrayList<>();
        private final Set<String> written = new HashSet<>();
        private final byte[] buffer = new byte[64 * 1024];
        private long bytes;
        private int archives;

        private Staging(Path root) {
            this.root = root;
        }

        void add(String relative, InputStream input) throws IOException {
            String normalized = relative.replace('\\', '/');
            String[] parts = normalized.split("/", -1);
            for (String part : parts) {
                if (!validComponent(part)) {
                    throw new IOException("The map package contains an invalid path.");
                }
            }
            String name = parts[parts.length - 1];
            if (!isMapFile(name)) return;
            if (written.size() >= MAX_FILES || !written.add(lower(normalized))) {
                throw new IOException("The map package contains too many files or a duplicate path.");
            }
            Path path = root.resolve(normalized);
            Files.createDirectories(path.getParent());
            try (OutputStream output = Files.newOutputStream(path)) {
                int read;
                while ((read = input.read(buffer)) != -1) {
                    bytes += read;
                    if (bytes > MAX_BYTES) throw new IOException("Map import exceeds 1 GiB of extracted data.");
                    output.write(buffer, 0, read);
                }
            }
            if (isMap(name)) maps.add(path);
        }

        void addZip(InputStream input) throws IOException {
            String prefix = "bundle-" + ++archives + "/";
            try (ZipInputStream zip = new ZipInputStream(input)) {
                int entries = 0;
                ZipEntry entry;
                while ((entry = zip.getNextEntry()) != null) {
                    if (++entries > MAX_FILES) throw new IOException("The map archive contains too many entries.");
                    if (!entry.isDirectory() && !entry.getName().endsWith("\\")) {
                        add(prefix + entry.getName(), zip);
                    }
                    // ZIP stream boundaries require each entry to be drained before advancing.
                    // Count skipped data as well as installed data against the extraction budget.
                    int read;
                    while ((read = zip.read(buffer)) != -1) {
                        bytes += read;
                        if (bytes > MAX_BYTES) throw new IOException("Map import exceeds 1 GiB of extracted data.");
                    }
                }
            }
        }
    }
}
