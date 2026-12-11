package com.arena.apkuploader;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.content.Context;
import android.text.InputType;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Locale;

public class MainActivity extends Activity {
    private static final int PICK_APK = 40;
    private static final int ASK_NOTIFICATIONS = 41;
    private static final String PREFS = "uploader_config";
    private EditText endpointInput;
    private EditText tokenInput;
    private TextView fileLabel;
    private TextView statusLabel;
    private Uri selectedUri;
    private String selectedName;
    private long selectedSize;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        buildUi();
        restoreSelection();
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, ASK_NOTIFICATIONS);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String status = prefs.getString("status", "Pronto. Escolha o APK e inicie o envio.");
        statusLabel.setText(status);
    }

    private void buildUi() {
        int pad = dp(18);
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(pad, pad, pad, pad);
        column.setBackgroundColor(0xFF10151E);

        TextView title = new TextView(this);
        title.setText("Enviar APK em segundo plano");
        title.setTextSize(22);
        title.setTextColor(0xFFFFFFFF);
        column.addView(title, matchWrap());

        TextView explanation = new TextView(this);
        explanation.setText("Escolha o APK, informe o endereço da prévia Arena e o código temporário. O envio roda como serviço Android com notificação; você pode sair desta tela. O arquivo não é dividido no telefone.");
        explanation.setTextSize(15);
        explanation.setTextColor(0xFFCCD6E2);
        explanation.setPadding(0, dp(10), 0, dp(14));
        column.addView(explanation, matchWrap());

        endpointInput = new EditText(this);
        endpointInput.setSingleLine(true);
        endpointInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        endpointInput.setHint("https://<endereço-da-prévia>");
        endpointInput.setTextColor(0xFFFFFFFF);
        endpointInput.setHintTextColor(0xFF9BAABD);
        endpointInput.setText(getSharedPreferences(PREFS, MODE_PRIVATE).getString("base_url", ""));
        column.addView(endpointInput, matchWrap());

        tokenInput = new EditText(this);
        tokenInput.setSingleLine(true);
        tokenInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        tokenInput.setHint("Código temporário");
        tokenInput.setTextColor(0xFFFFFFFF);
        tokenInput.setHintTextColor(0xFF9BAABD);
        tokenInput.setPadding(0, dp(8), 0, dp(8));
        column.addView(tokenInput, matchWrap());

        Button choose = new Button(this);
        choose.setText("Escolher APK");
        choose.setOnClickListener(v -> pickApk());
        column.addView(choose, matchWrap());

        fileLabel = new TextView(this);
        fileLabel.setTextColor(0xFFCCD6E2);
        fileLabel.setText("Nenhum APK selecionado");
        fileLabel.setPadding(0, dp(10), 0, dp(10));
        column.addView(fileLabel, matchWrap());

        Button start = new Button(this);
        start.setText("Iniciar envio em segundo plano");
        start.setOnClickListener(v -> beginUpload());
        column.addView(start, matchWrap());

        Button clear = new Button(this);
        clear.setText("Apagar código salvo neste aparelho");
        clear.setOnClickListener(v -> {
            SecretStore.clear(this);
            tokenInput.setText("");
            statusLabel.setText("Código salvo apagado do armazenamento local protegido.");
        });
        column.addView(clear, matchWrap());

        statusLabel = new TextView(this);
        statusLabel.setTextColor(0xFF57C7A5);
        statusLabel.setTextSize(14);
        statusLabel.setPadding(0, dp(14), 0, dp(4));
        column.addView(statusLabel, matchWrap());

        TextView security = new TextView(this);
        security.setText("O token não está embutido no APK nem é enviado a serviços de conta. Ele é guardado criptografado pelo Android Keystore durante a transferência e apagado quando ela termina. Use somente HTTPS.");
        security.setTextSize(13);
        security.setTextColor(0xFF9BAABD);
        security.setPadding(0, dp(14), 0, 0);
        column.addView(security, matchWrap());

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(column);
        setContentView(scroll);
    }

    private void pickApk() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(intent, PICK_APK);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_APK || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException ignored) {
            // Some document providers grant a temporary URI permission only.
        }
        try {
            Selection selection = inspect(uri);
            if (!selection.name.toLowerCase(Locale.ROOT).endsWith(".apk")) {
                statusLabel.setText("Selecione o arquivo APK original (.apk).");
                return;
            }
            if (selection.size <= 0 || selection.size > 8L * 1024L * 1024L * 1024L) {
                statusLabel.setText("Não foi possível confirmar o tamanho ou ele excede 8 GiB.");
                return;
            }
            selectedUri = uri;
            selectedName = selection.name;
            selectedSize = selection.size;
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString("file_uri", uri.toString())
                    .putString("file_name", selectedName)
                    .putLong("file_size", selectedSize)
                    .apply();
            showSelection();
            statusLabel.setText("APK selecionado. Confira o endereço e toque em Iniciar.");
        } catch (Exception e) {
            statusLabel.setText("Não consegui ler o arquivo selecionado: " + safeMessage(e));
        }
    }

    private void beginUpload() {
        if (selectedUri == null) restoreSelection();
        if (selectedUri == null || selectedName == null || selectedSize <= 0) {
            statusLabel.setText("Escolha o APK primeiro.");
            return;
        }
        String base = endpointInput.getText().toString().trim().replaceAll("/+$", "");
        Uri parsed = Uri.parse(base);
        if (!"https".equalsIgnoreCase(parsed.getScheme()) || parsed.getHost() == null) {
            statusLabel.setText("Cole o endereço HTTPS da prévia Arena.");
            return;
        }
        String token = tokenInput.getText().toString();
        if (token.trim().isEmpty()) {
            statusLabel.setText("Cole o código temporário desta conversa.");
            return;
        }
        try {
            SecretStore.saveToken(this, token);
        } catch (Exception e) {
            statusLabel.setText("Não consegui proteger o código no Android Keystore: " + safeMessage(e));
            return;
        }
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        prefs.edit()
                .putString("base_url", base)
                .putString("file_uri", selectedUri.toString())
                .putString("file_name", selectedName)
                .putLong("file_size", selectedSize)
                .putBoolean("upload_requested", true)
                .putString("status", "Preparando o serviço de envio…")
                .apply();
        tokenInput.setText("");
        try {
            Intent service = new Intent(this, UploadService.class).setAction(UploadService.ACTION_START);
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(service); else startService(service);
            statusLabel.setText("Envio iniciado. Acompanhe a notificação persistente; você pode sair desta tela.");
            hideKeyboard();
        } catch (Exception e) {
            statusLabel.setText("Não consegui iniciar o serviço: " + safeMessage(e));
        }
    }

    private void restoreSelection() {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String uri = prefs.getString("file_uri", null);
        if (uri == null) return;
        selectedUri = Uri.parse(uri);
        selectedName = prefs.getString("file_name", null);
        selectedSize = prefs.getLong("file_size", 0);
        if (fileLabel != null && selectedName != null) showSelection();
    }

    private void showSelection() {
        if (fileLabel == null || selectedName == null) return;
        fileLabel.setText(selectedName + "\n" + String.format(Locale.US, "%.2f GiB", selectedSize / (1024.0 * 1024.0 * 1024.0)));
    }

    private Selection inspect(Uri uri) throws Exception {
        String name = null;
        long size = -1;
        try (Cursor cursor = getContentResolver().query(uri, null, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int nameIndex = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int sizeIndex = cursor.getColumnIndex(OpenableColumns.SIZE);
                if (nameIndex >= 0) name = cursor.getString(nameIndex);
                if (sizeIndex >= 0 && !cursor.isNull(sizeIndex)) size = cursor.getLong(sizeIndex);
            }
        }
        if (name == null) name = "apk-selecionado.apk";
        if (size <= 0) {
            try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) {
                if (pfd != null) size = pfd.getStatSize();
            }
        }
        return new Selection(name, size);
    }

    private void hideKeyboard() {
        try {
            InputMethodManager manager = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            manager.hideSoftInputFromWindow(tokenInput.getWindowToken(), 0);
        } catch (Exception ignored) {}
    }

    private String safeMessage(Exception e) {
        String message = e.getMessage();
        return message == null ? e.getClass().getSimpleName() : message;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    private static final class Selection {
        final String name;
        final long size;
        Selection(String name, long size) { this.name = name; this.size = size; }
    }
}
