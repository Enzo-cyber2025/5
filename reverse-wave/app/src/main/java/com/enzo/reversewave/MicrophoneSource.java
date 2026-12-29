package com.enzo.reversewave;

import android.content.Context;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;

import java.util.ArrayList;
import java.util.List;

/** A selectable input route. A headset row is kept visible even when disconnected. */
public final class MicrophoneSource {
    public static final int KIND_INTERNAL = 0;
    public static final int KIND_HEADSET = 1;

    public final int kind;
    public final int deviceId;
    public final String label;
    public final AudioDeviceInfo device;
    public final boolean available;

    private MicrophoneSource(int kind, int deviceId, String label,
                             AudioDeviceInfo device, boolean available) {
        this.kind = kind;
        this.deviceId = deviceId;
        this.label = label;
        this.device = device;
        this.available = available;
    }

    public static MicrophoneSource internal(AudioDeviceInfo device) {
        return new MicrophoneSource(KIND_INTERNAL,
                device == null ? -1 : device.getId(),
                "Microfone interno", device, true);
    }

    public static MicrophoneSource headset(AudioDeviceInfo device) {
        return new MicrophoneSource(KIND_HEADSET, device.getId(),
                "Fone: " + deviceName(device), device, true);
    }

    public static MicrophoneSource disconnectedHeadset() {
        return new MicrophoneSource(KIND_HEADSET, -1,
                "Fone de ouvido (conectar)", null, false);
    }

    public static List<MicrophoneSource> load(Context context) {
        AudioManager manager = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
        List<AudioDeviceInfo> devices = new ArrayList<>();
        if (manager != null) {
            try {
                AudioDeviceInfo[] reported = manager.getDevices(AudioManager.GET_DEVICES_INPUTS);
                if (reported != null) {
                    for (AudioDeviceInfo device : reported) {
                        if (device != null) {
                            devices.add(device);
                        }
                    }
                }
            } catch (SecurityException ignored) {
                // Wired headsets and the default input still work without device names.
            }
        }

        AudioDeviceInfo builtin = null;
        List<MicrophoneSource> result = new ArrayList<>();
        for (AudioDeviceInfo device : devices) {
            if (device.getType() == AudioDeviceInfo.TYPE_BUILTIN_MIC && builtin == null) {
                builtin = device;
            }
        }
        result.add(internal(builtin));

        boolean headsetFound = false;
        for (AudioDeviceInfo device : devices) {
            if (isHeadset(device) && device.isSource()) {
                result.add(headset(device));
                headsetFound = true;
            }
        }
        if (!headsetFound) {
            result.add(disconnectedHeadset());
        }
        return result;
    }

    public static boolean isHeadset(AudioDeviceInfo device) {
        if (device == null) {
            return false;
        }
        switch (device.getType()) {
            case AudioDeviceInfo.TYPE_WIRED_HEADSET:
            case AudioDeviceInfo.TYPE_WIRED_HEADPHONES:
            case AudioDeviceInfo.TYPE_BLUETOOTH_SCO:
            case AudioDeviceInfo.TYPE_USB_HEADSET:
            case AudioDeviceInfo.TYPE_BLE_HEADSET:
                return true;
            default:
                return false;
        }
    }

    public boolean sameRoute(MicrophoneSource other) {
        return other != null && kind == other.kind && deviceId == other.deviceId;
    }

    private static String deviceName(AudioDeviceInfo device) {
        try {
            CharSequence product = device.getProductName();
            if (product != null && product.length() > 0) {
                return product.toString();
            }
        } catch (SecurityException ignored) {
            // The numeric id is a safe fallback when Bluetooth permission is denied.
        }
        return "dispositivo " + device.getId();
    }
}
