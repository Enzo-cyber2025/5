package com.arena.apkuploader;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

public class UploadService extends Service {
    static final String ACTION_START = "com.arena.apkuploader.START";
    private static final String PREFS = "uploader_config";
    private static final String CHANNEL_ID = "apk_upload_progress";
    private static final int NOTIFICATION_ID = 7104;
    private static final int CHUNK_SIZE = 16 * 1024 * 1024;
    private static final long MAX_SIZE = 8L * 1024L * 1024L * 1024L;
    private static final int CONNECT_TIMEOUT_MS = 30_000;
    private static final int READ_TIMEOUT_MS = 30 * 60 * 1000;
    private final AtomicBoolean working = new AtomicBoolean(false);
    private volatile Thread worker;
    private PowerManager.WakeLock wakeLock;

    @Override
    public void onCreate() {
        super.onCreate();
        createNotificationChannel();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        startInForeground(buildNotification("Preparando o envio…", 0, false));
        acquireWakeLock();
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!prefs.getBoolean("upload_requested", false)) {
            finishService("Nenhum envio pendente.", false);
            return START_NOT_STICKY;
        }
        if (working.compareAndSet(false, true)) {
            worker = new Thread(this::runUpload, "apk-background-upload");
            worker.start();
        }
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void runUpload() {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        try {
            String base = prefs.getString("base_url", "");
            String uriText = prefs.getString("file_uri", "");
            String name = prefs.getString("file_name", "");
            long size = prefs.getLong("file_size", -1);
            String token = SecretStore.loadToken(this);
            if (base == null || !base.startsWith("https://") || uriText == null || uriText.isEmpty()
                    || name == null || !name.toLowerCase(Locale.ROOT).endsWith(".apk")
                    || size < 1 || size > MAX_SIZE || token == null || token.isEmpty()) {
                throw new IOException("Configuração do envio incompleta ou inválida.");
            }
            Uri uri = Uri.parse(uriText);
            String firstHash = sha256(readPrefix(uri, (int) Math.min(size, 1024L * 1024L)));
            JSONObject start = postJson(base, "/api/start", token,
                    new JSONObject().put("name", name).put("size", size).put("firstChunkSha256", firstHash));
            String uploadId = start.getString("uploadId");
            long offset = start.getLong("offset");
            if (offset < 0 || offset > size) throw new IOException("O servidor retornou um offset inválido.");
            updateState("Enviando " + name + " — " + percent(offset, size) + "%");
            updateNotification("Enviando " + name, percent(offset, size), true);

            InputStream source = openInput(uri);
            try {
                skipFully(source, offset);
                int retries = 0;
                while (offset < size) {
                    int length = (int) Math.min((long) CHUNK_SIZE, size - offset);
                    byte[] chunk = readExactly(source, length);
                    String chunkHash = sha256(chunk);
                    boolean accepted = false;
                    for (int attempt = 0; attempt < 20 && !accepted; attempt++) {
                        try {
                            JSONObject ack = postChunk(base, token, uploadId, offset, chunk, chunkHash);
                            long next = ack.getLong("offset");
                            if (next <= offset || next > size) throw new IOException("Offset inesperado do servidor.");
                            offset = next;
                            accepted = true;
                            retries = 0;
                        } catch (Exception networkOrServerError) {
                            if (networkOrServerError instanceof HttpFailure) {
                                int code = ((HttpFailure) networkOrServerError).code;
                                if (code == 400 || code == 401 || code == 403 || code == 404) {
                                    throw new IOException(safeMessage(networkOrServerError), networkOrServerError);
                                }
                            }
                            JSONObject status;
                            try {
                                status = getStatus(base, token);
                            } catch (Exception statusError) {
                                retries++;
                                if (retries >= 20) throw new IOException("A conexão caiu; reabra o app para retomar.", statusError);
                                Thread.sleep(Math.min(2000L * retries, 20_000L));
                                continue;
                            }
                            if (!uploadId.equals(status.optString("uploadId"))) {
                                throw new IOException("A sessão de upload não corresponde mais.", networkOrServerError);
                            }
                            long serverOffset = status.getLong("offset");
                            if (serverOffset < 0 || serverOffset > size) throw new IOException("Offset inválido no status do servidor.");
                            if (serverOffset > offset) {
                                offset = serverOffset;
                                source.close();
                                source = openInput(uri);
                                skipFully(source, offset);
                                accepted = true;
                                retries = 0;
                            } else if (serverOffset == offset) {
                                retries++;
                                if (retries >= 20) throw new IOException("Muitas falhas de rede. Reabra o app e retome o envio.", networkOrServerError);
                                Thread.sleep(Math.min(2000L * retries, 20_000L));
                            } else {
                                throw new IOException("O servidor informou um offset anterior ao enviado.");
                            }
                        }
                    }
                    if (!accepted) throw new IOException("Não foi possível enviar o próximo bloco.");
                    acquireWakeLock();
                    updateState("Enviando " + name + " — " + percent(offset, size) + "%");
                    updateNotification("Enviando " + name, percent(offset, size), true);
                }
            } finally {
                try { source.close(); } catch (IOException ignored) {}
            }

            JSONObject done = postJson(base, "/api/finish", token, new JSONObject().put("uploadId", uploadId));
            String sha = done.getString("sha256");
            long finalSize = done.getLong("size");
            if (finalSize != size) throw new IOException("O tamanho final não corresponde ao APK selecionado.");
            SecretStore.clear(this);
            prefs.edit().putBoolean("upload_requested", false)
                    .putString("status", "Upload concluído — SHA-256: " + sha).apply();
            updateNotification("Upload concluído — SHA-256 calculado", 100, false);
            stopForeground(false);
            stopSelf();
        } catch (Exception e) {
            String message = safeMessage(e);
            prefs.edit().putBoolean("upload_requested", false)
                    .putString("status", "Envio interrompido: " + message + ". Toque em retomar no app.").apply();
            updateNotification("Envio interrompido", 0, false);
            stopForeground(false);
            stopSelf();
        } finally {
            working.set(false);
            releaseWakeLock();
        }
    }

