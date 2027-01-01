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
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.AudioEffect;
import android.media.audiofx.AutomaticGainControl;
import android.media.audiofx.NoiseSuppressor;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Captures mono PCM16, inverts it on the audio thread, applies calibrated
 * delay/gain, and writes a mono stream. The media player remains a separate
 * media stream so Android can mix it with this stream.
 */
public final class AudioEngine {
    public static final float DEFAULT_OUTPUT_GAIN = 0.5f;
    public static final int DEFAULT_DELAY_MS = 0;
    /** Diagnostic build: never play the captured microphone back. */
    public static final boolean MICROPHONE_OUTPUT_MUTED = true;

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
    private DigitalWaveVerifier verifier;
    private Uri mediaUri;
    private MicrophoneSource source;
    private DelayLine delayLine;

    private int sampleRate;
    private int framesPerBlock;
    private short[] inputBuffer;
    private short[] invertedBuffer;
    private short[] delayedBuffer;
    private short[] outputBuffer;

    private volatile float outputGain = DEFAULT_OUTPUT_GAIN;
    private volatile int delayMs = DEFAULT_DELAY_MS;
    private String captureDetail = "Captura a configurar";

    private AutomaticGainControl automaticGainControl;
    private NoiseSuppressor noiseSuppressor;
    private AcousticEchoCanceler acousticEchoCanceler;

