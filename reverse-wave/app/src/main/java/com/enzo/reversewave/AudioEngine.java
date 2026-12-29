package com.enzo.reversewave;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFocusRequest;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.AudioTrack;
import android.media.MediaPlayer;
import android.media.MediaRecorder;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import java.lang.reflect.Method;
import java.util.Arrays;
import java.util.List;

/**
 * Captures mono PCM16, inverts it on the audio thread, and writes a stereo stream.
 * MediaPlayer uses the same MEDIA usage, so Android mixes it with this stream.
 */
public final class AudioEngine {
    public interface Listener {
        void onStatus(String status);
        void onError(String error);
        void onWaveform(short[] samples, int count);
    }

    private final Context context;
    private final AudioManager audioManager;
    private final Listener listener;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private volatile boolean running;
    private Thread audioThread;
    private AudioRecord audioRecord;
    private AudioTrack audioTrack;
    private MediaPlayer mediaPlayer;
    private WaveProcessor processor;
    private Uri mediaUri;
    private MicrophoneSource source;

    private int sampleRate;
    private int framesPerBlock;
    private short[] inputBuffer;
    private short[] invertedBuffer;
    private short[] outputBuffer;

    private AudioFocusRequest focusRequest;
    private boolean communicationDeviceChanged;
    private AudioDeviceInfo previousCommunicationDevice;
    private boolean audioModeChanged;
    private boolean bluetoothScoStarted;
    private int previousAudioMode = AudioManager.MODE_NORMAL;
    private String lastBackend = "CPU";
    private String lastDetail = "Processamento na CPU";

    private final AudioManager.OnAudioFocusChangeListener focusChangeListener =
            new AudioManager.OnAudioFocusChangeListener() {
                @Override
                public void onAudioFocusChange(final int focusChange) {
                    if (focusChange == AudioManager.AUDIOFOCUS_LOSS
                            || focusChange == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                        mainHandler.post(new Runnable() {
                            @Override
                            public void run() {
                                if (running) {
                                    stop();
                                    listener.onError("O foco de áudio foi perdido. Toque em Iniciar novamente.");
                                }
                            }
                        });
                    }
                }
            };

    public AudioEngine(Context context, Listener listener) {
        this.context = context.getApplicationContext();
        this.audioManager = (AudioManager) this.context.getSystemService(Context.AUDIO_SERVICE);
        this.listener = listener;
    }

    public synchronized boolean isRunning() {
        return running;
    }

    public synchronized String getBackend() {
        return processor == null ? lastBackend : processor.getBackend();
    }

    public synchronized String getBackendDetail() {
        return processor == null ? lastDetail : processor.getDetail();
    }

    public synchronized int getSampleRate() {
        return sampleRate;
    }

    public synchronized void start(MicrophoneSource selectedSource, Uri selectedMedia)
            throws Exception {
        if (running) {
            return;
        }
        if (selectedSource == null || !selectedSource.available) {
            throw new IllegalArgumentException("Selecione um microfone disponível");
        }
        if (audioManager == null) {
            throw new IllegalStateException("AudioManager indisponível");
        }

        source = selectedSource;
        mediaUri = selectedMedia;
        try {
            requestAudioFocus();
            configureInputRoute(selectedSource);
            initializeAudio();
            running = true;
            audioThread = new Thread(new Runnable() {
                @Override
                public void run() {
                    audioLoop();
                }
            }, "onda-reversa-audio");
            audioThread.start();
            startMediaIfNeeded();
            lastBackend = processor.getBackend();
            lastDetail = processor.getDetail();
            listener.onStatus("Capturando " + selectedSource.label + " · "
                    + lastBackend + (mediaUri == null ? " · sem mídia" : " · com mídia"));
        } catch (Exception error) {
            stop();
            throw error;
        }
    }

