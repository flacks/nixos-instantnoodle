package org.example.oneplus.communication;

import android.app.Activity;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.widget.TextView;
import java.util.TreeSet;

/** Ask the framework for its call device list without opening any audio streams. */
public final class Probe extends Activity {
    private static final String TAG = "Op8RouteProbe";
    private final Handler timer = new Handler(Looper.getMainLooper());
    private AudioManager audio;
    private boolean requested;
    private TextView view;

    private static String kind(AudioDeviceInfo device) {
        if (device == null) return "none";
        switch (device.getType()) {
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return "speaker";
            case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE: return "earpiece";
            case AudioDeviceInfo.TYPE_BLUETOOTH_SCO: return "sco";
            case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP: return "a2dp";
            case AudioDeviceInfo.TYPE_BLE_HEADSET: return "ble";
            case AudioDeviceInfo.TYPE_USB_HEADSET: return "usb";
            case AudioDeviceInfo.TYPE_WIRED_HEADSET: return "wired";
            default: return "other";
        }
    }

    private void sample(String phase) {
        TreeSet<String> devices = new TreeSet<>();
        for (AudioDeviceInfo device : audio.getAvailableCommunicationDevices()) {
            devices.add(kind(device));
        }
        String row = phase + " mode=" + audio.getMode() + " choices=" +
                String.join(",", devices) + " current=" + kind(audio.getCommunicationDevice());
        Log.i(TAG, row);
        view.append(row + "\n");
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        audio = getSystemService(AudioManager.class);
        view = new TextView(this);
        setContentView(view);
        if (state != null || audio.getMode() != AudioManager.MODE_NORMAL) {
            Log.i(TAG, "skipped");
            finish();
            return;
        }
        sample("before");
        audio.setMode(AudioManager.MODE_IN_COMMUNICATION);
        requested = true;
        timer.postDelayed(() -> sample("requested"), 800);
        timer.postDelayed(() -> {
            sample("settled");
            finish();
        }, 3200);
    }

    @Override protected void onPause() {
        timer.removeCallbacksAndMessages(null);
        if (requested) {
            audio.setMode(AudioManager.MODE_NORMAL);
            requested = false;
            Log.i(TAG, "released");
        }
        super.onPause();
        finish();
    }
}
