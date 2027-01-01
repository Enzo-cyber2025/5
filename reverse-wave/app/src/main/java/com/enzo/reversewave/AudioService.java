package com.enzo.reversewave;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Binder;
import android.os.Build;
import android.os.IBinder;

import java.util.List;

/** Owns the audio engine while the activity is in the background. */
public final class AudioService extends Service {
    public static final String ACTION_START = "com.enzo.reversewave.action.START";
    public static final String ACTION_STOP = "com.enzo.reversewave.action.STOP";
    public static final String EXTRA_SOURCE_KIND = "sourceKind";
    public static final String EXTRA_DEVICE_ID = "deviceId";
    public static final String EXTRA_MEDIA_URI = "mediaUri";
    public static final String EXTRA_GAIN = "outputGain";
    public static final String EXTRA_DELAY_MS = "delayMs";

    private static final String CHANNEL_ID = "onda_reversa_audio";
    private static final int NOTIFICATION_ID = 4101;

    public interface Listener {
        void onStatus(String status);
        void onError(String error);
        void onWaveform(short[] samples, int count);
        void onRunningChanged(boolean running);
    }

    public final class LocalBinder extends Binder {
        public AudioService getService() {
            return AudioService.this;
        }
    }

    private final IBinder binder = new LocalBinder();
    private AudioEngine engine;
    private Listener listener;
    private MicrophoneSource selectedSource;
    private Uri mediaUri;
    private float calibrationGain = AudioEngine.DEFAULT_OUTPUT_GAIN;
    private int calibrationDelayMs = AudioEngine.DEFAULT_DELAY_MS;
    private boolean foreground;
    private String lastStatus = "Parado";

    private final AudioEngine.Listener engineListener = new AudioEngine.Listener() {
        @Override
        public void onStatus(String status) {
            lastStatus = status;
            if (listener != null) {
                listener.onStatus(status);
            }
            notifyRunningChanged();
        }

        @Override
        public void onError(String error) {
            if (listener != null) {
                listener.onError(error);
            }
            notifyRunningChanged();
            if (engine == null || !engine.isRunning()) {
                // A focus loss or audio-thread failure must not leave a false
                // ongoing notification behind. Media errors keep the mic alive.
                stopForegroundAndSelf();
            }
        }

        @Override
        public void onWaveform(short[] samples, int count) {
            if (listener != null) {
                listener.onWaveform(samples, count);
            }
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        engine = new AudioEngine(getApplicationContext(), engineListener);
        createNotificationChannel();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return binder;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        listener = null;
        return false;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) {
            return START_NOT_STICKY;
        }
        String action = intent.getAction();
        if (ACTION_STOP.equals(action)) {
            stopAudio();
            return START_NOT_STICKY;
        }
        if (!ACTION_START.equals(action)) {
            return START_NOT_STICKY;
        }

        try {
            // This must happen while the activity is visible and RECORD_AUDIO
            // is granted. In particular, do not defer it until the audio thread
            // has started on Android 14+.
            ensureForeground();
            if (!hasRecordAudioPermission()) {
                throw new SecurityException("Permissão de microfone não concedida");
            }
            MicrophoneSource source = resolveSource(intent);
            String uriValue = intent.getStringExtra(EXTRA_MEDIA_URI);
            Uri uri = uriValue == null ? null : Uri.parse(uriValue);
            float gain = intent.getFloatExtra(EXTRA_GAIN, AudioEngine.DEFAULT_OUTPUT_GAIN);
            int delay = intent.getIntExtra(EXTRA_DELAY_MS, AudioEngine.DEFAULT_DELAY_MS);
            startAudio(source, uri, gain, delay);
        } catch (Exception error) {
            String message = error.getMessage() == null
                    ? getString(R.string.audio_error) : error.getMessage();
            if (listener != null) {
                listener.onError(message);
            }
            stopForegroundAndSelf();
        }
        return START_NOT_STICKY;
    }

    /** Starts or restarts capture from the visible activity or a start intent. */
    public void startAudio(MicrophoneSource source, Uri uri, float gain, int delayMs)
            throws Exception {
        try {
            ensureForeground();
            if (!hasRecordAudioPermission()) {
                throw new SecurityException("Permissão de microfone não concedida");
            }
            if (source == null || !source.available) {
                throw new IllegalArgumentException("Selecione um microfone disponível");
            }
            calibrationGain = sanitizeGain(gain);
            calibrationDelayMs = sanitizeDelay(delayMs);
            selectedSource = source;
            mediaUri = uri;
            if (engine.isRunning()) {
                engine.stop();
            }
            engine.setCalibration(calibrationGain, calibrationDelayMs);
            engine.start(source, uri);
            if (listener != null) {
                listener.onRunningChanged(true);
            }
        } catch (Exception error) {
            if (listener != null) {
                listener.onRunningChanged(false);
            }
            stopForegroundAndSelf();
            throw error;
        }
    }

