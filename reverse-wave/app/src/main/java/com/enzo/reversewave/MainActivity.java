package com.enzo.reversewave;

import android.Manifest;
import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.view.MenuItem;
import android.view.View;
import android.widget.Button;
import android.widget.PopupMenu;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;

public final class MainActivity extends Activity {
    private static final int REQUEST_MICROPHONE = 10;
    private static final int REQUEST_MEDIA = 20;

    private AudioService audioService;
    private boolean serviceBound;
    private boolean pendingStart;
    private boolean audioRunning;
    private AudioManager audioManager;

    private MicrophoneSource selectedSource;
    private final List<MicrophoneSource> sources = new ArrayList<>();
    private Uri mediaUri;
    private float outputGain = AudioEngine.DEFAULT_OUTPUT_GAIN;
    private int delayMs = AudioEngine.DEFAULT_DELAY_MS;
    private String lastBackend = "CPU";
    private String lastDetail = "Processamento na CPU";

    private Button micButton;
    private Button mediaButton;
    private Button clearMediaButton;
    private Button startButton;
    private TextView statusText;
    private TextView backendText;
    private TextView mediaLabel;
    private TextView gainValueText;
    private TextView delayValueText;
    private TextView verificationText;
    private SeekBar gainSeekBar;
    private SeekBar delaySeekBar;
    private WaveformView waveformView;

    private final Handler verificationHandler = new Handler(Looper.getMainLooper());
    private final Runnable verificationPoll = new Runnable() {
        @Override
        public void run() {
            updateVerificationText();
            verificationHandler.postDelayed(this, 500);
        }
    };

