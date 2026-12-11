package org.generalsvanguard.android;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Map;

/** Downloaded archives live in a user-selected folder and are streamed into the installer. */
final class VanguardPackStorage {
    private static final String MANIFEST = "Vanguard-manifest-";
    private final ContentResolver resolver;
    private final Uri directory;
    private final Map<String, Uri> files = new LinkedHashMap<>();
    final String name;

    VanguardPackStorage(ContentResolver resolver, Uri tree) throws IOException {
        this.resolver = resolver;
        String root = DocumentsContract.getTreeDocumentId(tree);
        directory = DocumentsContract.buildDocumentUriUsingTree(tree, root);
        name = folderName(resolver, tree);
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, root);
        String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE};
        try (Cursor rows = resolver.query(children, columns, null, null, null)) {
            if (rows == null) {
                throw new IOException("Cannot list the Vanguard ZIP folder.");
            }
            while (rows.moveToNext()) {
                if (!Document.MIME_TYPE_DIR.equals(rows.getString(2))) {
                    files.put(rows.getString(1), DocumentsContract.buildDocumentUriUsingTree(tree, rows.getString(0)));
                }
            }
        }
    }

    static String folderName(ContentResolver resolver, Uri tree) {
        String id = DocumentsContract.getTreeDocumentId(tree);
        if ("com.android.externalstorage.documents".equals(tree.getAuthority())) {
            return id.startsWith("primary:") ? id.substring("primary:".length()) : id;
        }
        Uri directory = DocumentsContract.buildDocumentUriUsingTree(tree, id);
        try (Cursor row = resolver.query(directory, new String[] {Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            if (row != null && row.moveToFirst() && row.getString(0) != null) {
                return row.getString(0);
            }
        } catch (RuntimeException ignored) {
            // A revoked grant will be reported when accessing the folder.
        }
        return id;
    }

    boolean contains(VanguardDownloader.Artifact artifact) {
        return files.containsKey(cacheName(artifact)) || files.containsKey(artifact.name);
    }

    InputStream openPack(VanguardDownloader.Artifact artifact) throws IOException {
        Uri file = files.get(cacheName(artifact));
        if (file == null) {
            file = files.get(artifact.name);
        }
        if (file == null) {
            throw new IOException("Missing " + artifact.name);
        }
        return open(file);
    }

    void download(VanguardDownloader.Manifest manifest, VanguardDownloader.Artifact artifact,
            VanguardDownloader.Progress progress) throws IOException {
        if (contains(artifact)) {
            try (InputStream input = openPack(artifact)) {
                new VanguardDownloader.VerifiedInput(input, artifact, progress).verify();
                return;
            } catch (IOException ignored) {
                // Preserve copies that the player placed here. Replace only the named app download.
            }
        }
        String downloadName = cacheName(artifact);
        Uri incomplete = files.remove(downloadName);
        if (incomplete != null && !DocumentsContract.deleteDocument(resolver, incomplete)) {
            throw new IOException("Cannot replace " + downloadName);
        }
        write(downloadName, "application/zip", output ->
            VanguardDownloader.download(manifest, artifact, output, progress));
    }

    void saveManifest(VanguardDownloader.Manifest manifest) throws IOException {
        String filename = MANIFEST + manifest.ordinal + ".txt";
        Uri file = files.get(filename);
        if (file != null) {
            try (InputStream input = open(file)) {
                if (manifest.signedDocument.equals(VanguardDownloader.readManifest(input).signedDocument)) {
                    return;
                }
            } catch (IOException ignored) {
                // Replace a partial manifest from an interrupted write.
            }
            if (!DocumentsContract.deleteDocument(resolver, file)) {
                throw new IOException("Cannot replace " + filename);
            }
        }
        write(filename, "text/plain", output ->
            output.write(manifest.signedDocument.getBytes(StandardCharsets.US_ASCII)));
    }

    VanguardDownloader.Manifest readManifest() throws IOException {
        long latest = -1;
        Uri choice = null;
        for (Map.Entry<String, Uri> file : files.entrySet()) {
            String name = file.getKey();
            if (name.startsWith(MANIFEST) && name.endsWith(".txt")) {
                try {
                    long ordinal = Long.parseLong(name.substring(MANIFEST.length(), name.length() - 4));
                    if (ordinal > latest) {
                        latest = ordinal;
                        choice = file.getValue();
                    }
                } catch (NumberFormatException ignored) {
                    // Ignore other documents in the folder.
                }
            }
        }
        if (choice == null) {
            return null;
        }
        try (InputStream input = open(choice)) {
            VanguardDownloader.Manifest manifest = VanguardDownloader.readManifest(input);
            if (manifest.ordinal != latest) {
                throw new IOException("Vanguard manifest version does not match its filename.");
            }
            return manifest;
        }
    }

    private InputStream open(Uri file) throws IOException {
        InputStream input = resolver.openInputStream(file);
        if (input == null) {
            throw new IOException("Cannot read document in " + name);
        }
        return input;
    }

    private void write(String name, String type, DocumentWriter writer) throws IOException {
        Uri file = DocumentsContract.createDocument(resolver, directory, type, name);
        if (file == null) {
            throw new IOException("Cannot create " + name);
        }
        try {
            try (OutputStream output = resolver.openOutputStream(file, "wt")) {
                if (output == null) {
                    throw new IOException("Cannot write " + name);
                }
                writer.write(output);
            }
        } catch (IOException | RuntimeException error) {
            try {
                DocumentsContract.deleteDocument(resolver, file);
            } catch (IOException | RuntimeException cleanup) {
                error.addSuppressed(cleanup);
            }
            throw error;
        }
        files.put(name, file);
    }

    private static String cacheName(VanguardDownloader.Artifact artifact) {
        return "Vanguard-cache-" + artifact.hash + "-" + artifact.name;
    }

    private interface DocumentWriter {
        void write(OutputStream output) throws IOException;
    }
}