    public void stopAudio() {
        if (engine != null) {
            engine.stop();
        }
        if (listener != null) {
            listener.onRunningChanged(false);
        }
        stopForegroundAndSelf();
    }

    public void setListener(Listener newListener) {
        listener = newListener;
        if (listener != null) {
            listener.onRunningChanged(isRunning());
            listener.onStatus(lastStatus);
        }
    }

    public void setCalibration(float gain, int delayMs) {
        calibrationGain = sanitizeGain(gain);
        calibrationDelayMs = sanitizeDelay(delayMs);
        if (engine != null) {
            engine.setCalibration(calibrationGain, calibrationDelayMs);
        }
    }

    public boolean isRunning() {
        return engine != null && engine.isRunning();
    }

    public String getBackend() {
        return engine == null ? "CPU" : engine.getBackend();
    }

    public String getBackendDetail() {
        return engine == null ? "Processamento na CPU" : engine.getBackendDetail();
    }

    public float getOutputGain() {
        return calibrationGain;
    }

    public int getDelayMs() {
        return calibrationDelayMs;
    }

    public String getVerificationStatus() {
        return engine == null
                ? "Verificação digital PCM: aguardando captura · não comprova 2 GHz/cancelamento · microfone MUTED"
                : engine.getVerificationStatus();
    }

    public MicrophoneSource getSelectedSource() {
        return selectedSource;
    }

    public Uri getMediaUri() {
        return mediaUri;
    }

    private void notifyRunningChanged() {
        if (listener != null) {
            listener.onRunningChanged(isRunning());
        }
    }

    private MicrophoneSource resolveSource(Intent intent) {
        int kind = intent.getIntExtra(EXTRA_SOURCE_KIND, MicrophoneSource.KIND_INTERNAL);
        int deviceId = intent.getIntExtra(EXTRA_DEVICE_ID, -1);
        List<MicrophoneSource> sources = MicrophoneSource.load(this);
        for (MicrophoneSource candidate : sources) {
            if (candidate.kind != kind || !candidate.available) {
                continue;
            }
            if (kind == MicrophoneSource.KIND_INTERNAL || deviceId < 0
                    || candidate.deviceId == deviceId) {
                return candidate;
            }
        }
        throw new IllegalStateException("O microfone selecionado não está conectado");
    }

    private boolean hasRecordAudioPermission() {
        return checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
    }

    private static float sanitizeGain(float gain) {
        if (Float.isNaN(gain)) {
            return AudioEngine.DEFAULT_OUTPUT_GAIN;
        }
        return Math.max(0, Math.min(1, gain));
    }

    private static int sanitizeDelay(int delayMs) {
        return Math.max(0, Math.min(DelayLine.MAX_DELAY_MS, delayMs));
    }

    private void createNotificationChannel() {
        if (Build.VERSION.SDK_INT < 26) {
            return;
        }
        NotificationManager manager = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (manager == null) {
            return;
        }
        NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
                getString(R.string.notification_channel_name), NotificationManager.IMPORTANCE_LOW);
        channel.setDescription(getString(R.string.notification_channel_description));
        channel.setSound(null, null);
        channel.enableVibration(false);
        manager.createNotificationChannel(channel);
    }

    private Notification buildNotification() {
        Intent openIntent = new Intent(this, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        int pendingFlags = PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE;
        PendingIntent contentIntent = PendingIntent.getActivity(
                this, 0, openIntent, pendingFlags);

        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= 26) {
            builder = new Notification.Builder(this, CHANNEL_ID);
        } else {
            builder = new Notification.Builder(this);
            builder.setSound(null);
        }
        builder.setContentTitle(getString(R.string.notification_title))
                .setContentText(getString(R.string.notification_text))
                .setSmallIcon(R.drawable.ic_mic)
                .setContentIntent(contentIntent)
                .setCategory(Notification.CATEGORY_SERVICE)
                .setPriority(Notification.PRIORITY_LOW)
                .setOngoing(true)
                .setOnlyAlertOnce(true);
        return builder.build();
    }

    private void ensureForeground() {
        if (foreground) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFICATION_ID, buildNotification(),
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
        } else {
            startForeground(NOTIFICATION_ID, buildNotification());
        }
        foreground = true;
    }

    private void stopForegroundAndSelf() {
        if (foreground) {
            stopForeground(true);
            foreground = false;
        }
        stopSelf();
    }

    @Override
    public void onDestroy() {
        if (engine != null) {
            engine.release();
        }
        listener = null;
        foreground = false;
        super.onDestroy();
    }
}
