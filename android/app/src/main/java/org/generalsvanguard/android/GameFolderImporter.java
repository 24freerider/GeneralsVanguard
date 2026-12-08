package org.generalsvanguard.android;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

final class GameFolderImporter {
    private static final String[] COLUMNS = {
        Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE
    };

    private static final class Entry {
        final String id;
        final String name;
        final boolean directory;

        Entry(String id, String name, boolean directory) {
            this.id = id;
            this.name = name;
            this.directory = directory;
        }
    }

    private GameFolderImporter() {}

    static void importFolder(ContentResolver resolver, Uri tree, Path privateStorage) throws IOException {
        String message = "Select the folder that directly contains INIZH.big.";
        List<Entry> entries = listEntries(resolver, tree, DocumentsContract.getTreeDocumentId(tree));
        if (entries.stream().noneMatch(entry -> !entry.directory
                && GameDataImporter.isGameDataMarker(entry.name))) {
            throw new IOException(message);
        }
        GameDataImporter.importData(privateStorage, message,
            staging -> copyEntries(resolver, tree, entries, staging));
    }

    private static List<Entry> listEntries(ContentResolver resolver, Uri tree, String parentId)
            throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        List<Entry> entries = new ArrayList<>();
        try (Cursor cursor = resolver.query(children, COLUMNS, null, null, null)) {
            if (cursor == null) {
                throw new IOException("Could not read the selected folder.");
            }
            while (cursor.moveToNext()) {
                String name = cursor.getString(1);
                if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")
                        || name.contains("/") || name.contains("\\")) {
                    throw new IOException("The selected folder contains an invalid filename.");
                }
                entries.add(new Entry(cursor.getString(0), name,
                    Document.MIME_TYPE_DIR.equals(cursor.getString(2))));
            }
        }
        return entries;
    }

    private static void copyEntries(ContentResolver resolver, Uri tree, List<Entry> entries, Path target)
            throws IOException {
        for (Entry entry : entries) {
            Path child = target.resolve(entry.name);
            if (entry.directory) {
                Files.createDirectory(child);
                copyEntries(resolver, tree, listEntries(resolver, tree, entry.id), child);
            } else {
                Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, entry.id);
                try (InputStream source = resolver.openInputStream(document)) {
                    if (source == null) {
                        throw new IOException("Could not read " + entry.name);
                    }
                    Files.copy(source, child);
                }
            }
        }
    }
}