    private AudioFocusRequest focusRequest;
    private boolean audioFocusRequested;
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
        String detail = processor == null ? lastDetail : processor.getDetail();
        return detail + " · " + captureDetail;
    }

    public synchronized int getSampleRate() {
        return sampleRate;
    }

    public synchronized float getOutputGain() {
        return outputGain;
    }

    public synchronized int getDelayMs() {
        return delayMs;
    }

    public synchronized String getVerificationStatus() {
        if (verifier == null) {
            return "Verificação digital PCM: aguardando captura · não comprova 2 GHz/cancelamento · microfone MUTED";
        }
        String status = verifier.getStatus();
        return running ? status : "Parado · " + status;
    }

    /** Changes calibration without restarting the audio thread. */
    public synchronized void setCalibration(float gain, int requestedDelayMs) {
        if (Float.isNaN(gain)) {
            gain = DEFAULT_OUTPUT_GAIN;
        }
        outputGain = Math.max(0, Math.min(1, gain));
        delayMs = Math.max(0, Math.min(DelayLine.MAX_DELAY_MS, requestedDelayMs));
        if (delayLine != null) {
            delayLine.setDelayMs(delayMs);
        }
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
            if (mediaUri != null || !MICROPHONE_OUTPUT_MUTED) {
                requestAudioFocus();
            }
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
                    + lastBackend + (mediaUri == null ? " · sem mídia" : " · com mídia")
                    + " · diagnóstico digital · microfone MUTED");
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

        // This diagnostic build never opens a playback track for the microphone.
        // MediaPlayer remains independent when the user explicitly selects media.
        audioTrack = null;
        if (!MICROPHONE_OUTPUT_MUTED) {
            int minimumTrack = AudioTrack.getMinBufferSize(sampleRate,
                    AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT);
            if (minimumTrack <= 0) {
                minimumTrack = framesPerBlock * 2;
            }
            int trackBytes = Math.max(minimumTrack, framesPerBlock * 2);
            AudioFormat trackFormat = new AudioFormat.Builder()
                    .setSampleRate(sampleRate)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .build();
            audioTrack = createAudioTrack(trackFormat, trackBytes);
            if (audioTrack.getState() != AudioTrack.STATE_INITIALIZED) {
                throw new IllegalStateException("AudioTrack não foi inicializado");
            }
        }

        inputBuffer = new short[framesPerBlock];
        invertedBuffer = new short[framesPerBlock];
        delayedBuffer = new short[framesPerBlock];
        outputBuffer = new short[framesPerBlock];
        processor = new WaveProcessor(context, framesPerBlock);
        verifier = new DigitalWaveVerifier();
        delayLine = new DelayLine(sampleRate);
        delayLine.setDelayMs(delayMs);
        delayLine.reset();
        lastBackend = processor.getBackend();
        lastDetail = processor.getDetail();

        if (audioTrack != null) {
            audioTrack.play();
        }
        audioRecord.startRecording();
    }

    private AudioTrack createAudioTrack(AudioFormat format, int bufferBytes) {
        if (Build.VERSION.SDK_INT >= 23) {
            try {
                AudioTrack candidate = new AudioTrack.Builder()
                        .setAudioAttributes(outputAttributes())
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
        return new AudioTrack(outputAttributes(), format, bufferBytes,
                AudioTrack.MODE_STREAM, audioManager.generateAudioSessionId());
    }

    private void createAudioRecord(int candidateRate) throws Exception {
        int minimum = AudioRecord.getMinBufferSize(candidateRate,
                AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        if (minimum <= 0) {
            throw new IllegalArgumentException("Taxa de captura não suportada: " + candidateRate);
        }
        // One digital verification block per approximately 0.5 ms of audio.
        // At 48 kHz this is exactly 24 frames; other rates are rounded.
        int blockFrames = DigitalWaveVerifier.framesForInterval(candidateRate);
        int recordBytes = Math.max(minimum, blockFrames * 2);
        AudioFormat format = new AudioFormat.Builder()
                .setSampleRate(candidateRate)
                .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .build();

        Exception lastError = null;
        for (int audioSource : recordingSourceCandidates()) {
            AudioRecord candidate = null;
            try {
                AudioRecord.Builder builder = new AudioRecord.Builder()
                        .setAudioSource(audioSource)
                        .setAudioFormat(format)
                        .setBufferSizeInBytes(recordBytes);
                candidate = builder.build();
                if (candidate.getState() != AudioRecord.STATE_INITIALIZED) {
                    throw new IllegalStateException("AudioRecord não foi inicializado");
                }
                if (source.device != null) {
                    boolean recordRouteSet = trySetPreferredDevice(candidate, source.device);
                    if (!recordRouteSet && source.kind == MicrophoneSource.KIND_HEADSET) {
                        throw new IllegalStateException("Não foi possível selecionar o microfone do fone");
                    }
                }

                releaseAudioEffects();
                audioRecord = candidate;
                sampleRate = candidateRate;
                framesPerBlock = blockFrames;
                configureAudioEffects(candidate.getAudioSessionId(), audioSource);
                captureDetail = captureDetail(audioSource);
                return;
            } catch (Exception error) {
                lastError = error;
                releaseAudioEffects();
                if (audioRecord == candidate) {
                    audioRecord = null;
                }
                if (candidate != null) {
                    try {
                        candidate.release();
                    } catch (RuntimeException ignored) {
                    }
                }
            }
        }
        throw new IllegalStateException("Nenhum preset de microfone compatível", lastError);
    }

    private int[] recordingSourceCandidates() {
        List<Integer> candidates = new ArrayList<>();
        if (isUnprocessedSupported()) {
            candidates.add(MediaRecorder.AudioSource.UNPROCESSED);
        }
        if (source.kind == MicrophoneSource.KIND_HEADSET) {
            // Communication is useful for Bluetooth routing and can provide
            // AEC. AGC and noise suppression are explicitly disabled below.
            candidates.add(MediaRecorder.AudioSource.VOICE_COMMUNICATION);
            if (Build.VERSION.SDK_INT >= 24) {
                candidates.add(MediaRecorder.AudioSource.VOICE_PERFORMANCE);
            }
        } else {
            // Unlike UNPROCESSED, VOICE_RECOGNITION has a platform contract
            // requiring AGC and noise suppression to be disabled by default.
            candidates.add(MediaRecorder.AudioSource.VOICE_RECOGNITION);
            if (Build.VERSION.SDK_INT >= 24) {
                candidates.add(MediaRecorder.AudioSource.VOICE_PERFORMANCE);
            }
        }
        candidates.add(MediaRecorder.AudioSource.MIC);
        int[] result = new int[candidates.size()];
        for (int i = 0; i < candidates.size(); i++) {
            result[i] = candidates.get(i);
        }
        return result;
    }

    private boolean isUnprocessedSupported() {
        if (Build.VERSION.SDK_INT < 24) {
            return false;
        }
        try {
            // UNPROCESSED silently behaves like DEFAULT on some devices. Do
            // not mistake that fallback for a raw capture.
            return audioManager.getProperty(
                    AudioManager.PROPERTY_SUPPORT_AUDIO_SOURCE_UNPROCESSED) != null;
        } catch (RuntimeException ignored) {
            return false;
        }
    }

    private String captureDetail(int audioSource) {
        switch (audioSource) {
            case MediaRecorder.AudioSource.UNPROCESSED:
                return "captura raw";
            case MediaRecorder.AudioSource.VOICE_RECOGNITION:
                return "captura de voz; AGC/NS desligados quando suportados";
            case MediaRecorder.AudioSource.VOICE_COMMUNICATION:
                return "captura de comunicação; AEC quando suportado";
            case MediaRecorder.AudioSource.VOICE_PERFORMANCE:
                return "captura de baixa latência";
            default:
                return "captura MIC; AGC/NS desligados quando suportados";
        }
    }

    private void configureAudioEffects(int sessionId, int audioSource) {
        // A raw stream must not be given processing effects. On other presets,
        // disable gain/noise processing when the device exposes those effects.
        if (audioSource == MediaRecorder.AudioSource.UNPROCESSED) {
            return;
        }
        try {
            automaticGainControl = AutomaticGainControl.create(sessionId);
            if (automaticGainControl != null) {
                automaticGainControl.setEnabled(false);
                if (automaticGainControl.getEnabled()) {
                    automaticGainControl.release();
                    automaticGainControl = null;
                }
            }
        } catch (RuntimeException | LinkageError ignored) {
            releaseAutomaticGainControl();
        }
        try {
            noiseSuppressor = NoiseSuppressor.create(sessionId);
            if (noiseSuppressor != null) {
                noiseSuppressor.setEnabled(false);
                if (noiseSuppressor.getEnabled()) {
                    noiseSuppressor.release();
                    noiseSuppressor = null;
                }
            }
        } catch (RuntimeException | LinkageError ignored) {
            releaseNoiseSuppressor();
        }
        if (audioSource == MediaRecorder.AudioSource.VOICE_COMMUNICATION) {
            try {
                acousticEchoCanceler = AcousticEchoCanceler.create(sessionId);
                if (acousticEchoCanceler == null || !AcousticEchoCanceler.isAvailable()) {
                    releaseAcousticEchoCanceler();
                } else {
                    int result = acousticEchoCanceler.setEnabled(true);
                    if (result != AudioEffect.SUCCESS || !acousticEchoCanceler.getEnabled()) {
                        releaseAcousticEchoCanceler();
                    }
                }
            } catch (RuntimeException | LinkageError ignored) {
                releaseAcousticEchoCanceler();
            }
        }
    }

    private void releaseAutomaticGainControl() {
        if (automaticGainControl != null) {
            try {
                automaticGainControl.release();
            } catch (RuntimeException ignored) {
            }
            automaticGainControl = null;
        }
    }

    private void releaseNoiseSuppressor() {
        if (noiseSuppressor != null) {
            try {
                noiseSuppressor.release();
            } catch (RuntimeException ignored) {
            }
            noiseSuppressor = null;
        }
    }

    private void releaseAcousticEchoCanceler() {
        if (acousticEchoCanceler != null) {
            try {
                acousticEchoCanceler.release();
            } catch (RuntimeException ignored) {
            }
            acousticEchoCanceler = null;
        }
    }

    private void releaseAudioEffects() {
        releaseAutomaticGainControl();
        releaseNoiseSuppressor();
        releaseAcousticEchoCanceler();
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

    private AudioAttributes outputAttributes() {
        return new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                .build();
    }

    private void requestAudioFocus() {
        audioFocusRequested = false;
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
        audioFocusRequested = true;
    }

    private void abandonAudioFocus() {
        if (!audioFocusRequested) {
            focusRequest = null;
            return;
        }
        if (audioManager != null) {
            if (Build.VERSION.SDK_INT >= 26 && focusRequest != null) {
                audioManager.abandonAudioFocusRequest(focusRequest);
            } else if (Build.VERSION.SDK_INT < 26) {
                audioManager.abandonAudioFocus(focusChangeListener);
            }
        }
        focusRequest = null;
        audioFocusRequested = false;
    }

    private void configureInputRoute(MicrophoneSource selectedSource) {
        if (selectedSource.kind != MicrophoneSource.KIND_HEADSET
                || selectedSource.device == null) {
            return;
        }
        if (!isBluetoothHeadset(selectedSource.device)) {
            // Wired/USB input is selected directly on AudioRecord. Changing the
            // global communication mode can enable processing on some devices.
            return;
        }

        // Bluetooth commonly needs the communication audio path. Keep the old
        // mode so stop() can restore the device owned by the system before us.
        try {
            previousAudioMode = audioManager.getMode();
            audioManager.setMode(AudioManager.MODE_IN_COMMUNICATION);
            audioModeChanged = true;
        } catch (Exception ignored) {
            // Default routing remains available when the platform denies it.
        }

        if (Build.VERSION.SDK_INT >= 31) {
            AudioDeviceInfo sink = findCommunicationSink(selectedSource.device);
            if (sink != null && trySetCommunicationDevice(sink)) {
                // The output/sink and the input are configured separately.
                return;
            }
        }

        if (isBluetoothHeadset(selectedSource.device)) {
            try {
                audioManager.startBluetoothSco();
                bluetoothScoStarted = true;
            } catch (Exception ignored) {
                // setPreferredDevice can still select an active SCO route.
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
                AudioRecord record = audioRecord;
                AudioTrack track = audioTrack;
                WaveProcessor currentProcessor = processor;
                DigitalWaveVerifier currentVerifier = verifier;
                DelayLine currentDelayLine = delayLine;
                short[] input = inputBuffer;
                short[] inverted = invertedBuffer;
                short[] delayed = delayedBuffer;
                short[] output = outputBuffer;
                if (record == null || currentProcessor == null || currentVerifier == null
                        || currentDelayLine == null || input == null || inverted == null
                        || delayed == null || output == null
                        || (!MICROPHONE_OUTPUT_MUTED && track == null)) {
                    break;
                }
                int read = readFully(record, input, input.length);
                if (read < 0) {
                    throw new IllegalStateException("AudioRecord.read falhou: " + read);
                }
                if (read != input.length) {
                    if (!running) {
                        break;
                    }
                    throw new IllegalStateException("Bloco de verificação incompleto");
                }
                currentProcessor.process(input, inverted, read);
                if (!currentVerifier.verify(input, inverted, read)) {
                    throw new IllegalStateException("Falha na verificação digital: "
                            + currentVerifier.getLastError());
                }
                currentDelayLine.process(inverted, delayed, read);
                Dsp.scaleAndLimitCpu(delayed, output, read, outputGain);
                if (track != null && !MICROPHONE_OUTPUT_MUTED) {
                    writeOutput(track, output, read);
                }

                long now = System.currentTimeMillis();
                if (now - lastWaveformUpdate >= 80) {
                    lastWaveformUpdate = now;
                    short[] snapshot = Arrays.copyOf(output, read);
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

    /** Fills one complete verification block, even if AudioRecord returns short reads. */
    private int readFully(AudioRecord record, short[] buffer, int frames) {
        int offset = 0;
        while (running && offset < frames) {
            int read = record.read(buffer, offset, frames - offset);
            if (read < 0) {
                return read;
            }
            if (read > 0) {
                offset += read;
            }
        }
        return offset;
    }

    private void writeOutput(AudioTrack track, short[] buffer, int frames) {
        int offset = 0;
        while (running && offset < frames) {
            int written = track.write(buffer, offset, frames - offset);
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
        releaseAudioEffects();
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
        if (delayLine != null) {
            delayLine.reset();
            delayLine = null;
        }
        inputBuffer = null;
        invertedBuffer = null;
        delayedBuffer = null;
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