    private final AudioService.Listener audioListener = new AudioService.Listener() {
        @Override
        public void onStatus(final String status) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!isDestroyed()) {
                        statusText.setText(status);
                        updateStartButton();
                        updateBackend();
                        updateVerificationText();
                    }
                }
            });
        }

        @Override
        public void onError(final String error) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!isDestroyed()) {
                        pendingStart = false;
                        showError(error);
                        updateStartButton();
                    }
                }
            });
        }

        @Override
        public void onWaveform(final short[] samples, final int count) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!isDestroyed()) {
                        waveformView.setSamples(samples, count);
                    }
                }
            });
        }

        @Override
        public void onRunningChanged(final boolean running) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (isDestroyed()) {
                        return;
                    }
                    audioRunning = running;
                    if (running) {
                        pendingStart = false;
                    }
                    updateStartButton();
                    updateBackend();
                    updateVerificationText();
                }
            });
        }
    };

    private final ServiceConnection serviceConnection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder binder) {
            audioService = ((AudioService.LocalBinder) binder).getService();
            MicrophoneSource currentSource = audioService.getSelectedSource();
            if (currentSource != null) {
                selectedSource = currentSource;
            }
            Uri currentMedia = audioService.getMediaUri();
            if (currentMedia != null) {
                mediaUri = currentMedia;
            }
            outputGain = audioService.getOutputGain();
            delayMs = audioService.getDelayMs();
            gainSeekBar.setProgress(Math.round(outputGain * 100));
            delaySeekBar.setProgress(delayMs);
            updateCalibrationLabels();
            audioService.setCalibration(outputGain, delayMs);
            audioService.setListener(audioListener);
            audioRunning = audioService.isRunning();
            if (!audioRunning) {
                pendingStart = false;
            }
            lastBackend = audioService.getBackend();
            lastDetail = audioService.getBackendDetail();
            updateMicrophoneButton();
            updateMediaLabel();
            updateStartButton();
            updateBackend();
            updateVerificationText();
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            audioService = null;
            audioRunning = false;
            pendingStart = false;
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!isDestroyed()) {
                        updateStartButton();
                        updateBackend();
                        updateVerificationText();
                    }
                }
            });
        }
    };

    private final AudioDeviceCallback deviceCallback = new AudioDeviceCallback() {
        @Override
        public void onAudioDevicesAdded(AudioDeviceInfo[] devices) {
            onDevicesChanged();
        }

        @Override
        public void onAudioDevicesRemoved(AudioDeviceInfo[] devices) {
            onDevicesChanged();
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        micButton = findViewById(R.id.micButton);
        mediaButton = findViewById(R.id.mediaButton);
        clearMediaButton = findViewById(R.id.clearMediaButton);
        startButton = findViewById(R.id.startButton);
        statusText = findViewById(R.id.statusText);
        backendText = findViewById(R.id.backendText);
        mediaLabel = findViewById(R.id.mediaLabel);
        gainValueText = findViewById(R.id.gainValueText);
        delayValueText = findViewById(R.id.delayValueText);
        verificationText = findViewById(R.id.verificationText);
        gainSeekBar = findViewById(R.id.gainSeekBar);
        delaySeekBar = findViewById(R.id.delaySeekBar);
        waveformView = findViewById(R.id.waveformView);
        audioManager = (AudioManager) getSystemService(AUDIO_SERVICE);

        gainSeekBar.setProgress(Math.round(outputGain * 100));
        delaySeekBar.setProgress(delayMs);
        gainSeekBar.setEnabled(false);
        delaySeekBar.setEnabled(false);
        gainSeekBar.setOnSeekBarChangeListener(calibrationChangeListener);
        delaySeekBar.setOnSeekBarChangeListener(calibrationChangeListener);
        updateCalibrationLabels();

        micButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                showMicrophonePicker();
            }
        });
        mediaButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                chooseMedia();
            }
        });
        clearMediaButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                clearMedia();
            }
        });
        startButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                toggleAudio();
            }
        });

        refreshMicrophoneSources();
        updateMediaLabel();
        updateStartButton();
        updateVerificationText();
    }

    private final SeekBar.OnSeekBarChangeListener calibrationChangeListener =
            new SeekBar.OnSeekBarChangeListener() {
                @Override
                public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                    updateCalibrationLabels();
                    if (fromUser) {
                        applyCalibration();
                    }
                }

                @Override
                public void onStartTrackingTouch(SeekBar seekBar) {
                }

                @Override
                public void onStopTrackingTouch(SeekBar seekBar) {
                    applyCalibration();
                }
            };

    @Override
    protected void onStart() {
        super.onStart();
        if (!serviceBound) {
            serviceBound = bindService(new Intent(this, AudioService.class),
                    serviceConnection, Context.BIND_AUTO_CREATE);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        verificationHandler.removeCallbacks(verificationPoll);
        verificationHandler.post(verificationPoll);
        refreshMicrophoneSources();
        if (audioManager != null) {
            try {
                audioManager.registerAudioDeviceCallback(deviceCallback, null);
            } catch (Exception ignored) {
                // The selector still works with the devices visible at onResume.
            }
        }
    }

    @Override
    protected void onPause() {
        verificationHandler.removeCallbacks(verificationPoll);
        if (audioManager != null) {
            try {
                audioManager.unregisterAudioDeviceCallback(deviceCallback);
            } catch (Exception ignored) {
            }
        }
        super.onPause();
    }

    @Override
    protected void onStop() {
        // Unbind only the UI. AudioService deliberately keeps owning the engine.
        verificationHandler.removeCallbacks(verificationPoll);
        if (serviceBound) {
            unbindService(serviceConnection);
            serviceBound = false;
        }
        audioService = null;
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        // Do not release AudioEngine here: it belongs to AudioService.
        super.onDestroy();
    }

    private void onDevicesChanged() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (isDestroyed()) {
                    return;
                }
                MicrophoneSource previous = selectedSource;
                refreshMicrophoneSources();
                if (audioRunning && previous != null
                        && previous.kind == MicrophoneSource.KIND_HEADSET
                        && (selectedSource == null || !selectedSource.available)) {
                    stopAudio();
                    showError(getString(R.string.headset_not_connected));
                }
            }
        });
    }

    private void refreshMicrophoneSources() {
        MicrophoneSource previous = selectedSource;
        sources.clear();
        sources.addAll(MicrophoneSource.load(this));
        selectedSource = null;
        if (previous != null) {
            for (MicrophoneSource candidate : sources) {
                if (previous.sameRoute(candidate)) {
                    selectedSource = candidate;
                    break;
                }
            }
        }
        if (selectedSource == null && !sources.isEmpty()) {
            selectedSource = sources.get(0);
        }
        updateMicrophoneButton();
    }

    private void updateMicrophoneButton() {
        if (selectedSource == null) {
            micButton.setText(R.string.microphone_internal);
            return;
        }
        micButton.setText(selectedSource.label);
        micButton.setContentDescription(getString(R.string.microphone_label) + ": "
                + selectedSource.label);
    }

    private void showMicrophonePicker() {
        if (sources.isEmpty()) {
            refreshMicrophoneSources();
        }
        PopupMenu popup = new PopupMenu(this, micButton);
        for (int i = 0; i < sources.size(); i++) {
            MicrophoneSource source = sources.get(i);
            popup.getMenu().add(0, i, i, source.label);
        }
        popup.setOnMenuItemClickListener(new PopupMenu.OnMenuItemClickListener() {
            @Override
            public boolean onMenuItemClick(MenuItem item) {
                selectMicrophone(item.getItemId());
                return true;
            }
        });
        popup.show();
    }

    private void selectMicrophone(int index) {
        if (index < 0 || index >= sources.size()) {
            return;
        }
        MicrophoneSource next = sources.get(index);
        if (!next.available) {
            Toast.makeText(this, R.string.headset_not_connected, Toast.LENGTH_LONG).show();
            return;
        }
        selectedSource = next;
        updateMicrophoneButton();
        if (isAudioRunning()) {
            restartAudio();
        }
    }

    private void chooseMedia() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("audio/*");
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, false);
        try {
            startActivityForResult(intent, REQUEST_MEDIA);
        } catch (android.content.ActivityNotFoundException error) {
            Toast.makeText(this, "Nenhum seletor de áudio encontrado", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_MEDIA || resultCode != RESULT_OK || data == null
                || data.getData() == null) {
            return;
        }
        mediaUri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(mediaUri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignored) {
            // The grant remains valid for this activity session on some providers.
        }
        updateMediaLabel();
        if (isAudioRunning()) {
            restartAudio();
        }
    }

    private void clearMedia() {
        mediaUri = null;
        updateMediaLabel();
        if (isAudioRunning()) {
            restartAudio();
        }
    }

    private void updateMediaLabel() {
        if (mediaUri == null) {
            mediaLabel.setText(R.string.no_media_description);
        } else {
            String name = mediaUri.getLastPathSegment();
            mediaLabel.setText(getString(R.string.media_selected) + "\n"
                    + (name == null ? mediaUri.toString() : name));
        }
    }

    private boolean isAudioRunning() {
        return audioRunning || (audioService != null && audioService.isRunning());
    }

    private void toggleAudio() {
        if (isAudioRunning() || pendingStart) {
            stopAudio();
            return;
        }
        List<String> permissions = new ArrayList<>();
        if (!hasRecordAudioPermission()) {
            permissions.add(Manifest.permission.RECORD_AUDIO);
        }
        if (Build.VERSION.SDK_INT >= 31 && selectedSource != null
                && selectedSource.kind == MicrophoneSource.KIND_HEADSET
                && checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                != PackageManager.PERMISSION_GRANTED) {
            permissions.add(Manifest.permission.BLUETOOTH_CONNECT);
        }
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
            // Notifications are optional for the service to run, but asking here
            // keeps the ongoing foreground-service notification visible.
            permissions.add(Manifest.permission.POST_NOTIFICATIONS);
        }
        if (!permissions.isEmpty()) {
            pendingStart = true;
            updateStartButton();
            requestPermissions(permissions.toArray(new String[0]), REQUEST_MICROPHONE);
            return;
        }
        startAudio();
    }

    private boolean hasRecordAudioPermission() {
        return checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
    }

    private boolean hasRequiredPermissions() {
        if (!hasRecordAudioPermission()) {
            return false;
        }
        return Build.VERSION.SDK_INT < 31 || selectedSource == null
                || selectedSource.kind != MicrophoneSource.KIND_HEADSET
                || checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                == PackageManager.PERMISSION_GRANTED;
    }

    private void startAudio() {
        if (selectedSource == null || !selectedSource.available) {
            Toast.makeText(this, R.string.headset_not_connected, Toast.LENGTH_LONG).show();
            return;
        }
        pendingStart = true;
        updateStartButton();
        try {
            if (audioService != null && audioService.isRunning()) {
                audioService.startAudio(selectedSource, mediaUri, outputGain, delayMs);
            } else {
                // A bound-only service is not enough for a foreground start.
                // Always use an explicit start intent for the first start.
                sendStartIntent();
            }
        } catch (Exception error) {
            pendingStart = false;
            showError(error.getMessage() == null
                    ? getString(R.string.audio_error) : error.getMessage());
        }
        updateStartButton();
    }

    private void sendStartIntent() {
        Intent intent = new Intent(this, AudioService.class)
                .setAction(AudioService.ACTION_START)
                .putExtra(AudioService.EXTRA_SOURCE_KIND, selectedSource.kind)
                .putExtra(AudioService.EXTRA_DEVICE_ID, selectedSource.deviceId)
                .putExtra(AudioService.EXTRA_MEDIA_URI,
                        mediaUri == null ? null : mediaUri.toString())
                .putExtra(AudioService.EXTRA_GAIN, outputGain)
                .putExtra(AudioService.EXTRA_DELAY_MS, delayMs);
        if (Build.VERSION.SDK_INT >= 26) {
            startForegroundService(intent);
        } else {
            startService(intent);
        }
    }

    private void restartAudio() {
        pendingStart = true;
        try {
            if (audioService != null && audioService.isRunning()) {
                audioService.startAudio(selectedSource, mediaUri, outputGain, delayMs);
            } else {
                sendStartIntent();
            }
        } catch (Exception error) {
            pendingStart = false;
            showError(error.getMessage() == null
                    ? getString(R.string.audio_error) : error.getMessage());
        }
        updateStartButton();
    }

    private void stopAudio() {
        pendingStart = false;
        if (audioService != null) {
            audioService.stopAudio();
        } else {
            stopService(new Intent(this, AudioService.class));
        }
        audioRunning = false;
        updateStartButton();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode != REQUEST_MICROPHONE) {
            return;
        }
        if (hasRequiredPermissions()) {
            if (pendingStart) {
                startAudio();
            }
        } else {
            pendingStart = false;
            Toast.makeText(this, R.string.permission_needed, Toast.LENGTH_LONG).show();
        }
        updateStartButton();
    }

    private void applyCalibration() {
        outputGain = gainSeekBar.getProgress() / 100.0f;
        delayMs = delaySeekBar.getProgress();
        updateCalibrationLabels();
        if (audioService != null) {
            audioService.setCalibration(outputGain, delayMs);
        }
    }

    private void updateCalibrationLabels() {
        if (gainValueText != null) {
            gainValueText.setText(getString(R.string.gain_value, gainSeekBar.getProgress()));
        }
        if (delayValueText != null) {
            delayValueText.setText(getString(R.string.delay_value, delaySeekBar.getProgress()));
        }
    }

    private void updateStartButton() {
        if (startButton != null) {
            startButton.setText(audioRunning ? R.string.stop
                    : pendingStart ? R.string.starting : R.string.start);
        }
    }

    private void updateVerificationText() {
        if (verificationText == null) {
            return;
        }
        verificationText.setText(audioService == null
                ? getString(R.string.verification_waiting)
                : audioService.getVerificationStatus());
    }

    private void updateBackend() {
        if (backendText == null) {
            return;
        }
        if (audioService != null) {
            lastBackend = audioService.getBackend();
            lastDetail = audioService.getBackendDetail();
        }
        backendText.setText(lastBackend);
        backendText.setContentDescription(lastDetail);
    }

    private void showError(String message) {
        String text = message == null || message.length() == 0
                ? getString(R.string.audio_error) : message;
        statusText.setText(text);
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }
}
