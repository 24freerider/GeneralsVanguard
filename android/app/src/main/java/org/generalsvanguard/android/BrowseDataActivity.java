package org.generalsvanguard.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.text.format.Formatter;
import android.util.Log;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.stream.Collectors;
import java.util.stream.Stream;

/** A read-only view of installed data. Imports and exports go through Android's document picker. */
public final class BrowseDataActivity extends Activity {
    private static final int PICK_MAPS = 1;
    private static final int PICK_MAP_FOLDER = 2;
    private static final int SAVE_FILE = 3;
    private static final int PAGE_SIZE = 60;

    private static final class Location {
        final int label;
        final Path directory;
        final boolean customMaps;

        Location(int label, Path directory, boolean customMaps) {
            this.label = label;
            this.directory = directory;
            this.customMaps = customMaps;
        }
    }

    private final List<Location> locations = new ArrayList<>();
    private Path files;
    private Location location;
    private Path current;
    private Path pendingExport;
    private LinearLayout entries;
    private TextView status;
    private Thread operation;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        files = getFilesDir().toPath();
        Path gameData = files.resolve("GameData");
        locations.add(new Location(R.string.data_game_files, gameData, false));
        locations.add(new Location(R.string.data_vanguard_files, GameDataImporter.vanguardDirectory(gameData), false));
        locations.add(new Location(R.string.data_custom_maps, GameSettings.optionsFile(this).getParent().resolve("Maps"), true));
        if (OpenWorldRuntime.BUNDLED) {
            Path openWorld = OpenWorld.directory(this);
            locations.add(new Location(R.string.data_world_custom_maps, openWorld.resolve("Profile/Maps"), true));
            locations.add(new Location(R.string.data_world_maps, openWorld.resolve("gamedata/Maps"), false));
            locations.add(new Location(R.string.data_world_cache, openWorld.resolve("cache"), false));
        }
        if (state != null) {
            int index = state.getInt("location", -1);
            if (index >= 0 && index < locations.size()) {
                location = locations.get(index);
                current = storedPath(state, "current");
                pendingExport = storedPath(state, "export");
            }
        }
        if (current == null) showLocations();
        else showDirectory(current, null);
    }

    private Path storedPath(Bundle state, String key) {
        String value = state.getString(key);
        if (value == null) return null;
        Path path = Paths.get(value).normalize();
        return path.startsWith(location.directory) ? path : null;
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putInt("location", locations.indexOf(location));
        if (current != null) state.putString("current", current.toString());
        if (pendingExport != null) state.putString("export", pendingExport.toString());
    }

    private void showLocations() {
        location = null;
        current = null;
        LinearLayout page = Ui.page(this);
        Ui.title(this, page, getString(R.string.browse_data), getString(R.string.data_private_note));
        LinearLayout card = Ui.card(this, page);
        for (Location item : locations) {
            Ui.button(this, card, item.label, false, v -> {
                location = item;
                showDirectory(item.directory, null);
            });
        }
    }

    private void showDirectory(Path folder, String message) {
        current = folder;
        LinearLayout page = Ui.page(this);
        Ui.title(this, page, getString(location.label), null);
        LinearLayout controls = Ui.card(this, page);
        TextView path = Ui.text(this, controls, 13, Ui.MUTED);
        path.setText(current.toString());
        path.setTextIsSelectable(true);
        Ui.button(this, controls, R.string.data_copy_path, false, v -> {
            getSystemService(ClipboardManager.class).setPrimaryClip(
                ClipData.newPlainText(getString(R.string.data_copy_path), current.toString()));
            status.setText(R.string.data_path_copied);
        });
        Ui.button(this, controls, R.string.data_up, false, v -> goUp());
        if (location.customMaps && folder.equals(location.directory)) {
            Ui.text(this, controls, 13, Ui.MUTED).setText(R.string.data_map_note);
            Ui.button(this, controls, R.string.data_import_map_files, true, v -> pickMapFiles());
            Ui.button(this, controls, R.string.data_import_map_folder, false, v -> pickMapFolder());
        } else if (location.label == R.string.data_world_cache || location.label == R.string.data_world_maps) {
            Ui.text(this, controls, 13, Ui.MUTED).setText(R.string.data_world_cache_note);
        }
        status = Ui.text(this, controls, 14, Ui.TEXT);
        if (message != null) status.setText(message);
        entries = Ui.card(this, page);
        Ui.text(this, entries, 14, Ui.MUTED).setText(R.string.data_loading);
        new Thread(() -> listDirectory(folder), "browse-data").start();
    }

    private void listDirectory(Path folder) {
        try {
            List<Path> children = new ArrayList<>();
            if (Files.isDirectory(folder, LinkOption.NOFOLLOW_LINKS)) {
                try (Stream<Path> stream = Files.list(folder)) {
                    children = stream.filter(path -> !path.getFileName().toString().startsWith("."))
                        .filter(path -> Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS)
                            || Files.isRegularFile(path, LinkOption.NOFOLLOW_LINKS))
                        .sorted(Comparator.comparing((Path path) -> !Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS))
                            .thenComparing(path -> path.getFileName().toString(), String.CASE_INSENSITIVE_ORDER))
                        .collect(Collectors.toList());
                }
            }
            List<Path> result = children;
            runOnUiThread(() -> {
                if (!isDestroyed() && folder.equals(current)) showEntries(result, 0);
            });
        } catch (IOException | SecurityException error) {
            runOnUiThread(() -> {
                if (!isDestroyed() && folder.equals(current)) {
                    entries.removeAllViews();
                    Ui.text(this, entries, 14, Ui.MUTED).setText(R.string.data_unreadable);
                }
            });
        }
    }

    private void showEntries(List<Path> children, int offset) {
        entries.removeAllViews();
        if (children.isEmpty()) Ui.text(this, entries, 14, Ui.MUTED).setText(R.string.data_empty);
        if (offset > 0) {
            Ui.button(this, entries, R.string.data_previous, false,
                v -> showEntries(children, Math.max(0, offset - PAGE_SIZE)));
        }
        int end = Math.min(children.size(), offset + PAGE_SIZE);
        for (Path child : children.subList(offset, end)) {
            boolean directory = Files.isDirectory(child, LinkOption.NOFOLLOW_LINKS);
            String name = child.getFileName().toString();
            Ui.button(this, entries, directory ? name + "/" : name, false, v -> {
                if (operation != null) return;
                if (directory) showDirectory(child, null);
                else showFile(child);
            });
        }
        if (end < children.size()) {
            Ui.button(this, entries, R.string.data_next, false, v -> showEntries(children, end));
        }
    }

    private void showFile(Path file) {
        try {
            new AlertDialog.Builder(this).setTitle(file.getFileName().toString())
                .setMessage(file + "\n" + Formatter.formatFileSize(this, Files.size(file)))
                .setNegativeButton(R.string.action_cancel, null)
                .setPositiveButton(R.string.data_save_copy, (dialog, which) -> {
                    pendingExport = file;
                    startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream")
                        .putExtra(Intent.EXTRA_TITLE, file.getFileName().toString()), SAVE_FILE);
                }).show();
        } catch (IOException error) {
            status.setText(R.string.data_unreadable);
        }
    }

    private void pickMapFiles() {
        if (operation != null) return;
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), PICK_MAPS);
    }

    private void pickMapFolder() {
        if (operation != null) return;
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_MAP_FOLDER);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        Path export = pendingExport;
        pendingExport = null;
        if (result != RESULT_OK || data == null || operation != null || location == null) return;
        if (request == SAVE_FILE && export != null && data.getData() != null) {
            runOperation(R.string.data_exporting, () -> {
                if (!Files.isRegularFile(export, LinkOption.NOFOLLOW_LINKS)) throw new IOException("File is unavailable.");
                try (OutputStream output = getContentResolver().openOutputStream(data.getData(), "wt")) {
                    if (output == null) throw new IOException("Could not open the chosen destination.");
                    Files.copy(export, output);
                }
                return getString(R.string.data_exported);
            });
        } else if (request == PICK_MAP_FOLDER && location.customMaps && data.getData() != null) {
            Path maps = location.directory;
            runOperation(R.string.data_map_importing, () -> importedMaps(
                MapDocuments.importFolder(getContentResolver(), maps, data.getData())));
        } else if (request == PICK_MAPS && location.customMaps) {
            Path maps = location.directory;
            List<Uri> uris = new ArrayList<>();
            ClipData clip = data.getClipData();
            if (clip != null) {
                for (int i = 0; i < clip.getItemCount(); i++) {
                    Uri uri = clip.getItemAt(i).getUri();
                    if (uri != null) uris.add(uri);
                }
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
            if (!uris.isEmpty()) runOperation(R.string.data_map_importing, () -> importedMaps(
                MapDocuments.importFiles(getContentResolver(), maps, uris)));
        }
    }

    private String importedMaps(int count) {
        return getResources().getQuantityString(R.plurals.data_maps_imported, count, count);
    }

    private interface FileOperation {
        String run() throws IOException;
    }

    private void runOperation(int working, FileOperation action) {
        status.setText(working);
        operation = new Thread(() -> {
            String message;
            try {
                message = action.run();
            } catch (IOException | RuntimeException error) {
                Log.w("Vanguard", "Browse Data operation failed", error);
                message = getString(R.string.data_operation_failed, error.getMessage());
            }
            String result = message;
            runOnUiThread(() -> {
                operation = null;
                if (!isDestroyed()) showDirectory(current, result);
            });
        }, "vanguard-data-operation");
        operation.start();
    }

    private void goUp() {
        if (operation != null) return;
        if (current == null) finish();
        else if (current.equals(location.directory)) showLocations();
        else showDirectory(current.getParent(), null);
    }

    @Override
    public void onBackPressed() {
        goUp();
    }
}
