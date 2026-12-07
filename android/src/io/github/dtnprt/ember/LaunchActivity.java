package io.github.dtnprt.ember;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;

/**
 * Start screen. If a ROM (.gba) is already in the app's files folder the game starts at once; otherwise the user
 * picks their own ROM with the system file picker and it is copied there. Holding the app icon and choosing
 * "App info -> Storage -> Clear data" removes it again (the save files too).
 */
public class LaunchActivity extends Activity {
    private static final int PICK = 1;
    private TextView info;

    private File romDir() {
        File d = getExternalFilesDir(null);
        if (d == null) d = getFilesDir();
        d.mkdirs();
        return d;
    }

    private boolean haveRom() {
        File[] fs = romDir().listFiles();
        if (fs == null) return false;
        for (File f : fs) if (f.getName().toLowerCase(Locale.ROOT).endsWith(".gba")) return true;
        return false;
    }

    private void startGame() {
        startActivity(new Intent(this, EmberActivity.class));
        finish();
    }

    private boolean german() { return Locale.getDefault().getLanguage().equals("de"); }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (haveRom()) { startGame(); return; }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(Color.rgb(24, 12, 10));
        box.setPadding(48, 48, 48, 48);
        TextView title = new TextView(this);
        title.setText("ember-engine");
        title.setTextColor(Color.rgb(255, 180, 59));
        title.setTextSize(32);
        title.setGravity(Gravity.CENTER);
        info = new TextView(this);
        info.setTextColor(Color.rgb(240, 230, 220));
        info.setTextSize(16);
        info.setGravity(Gravity.CENTER);
        info.setPadding(0, 32, 0, 32);
        info.setText(german()
            ? "Wähle deine eigene ROM von Pokémon Feuerrot oder Blattgrün (.gba, deutsch oder englisch).\nSie wird einmal in den App-Ordner kopiert."
            : "Choose your own Pokémon FireRed or LeafGreen ROM (.gba, German or English).\nIt is copied into the app's folder once.");
        Button pick = new Button(this);
        pick.setText(german() ? "ROM auswählen" : "Choose ROM");
        pick.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, PICK);
        });
        box.addView(title);
        box.addView(info);
        box.addView(pick);
        setContentView(box);
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int i = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (i >= 0) return c.getString(i);
            }
        } catch (Exception e) { /* fall through */ }
        return "rom.gba";
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != PICK || res != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        String name = displayName(uri).replaceAll("[/\\\\]", "_");
        if (!name.toLowerCase(Locale.ROOT).endsWith(".gba")) name = name + ".gba";
        File out = new File(romDir(), name);
        long n = 0;
        try (InputStream in = getContentResolver().openInputStream(uri); OutputStream os = new FileOutputStream(out)) {
            byte[] buf = new byte[1 << 16];
            int k;
            while ((k = in.read(buf)) > 0) { os.write(buf, 0, k); n += k; }
        } catch (Exception e) {
            out.delete();
            info.setText((german() ? "Kopieren fehlgeschlagen: " : "Copy failed: ") + e.getMessage());
            return;
        }
        if (n < (1 << 20) || n > (32 << 20)) {
            out.delete();
            info.setText(german() ? "Das ist keine GBA-ROM (Größe passt nicht). Bitte eine .gba-Datei wählen."
                                  : "That is not a GBA ROM (wrong size). Please choose a .gba file.");
            return;
        }
        startGame();
    }
}
