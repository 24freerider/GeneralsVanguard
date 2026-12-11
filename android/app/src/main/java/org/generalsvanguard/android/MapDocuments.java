package org.generalsvanguard.android;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Path;
import java.util.List;
import java.util.Locale;

/** Adapts the Android picker to the map installer, which also runs in host tests. */
final class MapDocuments {
    private MapDocuments() {}

    static int importFiles(ContentResolver resolver, Path maps, List<Uri> uris) throws IOException {
        return MapImporter.install(maps, staging -> {
            for (Uri uri : uris) {
                String name = displayName(resolver, uri);
                try (InputStream source = open(resolver, uri)) {
                    if (name.toLowerCase(Locale.ROOT).endsWith(".zip")) {
                        staging.addZip(source);
                    } else if (MapImporter.isMap(name)) {
                        staging.add(name, source);
                    } else {
                        throw new IOException("Select a Zero Hour .map file or a ZIP containing maps.");
                    }
                }
            }
        });
    }

    static int importFolder(ContentResolver resolver, Path maps, Uri tree) throws IOException {
        return MapImporter.install(maps, staging -> copyFolder(resolver, tree,
            DocumentsContract.getTreeDocumentId(tree), "", 2, staging));
    }

    private static void copyFolder(ContentResolver resolver, Uri tree, String id, String prefix, int depth,
                                   MapImporter.Staging staging) throws IOException {
        for (GameFolderImporter.Entry child : GameFolderImporter.listEntries(resolver, tree, id)) {
            if (child.directory && depth > 0) {
                copyFolder(resolver, tree, child.id, prefix + child.name + "/", depth - 1, staging);
            } else if (!child.directory && MapImporter.isMapFile(child.name)) {
                Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, child.id);
                try (InputStream stream = open(resolver, document)) {
                    staging.add(prefix + child.name, stream);
                }
            }
        }
    }

    private static String displayName(ContentResolver resolver, Uri uri) throws IOException {
        try (Cursor cursor = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && cursor.getString(0) != null) {
                return cursor.getString(0);
            }
        }
        throw new IOException("The selected document has no filename.");
    }

    private static InputStream open(ContentResolver resolver, Uri uri) throws IOException {
        InputStream input = resolver.openInputStream(uri);
        if (input == null) throw new IOException("The selected file could not be opened.");
        return input;
    }
}