    private JSONObject postJson(String base, String path, String token, JSONObject body) throws Exception {
        byte[] bytes = body.toString().getBytes(StandardCharsets.UTF_8);
        HttpURLConnection connection = openConnection(base + path, "POST", token);
        connection.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        connection.setFixedLengthStreamingMode(bytes.length);
        connection.setDoOutput(true);
        try (OutputStream out = connection.getOutputStream()) {
            out.write(bytes);
        }
        return readJsonResponse(connection);
    }

    private JSONObject postChunk(String base, String token, String uploadId, long offset, byte[] data, String hash) throws Exception {
        String path = "/api/chunk?offset=" + offset;
        HttpURLConnection connection = openConnection(base + path, "POST", token);
        connection.setRequestProperty("Content-Type", "application/octet-stream");
        connection.setRequestProperty("X-Upload-ID", uploadId);
        connection.setRequestProperty("X-Offset", Long.toString(offset));
        connection.setRequestProperty("X-Chunk-SHA256", hash);
        connection.setFixedLengthStreamingMode(data.length);
        connection.setDoOutput(true);
        try (OutputStream out = connection.getOutputStream()) {
            out.write(data);
        }
        return readJsonResponse(connection);
    }

    private JSONObject getStatus(String base, String token) throws Exception {
        HttpURLConnection connection = openConnection(base + "/api/status", "GET", token);
        return readJsonResponse(connection);
    }

    private HttpURLConnection openConnection(String address, String method, String token) throws Exception {
        URL url = new URL(address);
        if (!"https".equalsIgnoreCase(url.getProtocol()) || url.getHost() == null) {
            throw new IOException("Use somente o endereço HTTPS da prévia Arena.");
        }
        HttpURLConnection connection = (HttpURLConnection) url.openConnection();
        connection.setRequestMethod(method);
        connection.setConnectTimeout(CONNECT_TIMEOUT_MS);
        connection.setReadTimeout(READ_TIMEOUT_MS);
        connection.setUseCaches(false);
        connection.setInstanceFollowRedirects(false);
        connection.setRequestProperty("X-Upload-Token", token);
        connection.setRequestProperty("Cache-Control", "no-store");
        return connection;
    }

    private JSONObject readJsonResponse(HttpURLConnection connection) throws Exception {
        int code = connection.getResponseCode();
        InputStream stream = code >= 200 && code < 300 ? connection.getInputStream() : connection.getErrorStream();
        String text = "";
        if (stream != null) {
            try (InputStream in = stream; ByteArrayOutputStream out = new ByteArrayOutputStream()) {
                byte[] buffer = new byte[8192];
                int n;
                while ((n = in.read(buffer)) != -1) {
                    if (out.size() + n > 1024 * 1024) throw new IOException("Resposta do servidor excedeu 1 MiB.");
                    out.write(buffer, 0, n);
                }
                text = out.toString("UTF-8");
            }
        }
        connection.disconnect();
        JSONObject result;
        try {
            result = text.isEmpty() ? new JSONObject() : new JSONObject(text);
        } catch (Exception e) {
            throw new IOException("Resposta JSON inválida do servidor.", e);
        }
        if (code < 200 || code >= 300) {
            throw new HttpFailure(code, result.optString("error", "HTTP " + code));
        }
        return result;
    }

