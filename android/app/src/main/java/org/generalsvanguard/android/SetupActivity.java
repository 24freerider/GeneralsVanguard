package org.generalsvanguard.android;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.UriPermission;
import android.net.Uri;
import android.os.Bundle;
import android.os.Process;
import android.provider.DocumentsContract;
import android.util.Log;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

public final class SetupActivity extends Activity {
    /** The launcher shortcut that opens the data screen instead of the game. */
    static final String ACTION_MANAGE_DATA = "org.generalsvanguard.android.MANAGE_DATA";
    /** The launcher shortcut (and the smoke test) that starts the game without the menu. */
    static final String ACTION_PLAY = "org.generalsvanguard.android.PLAY";

    private static final int PICK_GAME_DATA = 1;
    private static final int PICK_GAME_FOLDER = 2;
    private static final int PICK_UPDATE = 3;
    private static final int PICK_VANGUARD_PACKS = 4;
    private static final int PICK_PACKS_TO_LOAD = 5;
    private static final int PICK_PACKS_TO_DOWNLOAD = 6;
    private static final int READ_FOLDER = Intent.FLAG_GRANT_READ_URI_PERMISSION;
    private static final int WRITE_FOLDER = Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
    private static final String PACK_FOLDER = "vanguard-pack-folder";

    private Thread importer;
    private TextView status;
    private Button select;
    private Button selectFolder;
    private Button update;
    private Button play;
    private Button download;
    private Button packFolder;
    private Button loadPacks;
    private TextView packFolderLocation;
    private TextView packStatus;
    private Button playOffline;
    private Button copyGameLog;
    private TextView step1;
    private TextView step2;
    private TextView step2Note;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state == null) {
            new Thread(this::clearLegacyDownloadCache, "vanguard-legacy-download-cache").start();
        }

        Intent intent = getIntent();
        List<Uri> shared = sharedZips(intent);
        boolean manage = ACTION_MANAGE_DATA.equals(intent.getAction()) || !shared.isEmpty();
        boolean ready = !manage && hasGameData() && hasVanguardData();
        LinearLayout page = Ui.page(this);
        Ui.title(this, page, getString(R.string.app_name), getString(R.string.tagline));

        // The launcher's front: status, Play and Settings.
        LinearLayout home = Ui.card(this, page);
        status = Ui.text(this, home, 15, Ui.TEXT);
        play = Ui.button(this, home, R.string.play, true, v -> openGame());
        playOffline = Ui.button(this, home, R.string.play_offline, false, v -> openGame());
        OpenWorld.addToggle(this, home);
        Ui.button(this, home, R.string.browse_data, false,
            v -> startActivity(new Intent(this, BrowseDataActivity.class)));
        Ui.button(this, home, R.string.settings, false,
            v -> startActivity(new Intent(this, SettingsActivity.class)));

        Ui.button(this, home, R.string.graphics_diagnostics, false,
            v -> startActivity(new Intent(this, GraphicsDiagnosticsActivity.class)));
        copyGameLog = Ui.button(this, home, R.string.copy_game_log, false, v -> Diagnostics.copyLastGameLog(this));

        // Step 1: the player's own Zero Hour files.
        LinearLayout one = Ui.card(this, page);
        step1 = Ui.heading(this, one);
        Ui.text(this, one, 13, Ui.MUTED).setText(R.string.step1_note);
        selectFolder = Ui.button(this, one, R.string.import_folder, false, v -> startActivityForResult(
            new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_GAME_FOLDER));
        select = Ui.button(this, one, R.string.import_data, false, v -> startActivityForResult(
            new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/zip"), PICK_GAME_DATA));

        // Step 2: the Vanguard data ZIPs of the release desktop players run.
        LinearLayout two = Ui.card(this, page);
        step2 = Ui.heading(this, two);
        step2Note = Ui.text(this, two, 13, Ui.MUTED);
        packFolderLocation = Ui.text(this, two, 13, Ui.MUTED);
        packStatus = Ui.text(this, two, 14, Ui.TEXT);
        packStatus.setVisibility(View.GONE);
        packFolder = Ui.button(this, two, R.string.pack_folder, false, v -> choosePackFolder(PICK_VANGUARD_PACKS));
        download = Ui.button(this, two, R.string.download_data, false, v -> runPackAction(false));
        loadPacks = Ui.button(this, two, R.string.pack_install, false, v -> runPackAction(true));
        update = Ui.button(this, two, R.string.update_data, false, v -> choosePackZips(packFolderUri()));

        showStatus(null);
        if (ready && !VanguardInstalledPacks.pending(dataDir()) && state == null && (gameRunning() || ACTION_PLAY.equals(intent.getAction()))) {
            openGame();
        } else if (!shared.isEmpty()) {
            startImport(PICK_UPDATE, shared);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        copyGameLog.setVisibility(Diagnostics.hasSessionLog(this) ? View.VISIBLE : View.GONE);
    }

    private void clearLegacyDownloadCache() {
        try (java.nio.file.DirectoryStream<Path> old = Files.newDirectoryStream(
                getCacheDir().toPath(), "vanguard-download-*")) {
            for (Path embeddedDownload : old) {
                GameDataImporter.deleteTree(embeddedDownload);
            }
        } catch (IOException error) {
            Log.w("Vanguard", "Could not clear the old temporary downloads", error);
        }
    }

    private Path dataDir() {
        return getFilesDir().toPath().resolve("GameData");
    }

    private String packFolderUri() {
        return getPreferences(MODE_PRIVATE).getString(PACK_FOLDER, null);
    }

    private void choosePackFolder(int request) {
        int access = READ_FOLDER | (request == PICK_PACKS_TO_LOAD ? 0 : WRITE_FOLDER);
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
            .addFlags(access | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION), request);
    }

    private void choosePackZips(String folder) {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE)
            .setType("application/zip")
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        if (folder != null) {
            Uri tree = Uri.parse(folder);
            picker.putExtra(DocumentsContract.EXTRA_INITIAL_URI,
                DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree)));
        }
        startActivityForResult(picker, PICK_UPDATE);
    }

    private int folderAccess(Uri folder) {
        for (UriPermission permission : getContentResolver().getPersistedUriPermissions()) {
            if (permission.getUri().equals(folder)) {
                return (permission.isReadPermission() ? READ_FOLDER : 0)
                    | (permission.isWritePermission() ? WRITE_FOLDER : 0);
            }
        }
        return 0;
    }

    private void runPackAction(boolean install) {
        if (importer != null) {
            return;
        }
        String folder = packFolderUri();
        int requiredAccess = install ? READ_FOLDER : READ_FOLDER | WRITE_FOLDER;
        if (folder == null || (folderAccess(Uri.parse(folder)) & requiredAccess) != requiredAccess) {
            choosePackFolder(install ? PICK_PACKS_TO_LOAD : PICK_PACKS_TO_DOWNLOAD);
            return;
        }
        importer = new Thread(() -> {
            String message;
            try {
                VanguardPackStorage archive = new VanguardPackStorage(getContentResolver(), Uri.parse(folder));
                if (install) {
                    VanguardDownloader.Manifest manifest = archive.readManifest();
                    message = manifest == null ? null : installPacks(archive, manifest);
                } else {
                    VanguardDownloader.Manifest manifest = VanguardDownloader.fetchManifest(15000);
                    if (manifest.data().isEmpty()) {
                        throw new IOException("The signed Vanguard manifest contains no data packs.");
                    }
                    for (VanguardDownloader.Artifact item : manifest.data()) {
                        runOnUiThread(() -> showPackStatus(getString(R.string.pack_verifying, item.name)));
                        archive.download(manifest, item, (name, done, total) ->
                            runOnUiThread(() -> showPackStatus(getString(R.string.downloading,
                                name, done / (1024 * 1024), total / (1024 * 1024)))));
                    }
                    archive.saveManifest(manifest);
                    message = getString(R.string.download_done, archive.name);
                }
            } catch (IOException | RuntimeException error) {
                Log.e("Vanguard", "Vanguard pack action failed", error);
                message = getString(install ? R.string.import_failed : R.string.download_failed,
                    error.getLocalizedMessage());
            }
            String result = message;
            runOnUiThread(() -> {
                importer = null;
                if (!isDestroyed()) {
                    showStatus(null);
                    if (result == null) {
                        showPackStatus(getString(R.string.pack_choose_zip));
                        choosePackZips(folder);
                    } else {
                        showPackStatus(result);
                    }
                }
            });
        }, install ? "vanguard-pack-install" : "vanguard-pack-download");
        String starting = getString(install ? R.string.importing : R.string.downloading_start);
        showStatus(null, starting);
        showPackStatus(starting);
        importer.start();
    }

    private String installPacks(VanguardPackStorage archive, VanguardDownloader.Manifest manifest)
            throws IOException {
        if (manifest.data().isEmpty()) {
            throw new IOException("The signed Vanguard manifest contains no data packs.");
        }
        List<VanguardDownloader.Artifact> missing = VanguardInstalledPacks.missing(dataDir(), manifest);
        if (missing.isEmpty() && !VanguardInstalledPacks.pending(dataDir())) {
            return getString(hasGameData() ? R.string.download_current : R.string.packs_need_base);
        }
        for (VanguardDownloader.Artifact item : missing) {
            try (InputStream input = archive.openPack(item)) {
                runOnUiThread(() -> showPackStatus(getString(R.string.pack_verifying, item.name)));
                new VanguardDownloader.VerifiedInput(input, item, (name, done, total) -> {}).verify();
            }
        }
        stopGame();
        VanguardInstalledPacks.begin(dataDir(), manifest.ordinal);
        for (VanguardDownloader.Artifact item : missing) {
            runOnUiThread(() -> showPackStatus(getString(R.string.pack_installing, item.name)));
            try (InputStream input = archive.openPack(item)) {
                GameDataImporter.updateFromVerifiedZip(new VanguardDownloader.VerifiedInput(
                    input, item, (name, done, total) -> {}), getFilesDir().toPath());
            }
            GameDataImporter.recordZip(getFilesDir().toPath(), item.name);
        }
        VanguardInstalledPacks.finish(dataDir(), manifest);
        return getString(hasGameData() ? R.string.download_installed : R.string.packs_need_base);
    }

    private boolean gameRunning() {
        ActivityManager manager = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
        List<ActivityManager.RunningAppProcessInfo> processes = manager.getRunningAppProcesses();
        if (processes != null) {
            for (ActivityManager.RunningAppProcessInfo info : processes) {
                if (info.processName.endsWith(":game") && info.uid == Process.myUid()) {
                    return true;
                }
            }
        }
        return false;
    }

    private boolean hasGameData() {
        return GameDataImporter.hasGameData(dataDir());
    }

    /** Vanguard data is in place once its patch folder holds an archive. */
    private boolean hasVanguardData() {
        return GameDataImporter.hasVanguardData(dataDir());
    }

    /** ZIPs handed to the app with "Open with" or "Share". */
    @SuppressWarnings("deprecation") // The typed overloads need API 33; minSdk is 28.
    private static List<Uri> sharedZips(Intent intent) {
        List<Uri> uris = new ArrayList<>();
        if (Intent.ACTION_VIEW.equals(intent.getAction()) && intent.getData() != null) {
            uris.add(intent.getData());
        } else if (Intent.ACTION_SEND.equals(intent.getAction())) {
            Uri uri = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (uri != null) {
                uris.add(uri);
            }
        } else if (Intent.ACTION_SEND_MULTIPLE.equals(intent.getAction())) {
            List<Uri> list = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (list != null) {
                uris.addAll(list);
            }
        }
        return uris;
    }

    private void openGame() {
        boolean diagnosticsEnabled = Diagnostics.windowEnabled(this);
        boolean openWorld = OpenWorld.enabled(this);
        int renderer = GameSettings.renderer(this);
        int[] overrides = Diagnostics.graphicsOverrides(this);
        if (!gameRunning()) {
            Diagnostics.startSession(this, diagnosticsEnabled, renderer, overrides, openWorld);
        }
        Intent game = new Intent(this, GameActivity.class)
            .putExtra(Diagnostics.EXTRA_WINDOW, diagnosticsEnabled)
            .putExtra(GameActivity.EXTRA_RENDERER, renderer)
            .putExtra(OpenWorld.EXTRA_ENABLED, openWorld)
            .putExtra(Diagnostics.EXTRA_GRAPHICS, overrides)
            .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        // Keep this activity below the isolated game process. The game exits
        // that process after flushing its log, returning to this same screen.
        startActivity(game);
    }

    /** The game runs in its own process and holds its files open; end it before changing them. */
    private void stopGame() {
        GameSettings.stopGame(this);
    }

    private void showPackStatus(String message) {
        packStatus.setText(message);
        packStatus.setVisibility(View.VISIBLE);
    }

    private void showStatus(String message) {
        showStatus(message, null);
    }

    private void showStatus(String message, String busyText) {
        boolean busy = importer != null;
        boolean ready = hasGameData();
        boolean vanguard = hasVanguardData();
        boolean pending = VanguardInstalledPacks.pending(dataDir());
        String folder = packFolderUri();
        boolean selectedFolder = folder != null;
        packFolderLocation.setText(selectedFolder ? getString(R.string.pack_folder_location,
            VanguardPackStorage.folderName(getContentResolver(), Uri.parse(folder))) : getString(R.string.pack_folder_missing));
        step1.setText(getString(ready ? R.string.step1_done : R.string.step1));
        step2.setText(getString(vanguard && !pending ? R.string.step2_done : R.string.step2));
        step2Note.setText(pending ? getString(R.string.pack_update_pending) :
            vanguard ? getString(R.string.step2_installed, GameDataImporter.importedZips(dataDir())) :
            getString(R.string.step2_note));
        Ui.enable(select, !busy && !ready);
        Ui.enable(selectFolder, !busy && !ready);
        Ui.enable(update, !busy);
        Ui.enable(download, !busy);
        Ui.enable(loadPacks, !busy);
        Ui.enable(packFolder, !busy);
        Ui.enable(play, !busy && ready && vanguard && !pending);
        playOffline.setVisibility(ready && !vanguard ? android.view.View.VISIBLE : android.view.View.GONE);
        Ui.enable(playOffline, !busy && !pending);
        status.setText(busy ? (busyText != null ? busyText : getString(R.string.importing)) : message != null ? message :
            getString(pending ? R.string.pack_update_pending : !ready ? R.string.select_data :
                vanguard ? R.string.ready : R.string.manage_data));
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent result) {
        super.onActivityResult(requestCode, resultCode, result);
        if (requestCode == PICK_VANGUARD_PACKS || requestCode == PICK_PACKS_TO_LOAD
                || requestCode == PICK_PACKS_TO_DOWNLOAD) {
            if (importer == null && resultCode == RESULT_OK && result != null && result.getData() != null) {
                handlePackFolder(requestCode, result);
            }
            return;
        }
        if (resultCode != RESULT_OK || result == null || importer != null) {
            return;
        }
        List<Uri> uris = new ArrayList<>();
        ClipData clip = result.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); ++i) {
                uris.add(clip.getItemAt(i).getUri());
            }
        } else if (result.getData() != null) {
            uris.add(result.getData());
        }
        if (!uris.isEmpty()) {
            startImport(requestCode, uris);
        }
    }

    private void handlePackFolder(int request, Intent result) {
        Uri folder = result.getData();
        int grant = result.getFlags() & (READ_FOLDER | WRITE_FOLDER);
        int required = request == PICK_PACKS_TO_LOAD ? READ_FOLDER : READ_FOLDER | WRITE_FOLDER;
        if ((grant & required) != required) {
            showPackStatus(getString(R.string.pack_folder_failed));
            return;
        }

        try {
            getContentResolver().takePersistableUriPermission(folder, grant);
        } catch (SecurityException error) {
            showPackStatus(getString(R.string.pack_folder_failed));
            return;
        }

        String previous = packFolderUri();
        getPreferences(MODE_PRIVATE).edit().putString(PACK_FOLDER, folder.toString()).apply();
        if (previous != null && !previous.equals(folder.toString())) {
            Uri old = Uri.parse(previous);
            int oldAccess = folderAccess(old);
            if (oldAccess != 0) {
                try {
                    getContentResolver().releasePersistableUriPermission(old, oldAccess);
                } catch (SecurityException ignored) {
                    // The provider may already have revoked access.
                }
            }
        }

        showStatus(null);
        if (request == PICK_VANGUARD_PACKS) {
            showPackStatus(getString(R.string.pack_folder_selected));
        } else {
            runPackAction(request == PICK_PACKS_TO_LOAD);
        }
    }

    private void startImport(int requestCode, List<Uri> uris) {
        Path storage = getFilesDir().toPath();
        importer = new Thread(() -> {
            String failure = null;
            try {
                if (requestCode == PICK_GAME_FOLDER) {
                    GameFolderImporter.importFolder(getContentResolver(), uris.get(0), storage);
                } else if (requestCode == PICK_GAME_DATA) {
                    try (InputStream source = open(uris.get(0))) {
                        GameDataImporter.importZip(source, storage);
                    }
                } else {
                    stopGame();
                    for (Uri uri : uris) {
                        try (InputStream source = open(uri)) {
                            GameDataImporter.updateFromZip(source, storage);
                        }
                        GameDataImporter.recordZip(storage, displayName(uri));
                    }
                }
            } catch (IOException | SecurityException error) {
                Log.e("Vanguard", "Game data import failed", error);
                failure = getString(R.string.import_failed, error.getLocalizedMessage());
            }
            String message = failure;
            boolean updated = requestCode == PICK_UPDATE;
            runOnUiThread(() -> {
                importer = null;
                if (isDestroyed()) {
                    return;
                }
                if (updated) {
                    showStatus(null);
                    showPackStatus(message != null ? message : !hasGameData() ?
                        getString(R.string.packs_need_base) : getString(R.string.update_done, uris.size()));
                } else {
                    showStatus(message);
                    if (message == null) {
                        packStatus.setVisibility(View.GONE);
                    }
                }
            });
        }, "game-data-import");
        showStatus(null);
        if (requestCode == PICK_UPDATE) {
            showPackStatus(getString(R.string.importing));
        }
        importer.start();
    }

    private String displayName(Uri uri) {
        try (android.database.Cursor cursor = getContentResolver().query(uri,
                new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                return cursor.getString(0);
            }
        } catch (RuntimeException error) {
            Log.w("Vanguard", "No display name for " + uri, error);
        }
        return uri.getLastPathSegment();
    }

    private InputStream open(Uri uri) throws IOException {
        InputStream source = getContentResolver().openInputStream(uri);
        if (source == null) {
            throw new IOException("The selected document could not be opened.");
        }
        return source;
    }
}
