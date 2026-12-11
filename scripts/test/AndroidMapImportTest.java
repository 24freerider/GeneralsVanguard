// SPDX-License-Identifier: GPL-3.0-or-later
package org.generalsvanguard.android;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class AndroidMapImportTest {
    private static void require(boolean passed, String message) {
        if (!passed) throw new AssertionError(message);
    }

    private static byte[] text(String content) {
        return content.getBytes(StandardCharsets.UTF_8);
    }

    private static ByteArrayInputStream zip(String[] names, byte[][] data) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (int i = 0; i < names.length; i++) {
                zip.putNextEntry(new ZipEntry(names[i]));
                zip.write(data[i]);
                zip.closeEntry();
            }
        }
        return new ByteArrayInputStream(bytes.toByteArray());
    }

    private static void reject(Path maps, MapImporter.Source source, String expected) throws IOException {
        try {
            MapImporter.install(maps, source);
        } catch (IOException error) {
            require(error.getMessage().contains(expected), error.getMessage());
            return;
        }
        throw new AssertionError("Expected import to fail with " + expected);
    }

    public static void main(String[] args) throws IOException {
        byte[] realMap = Files.readAllBytes(Path.of(args[0]));
        Path storage = Files.createTempDirectory("vanguard-map-import-");
        try {
            Path maps = storage.resolve("Profile/Maps");
            Path worldMaps = storage.resolve("OpenWorld/Profile/Maps");
            int installed = MapImporter.install(maps, staging -> {
                staging.addZip(zip(new String[] {"Download\\Twin Ridges\\Twin Ridges.MAP", "Download\\Twin Ridges\\Map.ini",
                    "Download\\Twin Ridges\\TWIN RIDGES.TGA", "Download\\Twin Ridges\\AssetUsage.txt", "readme.txt"},
                    new byte[][] {realMap, text("map settings"), text("preview"), text("assets"), text("ignore me")}));
                staging.addZip(zip(new String[] {"River.map", "map.ini"},
                    new byte[][] {new byte[] {'E', 'A', 'R', 0}, text("river settings")}));
            });
            require(installed == 2, "Expected two installed maps");
            require(Arrays.equals(realMap, Files.readAllBytes(maps.resolve("Twin Ridges/Twin Ridges.map"))), "Map bytes changed");
            require(Files.readString(maps.resolve("Twin Ridges/map.ini")).equals("map settings"), "Map INI missing");
            require(Files.readString(maps.resolve("River/map.ini")).equals("river settings"), "Wrong archive's INI");
            require(Files.isRegularFile(maps.resolve("Twin Ridges/Twin Ridges.tga")), "Missing preview");
            require(Files.isRegularFile(maps.resolve("Twin Ridges/AssetUsage.txt")), "Missing asset usage list");
            require(!Files.exists(maps.resolve("readme.txt")), "An unrelated file was installed");
            MapImporter.install(worldMaps, staging -> staging.add("Ridges.map", new ByteArrayInputStream(realMap)));
            require(Files.isRegularFile(worldMaps.resolve("Ridges/Ridges.map")) && !Files.exists(maps.resolve("Ridges")),
                "Open World import went to the wrong profile");
            reject(maps, staging -> staging.add("river.MAP", new ByteArrayInputStream(realMap)), "already exists");
            reject(maps, staging -> staging.addZip(zip(new String[] {"../outside.map"}, new byte[][] {realMap})), "invalid path");
            reject(maps, staging -> {
                staging.add("Ready.map", new ByteArrayInputStream(realMap));
                staging.add("Broken.map", new ByteArrayInputStream(text("not a map")));
            }, "Invalid Zero Hour map file");
            require(!Files.exists(maps.resolve("Ready")), "A failed import installed part of the batch");
            require(!Files.exists(storage.resolve("outside.map")), "An archive escaped its staging directory");
        } finally {
            GameDataImporter.deleteTree(storage);
        }
        System.out.println("Verified custom map layout, separate profiles, sidecars and failed-import cleanup.");
    }
}