    private void initializeAudio() throws Exception {
        int outputRate = readOutputSampleRate();
        int[] candidates = outputRate > 0
                ? new int[]{outputRate, 48000, 44100}
                : new int[]{48000, 44100};
        Exception lastError = null;
        for (int candidateRate : candidates) {
            try {
                createAudioRecord(candidateRate);
                lastError = null;
                break;
            } catch (Exception error) {
                lastError = error;
            }
        }
        if (audioRecord == null) {
            throw new IllegalStateException("Nenhuma taxa de áudio compatível", lastError);
        }

        int minimumTrack = AudioTrack.getMinBufferSize(sampleRate,
                AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        if (minimumTrack <= 0) {
            minimumTrack = framesPerBlock * 4;
        }
        int trackBytes = Math.max(minimumTrack, framesPerBlock * 4);
        AudioFormat trackFormat = new AudioFormat.Builder()
                .setSampleRate(sampleRate)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .build();
        audioTrack = createAudioTrack(trackFormat, trackBytes);
        if (audioTrack.getState() != AudioTrack.STATE_INITIALIZED) {
            throw new IllegalStateException("AudioTrack não foi inicializado");
        }

        inputBuffer = new short[framesPerBlock];
        invertedBuffer = new short[framesPerBlock];
        outputBuffer = new short[framesPerBlock * 2];
        processor = new WaveProcessor(context, framesPerBlock);
        lastBackend = processor.getBackend();
        lastDetail = processor.getDetail();

        audioTrack.play();
        audioRecord.startRecording();
    }

    private AudioTrack createAudioTrack(AudioFormat format, int bufferBytes) {
        if (Build.VERSION.SDK_INT >= 23) {
            try {
                AudioTrack candidate = new AudioTrack.Builder()
                        .setAudioAttributes(mediaAttributes())
                        .setAudioFormat(format)
                        .setBufferSizeInBytes(bufferBytes)
                        .setSessionId(audioManager.generateAudioSessionId())
                        .setTransferMode(AudioTrack.MODE_STREAM)
                        .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                        .build();
                if (candidate.getState() == AudioTrack.STATE_INITIALIZED) {
                    return candidate;
                }
                candidate.release();
            } catch (RuntimeException | LinkageError ignored) {
                // Use the compatible constructor below on devices without the
                // low-latency builder behavior.
            }
        }
        return new AudioTrack(mediaAttributes(), format, bufferBytes,
                AudioTrack.MODE_STREAM, audioManager.generateAudioSessionId());
    }

    private void createAudioRecord(int candidateRate) {
        int minimum = AudioRecord.getMinBufferSize(candidateRate,
                AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        if (minimum <= 0) {
            throw new IllegalArgumentException("Taxa de captura não suportada: " + candidateRate);
        }
        int blockFrames = Math.max(256, candidateRate / 50); // approximately 20 ms
        int recordBytes = Math.max(minimum, blockFrames * 2);
        AudioFormat format = new AudioFormat.Builder()
                .setSampleRate(candidateRate)
                .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .build();
        int audioSource = source.kind == MicrophoneSource.KIND_HEADSET
                ? MediaRecorder.AudioSource.VOICE_COMMUNICATION
                : MediaRecorder.AudioSource.MIC;
        AudioRecord.Builder builder = new AudioRecord.Builder()
                .setAudioSource(audioSource)
                .setAudioFormat(format)
                .setBufferSizeInBytes(recordBytes);
        AudioRecord candidate = builder.build();
        if (source.device != null) {
            boolean recordRouteSet = trySetPreferredDevice(candidate, source.device);
            if (!recordRouteSet && source.kind == MicrophoneSource.KIND_HEADSET) {
                candidate.release();
                throw new IllegalStateException("Não foi possível selecionar o microfone do fone");
            }
        }
        if (candidate.getState() != AudioRecord.STATE_INITIALIZED) {
            candidate.release();
            throw new IllegalStateException("AudioRecord não foi inicializado");
        }
        audioRecord = candidate;
        sampleRate = candidateRate;
        framesPerBlock = blockFrames;
    }

    private static boolean trySetPreferredDevice(AudioRecord record, AudioDeviceInfo device) {
        // AudioRecord.setPreferredDevice is available since API 23. Reflection
        // keeps the class verifier happy on releases with different APIs.
        try {
            Method method = AudioRecord.class.getMethod(
                    "setPreferredDevice", AudioDeviceInfo.class);
            Object result = method.invoke(record, device);
            return Boolean.TRUE.equals(result);
        } catch (Exception ignored) {
            return false;
        }
    }

    private int readOutputSampleRate() {
        try {
            String value = audioManager.getProperty(AudioManager.PROPERTY_OUTPUT_SAMPLE_RATE);
            return value == null ? 48000 : Integer.parseInt(value);
        } catch (Exception ignored) {
            return 48000;
        }
    }

    private AudioAttributes mediaAttributes() {
        return new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
    }

    private void requestAudioFocus() {
        if (Build.VERSION.SDK_INT >= 26) {
            focusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(mediaAttributes())
                    .setOnAudioFocusChangeListener(focusChangeListener)
                    .build();
            int result = audioManager.requestAudioFocus(focusRequest);
            if (result != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) {
                focusRequest = null;
                throw new IllegalStateException("O foco de áudio foi negado");
            }
        } else {
            int result = audioManager.requestAudioFocus(focusChangeListener,
                    AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN);
            if (result != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) {
                throw new IllegalStateException("O foco de áudio foi negado");
            }
        }
    }

    private void abandonAudioFocus() {
        if (audioManager == null) {
            focusRequest = null;
            return;
        }
        if (Build.VERSION.SDK_INT >= 26 && focusRequest != null) {
            audioManager.abandonAudioFocusRequest(focusRequest);
            focusRequest = null;
        } else if (Build.VERSION.SDK_INT < 26) {
            audioManager.abandonAudioFocus(focusChangeListener);
        }
    }

    private void configureInputRoute(MicrophoneSource selectedSource) {
        if (selectedSource.kind != MicrophoneSource.KIND_HEADSET) {
            return;
        }

        // A headset microphone often needs the communication audio path even
        // when the user selected it as the recording source. Keep the old mode
        // so stop() can restore the device owned by the system before us.
        try {
            previousAudioMode = audioManager.getMode();
            audioManager.setMode(AudioManager.MODE_IN_COMMUNICATION);
            audioModeChanged = true;
        } catch (Exception ignored) {
            // Default routing remains available when the platform denies it.
        }

        if (Build.VERSION.SDK_INT >= 31 && selectedSource.device != null) {
            AudioDeviceInfo sink = findCommunicationSink(selectedSource.device);
            if (sink != null && trySetCommunicationDevice(sink)) {
                // setCommunicationDevice selects an output/sink. The matching
                // input is selected separately by AudioRecord.setPreferredDevice.
                return;
            }
        }

        // Legacy fallback for Bluetooth headsets when the API 31+ communication
        // route is unavailable or rejected. It is undone in restoreInputRoute().
        if (selectedSource.device != null
                && isBluetoothHeadset(selectedSource.device)) {
            try {
                audioManager.startBluetoothSco();
                bluetoothScoStarted = true;
            } catch (Exception ignored) {
                // setPreferredDevice can still select an already-active SCO route.
            }
        }
    }

    private boolean trySetCommunicationDevice(AudioDeviceInfo sink) {
        try {
            Method getCommunication = AudioManager.class.getMethod("getCommunicationDevice");
            previousCommunicationDevice = (AudioDeviceInfo) getCommunication.invoke(audioManager);
            Method setCommunication = AudioManager.class.getMethod(
                    "setCommunicationDevice", AudioDeviceInfo.class);
            Object result = setCommunication.invoke(audioManager, sink);
            communicationDeviceChanged = Boolean.TRUE.equals(result);
            if (!communicationDeviceChanged) {
                previousCommunicationDevice = null;
            }
            return communicationDeviceChanged;
        } catch (Exception ignored) {
            communicationDeviceChanged = false;
            previousCommunicationDevice = null;
            return false;
        }
    }

    private AudioDeviceInfo findCommunicationSink(AudioDeviceInfo input) {
        try {
            Method getAvailable = AudioManager.class.getMethod(
                    "getAvailableCommunicationDevices");
            Object value = getAvailable.invoke(audioManager);
            if (!(value instanceof List)) {
                return null;
            }
            AudioDeviceInfo fallback = null;
            for (Object item : (List<?>) value) {
                if (!(item instanceof AudioDeviceInfo)) {
                    continue;
                }
                AudioDeviceInfo candidate = (AudioDeviceInfo) item;
                if (!candidate.isSink() || !MicrophoneSource.isHeadset(candidate)) {
                    continue;
                }
                if (samePhysicalDevice(input, candidate)) {
                    return candidate;
                }
                if (fallback == null && compatibleHeadset(input, candidate)) {
                    fallback = candidate;
                }
            }
            return fallback;
        } catch (Exception ignored) {
            return null;
        }
    }

    private static boolean samePhysicalDevice(AudioDeviceInfo input,
            AudioDeviceInfo output) {
        String inputAddress = audioAddress(input);
        String outputAddress = audioAddress(output);
        if (inputAddress != null && outputAddress != null) {
            return inputAddress.equalsIgnoreCase(outputAddress);
        }
        String inputName = productName(input);
        String outputName = productName(output);
        return inputName != null && outputName != null
                && inputName.equalsIgnoreCase(outputName)
                && compatibleHeadset(input, output);
    }

    private static boolean compatibleHeadset(AudioDeviceInfo input,
            AudioDeviceInfo output) {
        if (!MicrophoneSource.isHeadset(input) || !MicrophoneSource.isHeadset(output)) {
            return false;
        }
        if (input.getType() == output.getType()) {
            return true;
        }
        // Classic SCO and LE Audio can expose different type codes for the two
        // sides of the same headset.
        if (isBluetoothHeadset(input) && isBluetoothHeadset(output)) {
            return true;
        }
        return isWiredHeadset(input) && isWiredHeadset(output);
    }

    private static boolean isWiredHeadset(AudioDeviceInfo device) {
        return device.getType() == AudioDeviceInfo.TYPE_WIRED_HEADSET
                || device.getType() == AudioDeviceInfo.TYPE_WIRED_HEADPHONES
                || device.getType() == AudioDeviceInfo.TYPE_USB_HEADSET;
    }

    private static boolean isBluetoothHeadset(AudioDeviceInfo device) {
        return device.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                || device.getType() == AudioDeviceInfo.TYPE_BLE_HEADSET;
    }

    private static String audioAddress(AudioDeviceInfo device) {
        // getAddress was added in API 28; reflection keeps the API 23 fallback
        // from resolving a method that is absent on older devices.
        try {
            Method method = AudioDeviceInfo.class.getMethod("getAddress");
            Object value = method.invoke(device);
            return value instanceof String ? (String) value : null;
        } catch (Exception ignored) {
            return null;
        }
    }

    private static String productName(AudioDeviceInfo device) {
        try {
            CharSequence value = device.getProductName();
            return value == null || value.length() == 0 ? null : value.toString();
        } catch (SecurityException ignored) {
            return null;
        }
    }

    private void restoreInputRoute() {
        if (communicationDeviceChanged) {
            try {
                if (previousCommunicationDevice == null) {
                    Method clearCommunication = AudioManager.class.getMethod("clearCommunicationDevice");
                    clearCommunication.invoke(audioManager);
                } else {
                    Method setCommunication = AudioManager.class.getMethod(
                            "setCommunicationDevice", AudioDeviceInfo.class);
                    setCommunication.invoke(audioManager, previousCommunicationDevice);
                }
            } catch (Exception ignored) {
                // Do not keep a route change if the system rejects restoration.
            }
            communicationDeviceChanged = false;
            previousCommunicationDevice = null;
        }
        if (bluetoothScoStarted) {
            try {
                audioManager.stopBluetoothSco();
            } catch (Exception ignored) {
            }
            bluetoothScoStarted = false;
        }
        if (audioModeChanged) {
            try {
                audioManager.setMode(previousAudioMode);
            } catch (Exception ignored) {
                // Nothing else to restore.
            }
            audioModeChanged = false;
        }
    }

    private void startMediaIfNeeded() {
        if (mediaUri == null) {
            return;
        }
        try {
            mediaPlayer = new MediaPlayer();
            mediaPlayer.setAudioAttributes(mediaAttributes());
            mediaPlayer.setDataSource(context, mediaUri);
            mediaPlayer.setLooping(true);
            mediaPlayer.setOnPreparedListener(new MediaPlayer.OnPreparedListener() {
                @Override
                public void onPrepared(MediaPlayer player) {
                    if (running && mediaPlayer == player) {
                        player.start();
                    }
                }
            });
            mediaPlayer.setOnErrorListener(new MediaPlayer.OnErrorListener() {
                @Override
                public boolean onError(MediaPlayer player, int what, int extra) {
                    listener.onError("A mídia não pôde ser reproduzida; o microfone continua ativo.");
                    return true;
                }
            });
            mediaPlayer.prepareAsync();
        } catch (Exception error) {
            listener.onError("A mídia não pôde ser reproduzida; o microfone continua ativo.");
        }
    }

    private void audioLoop() {
        long lastWaveformUpdate = 0;
        try {
            while (running) {
                int read = audioRecord.read(inputBuffer, 0, framesPerBlock);
                if (read < 0) {
                    throw new IllegalStateException("AudioRecord.read falhou: " + read);
                }
                if (read == 0) {
                    continue;
                }
                processor.process(inputBuffer, invertedBuffer, read);
                for (int i = 0; i < read; i++) {
                    short sample = invertedBuffer[i];
                    outputBuffer[i * 2] = sample;
                    outputBuffer[i * 2 + 1] = sample;
                }
                writeOutput(read);

                long now = System.currentTimeMillis();
                if (now - lastWaveformUpdate >= 80) {
                    lastWaveformUpdate = now;
                    short[] snapshot = Arrays.copyOf(invertedBuffer, read);
                    listener.onWaveform(snapshot, read);
                }
            }
        } catch (Throwable error) {
            if (running) {
                running = false;
                final String message = error.getMessage() == null
                        ? "O fluxo de áudio foi interrompido" : error.getMessage();
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        stop();
                        listener.onError(message);
                    }
                });
            }
        }
    }

    private void writeOutput(int frames) {
        int offset = 0;
        int total = frames * 2;
        while (running && offset < total) {
            int written = audioTrack.write(outputBuffer, offset, total - offset);
            if (written < 0) {
                throw new IllegalStateException("AudioTrack.write falhou: " + written);
            }
            if (written > 0) {
                offset += written;
            }
        }
    }

    public synchronized void stop() {
        boolean wasActive = running || audioRecord != null || audioTrack != null || mediaPlayer != null;
        running = false;
        Thread thread = audioThread;
        audioThread = null;

        if (audioRecord != null) {
            try {
                audioRecord.stop();
            } catch (IllegalStateException ignored) {
            }
        }
        if (audioTrack != null) {
            try {
                audioTrack.stop();
            } catch (IllegalStateException ignored) {
            }
        }
        if (thread != null && thread != Thread.currentThread()) {
            try {
                thread.join(500);
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
            }
        }

        releaseMedia();
        if (audioRecord != null) {
            audioRecord.release();
            audioRecord = null;
        }
        if (audioTrack != null) {
            audioTrack.release();
            audioTrack = null;
        }
        if (processor != null) {
            lastBackend = processor.getBackend();
            lastDetail = processor.getDetail();
            processor.close();
            processor = null;
        }
        inputBuffer = null;
        invertedBuffer = null;
        outputBuffer = null;
        restoreInputRoute();
        abandonAudioFocus();
        if (wasActive) {
            listener.onStatus("Parado");
        }
    }

    private void releaseMedia() {
        if (mediaPlayer == null) {
            return;
        }
        try {
            if (mediaPlayer.isPlaying()) {
                mediaPlayer.stop();
            }
        } catch (IllegalStateException ignored) {
        }
        mediaPlayer.release();
        mediaPlayer = null;
    }

    public synchronized void release() {
        stop();
    }
}
