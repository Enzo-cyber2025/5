package com.enzo.reversewave;

import android.Manifest;
import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.MenuItem;
import android.view.View;
import android.widget.Button;
import android.widget.PopupMenu;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;

public final class MainActivity extends Activity {
    private static final int REQUEST_MICROPHONE = 10;
    private static final int REQUEST_MEDIA = 20;

    private AudioEngine engine;
    private final List<MicrophoneSource> sources = new ArrayList<>();
    private MicrophoneSource selectedSource;
    private Uri mediaUri;
    private boolean pendingStart;
    private boolean mediaPickerOpen;
    private AudioManager audioManager;

    private final AudioDeviceCallback deviceCallback =
            new AudioDeviceCallback() {
                @Override
                public void onAudioDevicesAdded(AudioDeviceInfo[] devices) {
                    onDevicesChanged();
                }

                @Override
                public void onAudioDevicesRemoved(AudioDeviceInfo[] devices) {
                    onDevicesChanged();
                }
            };

    private Button micButton;
    private Button mediaButton;
    private Button clearMediaButton;
    private Button startButton;
    private TextView statusText;
    private TextView backendText;
    private TextView mediaLabel;
    private WaveformView waveformView;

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
        waveformView = findViewById(R.id.waveformView);
        audioManager = (AudioManager) getSystemService(AUDIO_SERVICE);

        engine = new AudioEngine(getApplicationContext(), new AudioEngine.Listener() {
            @Override
            public void onStatus(final String status) {
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (!isDestroyed()) {
                            statusText.setText(status);
                            updateStartButton();
                            updateBackend();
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
                            showError(error);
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
        });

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
    }

    @Override
    protected void onResume() {
        super.onResume();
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
        if (audioManager != null) {
            try {
                audioManager.unregisterAudioDeviceCallback(deviceCallback);
            } catch (Exception ignored) {
            }
        }
        super.onPause();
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
                if (engine.isRunning() && previous != null
                        && previous.kind == MicrophoneSource.KIND_HEADSET
                        && (selectedSource == null
                        || selectedSource.kind != MicrophoneSource.KIND_HEADSET)) {
                    engine.stop();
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
        if (engine.isRunning()) {
            restartAudio();
        }
    }

    private void chooseMedia() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("audio/*");
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, false);
        try {
            mediaPickerOpen = true;
            startActivityForResult(intent, REQUEST_MEDIA);
        } catch (ActivityNotFoundException error) {
            mediaPickerOpen = false;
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
        if (engine.isRunning()) {
            restartAudio();
        }
    }

    private void clearMedia() {
        mediaUri = null;
        updateMediaLabel();
        if (engine.isRunning()) {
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

    private void toggleAudio() {
        if (engine.isRunning()) {
            engine.stop();
            updateStartButton();
            return;
        }
        List<String> permissions = new ArrayList<>();
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                != PackageManager.PERMISSION_GRANTED) {
            permissions.add(Manifest.permission.RECORD_AUDIO);
        }
        if (Build.VERSION.SDK_INT >= 31
                && checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                != PackageManager.PERMISSION_GRANTED) {
            permissions.add(Manifest.permission.BLUETOOTH_CONNECT);
        }
        if (!permissions.isEmpty()) {
            pendingStart = true;
            requestPermissions(permissions.toArray(new String[0]), REQUEST_MICROPHONE);
            return;
        }
        startAudio();
    }

    private void startAudio() {
        if (selectedSource == null || !selectedSource.available) {
            Toast.makeText(this, R.string.headset_not_connected, Toast.LENGTH_LONG).show();
            return;
        }
        try {
            engine.start(selectedSource, mediaUri);
            pendingStart = false;
            updateStartButton();
            updateBackend();
        } catch (Exception error) {
            pendingStart = false;
            showError(error.getMessage() == null ? getString(R.string.audio_error) : error.getMessage());
            updateStartButton();
        }
    }

    private void restartAudio() {
        try {
            engine.stop();
            engine.start(selectedSource, mediaUri);
            updateStartButton();
            updateBackend();
        } catch (Exception error) {
            showError(error.getMessage() == null ? getString(R.string.audio_error) : error.getMessage());
            updateStartButton();
        }
    }

    private void stopAudio() {
        if (engine != null) {
            engine.stop();
            updateStartButton();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode != REQUEST_MICROPHONE) {
            return;
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED) {
            if (pendingStart) {
                startAudio();
            }
        } else {
            pendingStart = false;
            Toast.makeText(this, R.string.permission_needed, Toast.LENGTH_LONG).show();
        }
    }

    private void updateStartButton() {
        if (startButton != null) {
            startButton.setText(engine != null && engine.isRunning() ? R.string.stop : R.string.start);
        }
    }

    private void updateBackend() {
        if (backendText == null || engine == null) {
            return;
        }
        String backend = engine.getBackend();
        backendText.setText(backend);
        backendText.setContentDescription(engine.getBackendDetail());
    }

    private void showError(String message) {
        String text = message == null || message.length() == 0
                ? getString(R.string.audio_error) : message;
        statusText.setText(text);
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    @Override
    protected void onStop() {
        if (!mediaPickerOpen) {
            stopAudio();
        }
        mediaPickerOpen = false;
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (engine != null) {
            engine.release();
        }
        super.onDestroy();
    }
}
