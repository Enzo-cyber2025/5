package com.arena.apkuploader;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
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
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import javax.net.ssl.HttpsURLConnection;

public class MainActivity extends Activity {
    private static final int PICK_APK = 40;
    private static final int ASK_NOTIFICATIONS = 41;
    private static final String PREFS = "uploader_config";
    private final ExecutorService configExecutor = Executors.newSingleThreadExecutor();
    private TextView configLabel;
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
        handleConfigIntent(getIntent());
        requestNotificationPermission();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleConfigIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String status = prefs.getString("status", "Pronto. Configure esta conversa e escolha o APK.");
        if (statusLabel != null) statusLabel.setText(status);
        refreshConfigLabel();
    }

    private void buildUi() {
        int pad = dp(18);
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(pad, pad, pad, pad);
        column.setBackgroundColor(0xFF10151E);

        TextView title = new TextView(this);
        title.setText("APK Uploader — esta conversa");
        title.setTextSize(22);
        title.setTextColor(0xFFFFFFFF);
        column.addView(title, matchWrap());

        TextView explanation = new TextView(this);
        explanation.setText("Na página de upload desta conversa, informe o código de acesso e toque em “Gerar link”. O link de uso único abre este app e o vincula ao destino fixo desta sessão. Depois escolha o APK e inicie o serviço em segundo plano.");
        explanation.setTextSize(15);
        explanation.setTextColor(0xFFCCD6E2);
        explanation.setPadding(0, dp(10), 0, dp(14));
        column.addView(explanation, matchWrap());

        configLabel = new TextView(this);
        configLabel.setTextColor(0xFF57C7A5);
        configLabel.setTextSize(14);
        configLabel.setPadding(0, dp(8), 0, dp(10));
        column.addView(configLabel, matchWrap());

        Button choose = new Button(this);
        choose.setText("Escolher APK original");
        choose.setOnClickListener(v -> pickApk());
        column.addView(choose, matchWrap());

        fileLabel = new TextView(this);
        fileLabel.setTextColor(0xFFCCD6E2);
        fileLabel.setText("Nenhum APK selecionado");
        fileLabel.setPadding(0, dp(10), 0, dp(10));
        column.addView(fileLabel, matchWrap());

        Button start = new Button(this);
        start.setText("Iniciar / retomar envio em segundo plano");
        start.setOnClickListener(v -> beginUpload());
        column.addView(start, matchWrap());

        Button clear = new Button(this);
        clear.setText("Desvincular desta conversa e apagar o código");
        clear.setOnClickListener(v -> clearSession());
        column.addView(clear, matchWrap());

        statusLabel = new TextView(this);
        statusLabel.setTextColor(0xFF57C7A5);
        statusLabel.setTextSize(14);
        statusLabel.setPadding(0, dp(14), 0, dp(4));
        column.addView(statusLabel, matchWrap());

        TextView security = new TextView(this);
        security.setText("Este build só se conecta à prévia desta conversa. O link leva um código temporário de uso único — nunca o token de upload. O token é resgatado por HTTPS, protegido pelo Android Keystore e apagado ao concluir. O destino não pode ser alterado no app.");
        security.setTextSize(13);
        security.setTextColor(0xFF9BAABD);
        security.setPadding(0, dp(14), 0, 0);
        column.addView(security, matchWrap());

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(column);
        setContentView(scroll);
        refreshConfigLabel();
    }

    private void requestNotificationPermission() {
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, ASK_NOTIFICATIONS);
        }
    }

    private void handleConfigIntent(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction())) return;
        Uri data = intent.getData();
        if (data == null || !"arenaapkuploader".equalsIgnoreCase(data.getScheme())
                || !"configure".equalsIgnoreCase(data.getHost())) return;

        String code = data.getQueryParameter("code");
        // Clear the Activity's retained Intent before any network request; the setup code is not persisted.
        setIntent(new Intent(this, MainActivity.class));
        if (code == null || !code.matches("[A-Za-z0-9_-]{32,64}")) {
            setConfigStatus("Link inválido ou expirado. Gere outro na página desta conversa.");
            return;
        }

        setConfigStatus("Validando o link de uso único desta conversa…");
        configExecutor.execute(() -> redeemAndStoreConfig(code));
    }

    private void redeemAndStoreConfig(String code) {
        String message;
        try {
            JSONObject response = redeemConfigCode(code);
            String endpoint = response.optString("endpoint", "");
            String token = response.optString("token", "");
            if (!SessionEndpoint.BASE_URL.equals(endpoint) || token.isEmpty() || token.length() > 4096) {
                throw new IOException("Invalid configuration response");
            }
            SecretStore.saveToken(getApplicationContext(), token);
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString("base_url", SessionEndpoint.BASE_URL)
                    .putBoolean("upload_requested", false)
                    .putString("status", "Sessão desta conversa configurada. Escolha o APK para continuar.")
                    .apply();
            message = "Sessão desta conversa configurada. Escolha o APK original.";
        } catch (Exception ignored) {
            message = "Não foi possível configurar. O link expirou ou a prévia está indisponível; gere outro na página desta conversa.";
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString("status", message).apply();
        }
        final String result = message;
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            if (statusLabel != null) statusLabel.setText(result);
            refreshConfigLabel();
        });
    }

    private JSONObject redeemConfigCode(String code) throws Exception {
        URL url = new URL(SessionEndpoint.BASE_URL + "/api/app-config/redeem");
        HttpsURLConnection connection = (HttpsURLConnection) url.openConnection();
        connection.setRequestMethod("POST");
        connection.setConnectTimeout(20_000);
        connection.setReadTimeout(30_000);
        connection.setUseCaches(false);
        connection.setInstanceFollowRedirects(false);
        connection.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        connection.setRequestProperty("Cache-Control", "no-store");
        connection.setDoOutput(true);
        byte[] body = new JSONObject().put("code", code).toString().getBytes(StandardCharsets.UTF_8);
        connection.setFixedLengthStreamingMode(body.length);
        try {
            try (OutputStream output = connection.getOutputStream()) {
                output.write(body);
            }
            int responseCode = connection.getResponseCode();
            InputStream source = responseCode >= 200 && responseCode < 300
                    ? connection.getInputStream() : connection.getErrorStream();
            String responseText = "";
            if (source != null) {
                try (InputStream input = source; ByteArrayOutputStream output = new ByteArrayOutputStream()) {
                    byte[] buffer = new byte[4096];
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        if (output.size() + count > 16 * 1024) throw new IOException("Configuration response too large");
                        output.write(buffer, 0, count);
                    }
                    responseText = output.toString("UTF-8");
                }
            }
            JSONObject response = responseText.isEmpty() ? new JSONObject() : new JSONObject(responseText);
            if (responseCode < 200 || responseCode >= 300) {
                throw new IOException("Setup link rejected");
            }
            return response;
        } finally {
            connection.disconnect();
        }
    }

    private boolean isAllowedEndpoint(String endpoint) {
        return SessionEndpoint.BASE_URL.equals(endpoint);
    }

    private void setConfigStatus(String message) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString("status", message).apply();
        if (statusLabel != null) statusLabel.setText(message);
    }

    private void refreshConfigLabel() {
        if (configLabel == null) return;
        String base = getSharedPreferences(PREFS, MODE_PRIVATE).getString("base_url", "");
        if (base == null || base.isEmpty()) {
            configLabel.setText("Sessão: não configurada — abra o link desta conversa.");
            return;
        }
        Uri uri = Uri.parse(base);
        configLabel.setText("Sessão configurada: " + uri.getHost());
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
            statusLabel.setText("APK selecionado. Toque em iniciar; o envio continuará com notificação.");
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
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String base = prefs.getString("base_url", "");
        if (!isAllowedEndpoint(base)) {
            statusLabel.setText("Abra o link de configuração gerado na prévia desta conversa.");
            return;
        }
        try {
            String token = SecretStore.loadToken(this);
            if (token == null || token.isEmpty()) {
                statusLabel.setText("Configuração ausente. Gere novamente o link na prévia desta conversa.");
                return;
            }
        } catch (Exception e) {
            statusLabel.setText("O código salvo não pode ser lido; gere novamente o link desta conversa.");
            return;
        }
        prefs.edit()
                .putString("file_uri", selectedUri.toString())
                .putString("file_name", selectedName)
                .putLong("file_size", selectedSize)
                .putBoolean("upload_requested", true)
                .putString("status", "Preparando o serviço de envio…")
                .apply();
        try {
            Intent service = new Intent(this, UploadService.class).setAction(UploadService.ACTION_START);
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(service); else startService(service);
            statusLabel.setText("Envio iniciado. Acompanhe a notificação; você pode sair desta tela.");
            hideKeyboard();
        } catch (Exception e) {
            statusLabel.setText("Não consegui iniciar o serviço: " + safeMessage(e));
        }
    }

    private void clearSession() {
        SecretStore.clear(this);
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .remove("base_url")
                .putBoolean("upload_requested", false)
                .putString("status", "Sessão desvinculada e código local apagado.")
                .apply();
        refreshConfigLabel();
        statusLabel.setText("Sessão desvinculada e código local apagado.");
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
            manager.hideSoftInputFromWindow(statusLabel.getWindowToken(), 0);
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