    private InputStream openInput(Uri uri) throws IOException {
        InputStream input = getContentResolver().openInputStream(uri);
        if (input == null) throw new IOException("O Android não conseguiu abrir o APK escolhido.");
        return input;
    }

    private byte[] readPrefix(Uri uri, int length) throws IOException {
        try (InputStream input = openInput(uri)) {
            return readExactly(input, length);
        }
    }

    private byte[] readExactly(InputStream input, int length) throws IOException {
        byte[] data = new byte[length];
        int position = 0;
        while (position < length) {
            int count = input.read(data, position, length - position);
            if (count < 0) throw new IOException("O arquivo terminou antes do tamanho informado.");
            position += count;
        }
        return data;
    }

    private void skipFully(InputStream input, long bytes) throws IOException {
        long remaining = bytes;
        byte[] scratch = new byte[64 * 1024];
        while (remaining > 0) {
            long skipped = input.skip(remaining);
            if (skipped > 0) {
                remaining -= skipped;
            } else {
                int count = input.read(scratch, 0, (int) Math.min((long) scratch.length, remaining));
                if (count < 0) throw new IOException("Não foi possível retomar no ponto salvo do arquivo.");
                remaining -= count;
            }
        }
    }

    private String sha256(byte[] data) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        byte[] hash = digest.digest(data);
        StringBuilder result = new StringBuilder(hash.length * 2);
        for (byte b : hash) result.append(String.format(Locale.ROOT, "%02x", b & 0xff));
        return result.toString();
    }

    private int percent(long offset, long size) {
        if (size <= 0) return 0;
        return (int) Math.max(0, Math.min(100, (offset * 100L) / size));
    }

    private void updateState(String status) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString("status", status).apply();
    }

    private void updateNotification(String title, int progress, boolean ongoing) {
        Notification notification = buildNotification(title, progress, ongoing);
        NotificationManager manager = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        manager.notify(NOTIFICATION_ID, notification);
    }

    private Notification buildNotification(String text, int progress, boolean ongoing) {
        Intent open = new Intent(this, MainActivity.class);
        PendingIntent pending = PendingIntent.getActivity(this, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder builder = Build.VERSION.SDK_INT >= 26
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        builder.setSmallIcon(android.R.drawable.stat_sys_upload)
                .setContentTitle("APK Background Uploader")
                .setContentText(text)
                .setContentIntent(pending)
                .setOnlyAlertOnce(true)
                .setOngoing(ongoing)
                .setAutoCancel(!ongoing);
        if (ongoing) builder.setProgress(100, Math.max(0, Math.min(100, progress)), false);
        return builder.build();
    }

    private void startInForeground(Notification notification) {
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        } else {
            startForeground(NOTIFICATION_ID, notification);
        }
    }

    private void createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel channel = new NotificationChannel(CHANNEL_ID, "Envio de APK", NotificationManager.IMPORTANCE_LOW);
            channel.setDescription("Progresso do envio do APK em segundo plano");
            NotificationManager manager = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
            manager.createNotificationChannel(channel);
        }
    }

    private void acquireWakeLock() {
        try {
            if (wakeLock == null) {
                PowerManager manager = (PowerManager) getSystemService(POWER_SERVICE);
                wakeLock = manager.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "ArenaApkUploader:Transfer");
                wakeLock.setReferenceCounted(false);
            }
            if (!wakeLock.isHeld()) wakeLock.acquire(5L * 60L * 60L * 1000L);
        } catch (Exception ignored) {
            // The foreground service and resumable server offset still allow a later retry.
        }
    }

    private void releaseWakeLock() {
        try {
            if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        } catch (Exception ignored) {}
    }

    @Override
    public void onDestroy() {
        releaseWakeLock();
        super.onDestroy();
    }

    private void finishService(String status, boolean successful) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putBoolean("upload_requested", false)
                .putString("status", status)
                .apply();
        if (successful) SecretStore.clear(this);
        releaseWakeLock();
        stopForeground(false);
        stopSelf();
    }

    private String safeMessage(Exception e) {
        if (e instanceof HttpFailure) return ((HttpFailure) e).publicMessage;
        String message = e.getMessage();
        return message == null ? e.getClass().getSimpleName() : message;
    }

    private static final class HttpFailure extends IOException {
        final int code;
        final String publicMessage;
        HttpFailure(int code, String message) {
            super("HTTP " + code + ": " + message);
            this.code = code;
            this.publicMessage = "HTTP " + code + ": " + message;
        }
    }
}
