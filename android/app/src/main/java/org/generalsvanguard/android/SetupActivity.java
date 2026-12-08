package org.generalsvanguard.android;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.IOException;
import java.io.InputStream;

public final class SetupActivity extends Activity {
    private static final int PICK_GAME_DATA = 1;
    private static final int PICK_GAME_FOLDER = 2;

    private Thread importer;
    private TextView status;
    private Button select;
    private Button selectFolder;
    private Button play;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER_HORIZONTAL);
        int inset = (int) (24 * getResources().getDisplayMetrics().density);
        layout.setPadding(inset, inset * 3, inset, inset);
        setContentView(layout);

        TextView title = new TextView(this);
        title.setText(R.string.app_name);
        title.setTextSize(28);
        layout.addView(title);

        status = new TextView(this);
        status.setTextSize(16);
        status.setPadding(0, inset, 0, inset);
        layout.addView(status);

        select = new Button(this);
        select.setText(R.string.import_data);
        select.setOnClickListener(v -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/zip");
            startActivityForResult(intent, PICK_GAME_DATA);
        });
        layout.addView(select);

        selectFolder = new Button(this);
        selectFolder.setText(R.string.import_folder);
        selectFolder.setOnClickListener(v -> startActivityForResult(
            new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_GAME_FOLDER));
        layout.addView(selectFolder);

        play = new Button(this);
        play.setText(R.string.start_game);
        play.setOnClickListener(v -> startActivity(new Intent(this, GameActivity.class)));
        layout.addView(play);

        showStatus(null);
    }

    private void showStatus(String failure) {
        boolean ready = GameDataImporter.hasGameData(getFilesDir().toPath().resolve("GameData"));
        boolean busy = importer != null;
        play.setVisibility(ready ? View.VISIBLE : View.GONE);
        select.setVisibility(ready ? View.GONE : View.VISIBLE);
        select.setEnabled(!busy);
        selectFolder.setVisibility(ready ? View.GONE : View.VISIBLE);
        selectFolder.setEnabled(!busy);
        status.setText(busy ? getString(R.string.importing) : failure != null ? failure :
            getString(ready ? R.string.ready : R.string.select_data));
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent result) {
        super.onActivityResult(requestCode, resultCode, result);
        if ((requestCode != PICK_GAME_DATA && requestCode != PICK_GAME_FOLDER)
                || resultCode != RESULT_OK || result == null
                || result.getData() == null || importer != null) {
            return;
        }
        Uri uri = result.getData();
        importer = new Thread(() -> {
            String failure = null;
            try {
                if (requestCode == PICK_GAME_FOLDER) {
                    GameFolderImporter.importFolder(getContentResolver(), uri, getFilesDir().toPath());
                } else {
                    try (InputStream source = getContentResolver().openInputStream(uri)) {
                        if (source == null) {
                            throw new IOException("The selected document could not be opened.");
                        }
                        GameDataImporter.importZip(source, getFilesDir().toPath());
                    }
                }
            } catch (IOException | SecurityException error) {
                Log.e("Vanguard", "Game data import failed", error);
                failure = getString(R.string.import_failed, error.getLocalizedMessage());
            }
            String message = failure;
            runOnUiThread(() -> {
                importer = null;
                if (!isDestroyed()) {
                    showStatus(message);
                }
            });
        }, "game-data-import");
        showStatus(null);
        importer.start();
    }
}
