/* SPDX-License-Identifier: MIT
 * Copyright 2026 Jean Lucas <jean@4ray.co>
 */
package org.mobilelinux;

import android.content.Context;
import android.graphics.Bitmap;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSession;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Process;
import android.util.Base64;
import android.view.KeyEvent;
import java.io.ByteArrayOutputStream;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/** A pipe-only tool. It exposes no network listener or Android service. */
public final class MediaBridge {
    private static final PrintWriter output = new PrintWriter(new FileOutputStream(FileDescriptor.out), true);
    private static final LinkedHashMap<MediaSession.Token, Entry> entries = new LinkedHashMap<>();
    private static Handler handler;
    private static Context context;
    private static MediaSessionManager manager;
    private static IBinder service;
    private static String generation;
    private static int sequence;
    private static boolean pending;
    private static final MediaSessionManager.OnActiveSessionsChangedListener listener = MediaBridge::refresh;

    private static final class Entry extends MediaController.Callback {
        final MediaController controller;
        final String id = generation + "_s" + (++sequence);
        final String label;
        MediaMetadata metadata;
        String art;
        boolean artLoaded;
        Entry(MediaController value) {
            controller = value;
            String name = controller.getPackageName();
            try { name = context.getPackageManager().getApplicationLabel(context.getPackageManager().getApplicationInfo(name, 0)).toString(); }
            catch (Exception ignored) { }
            label = text(name);
            controller.registerCallback(this, handler);
            metadata = controller.getMetadata();
        }
        @Override public void onPlaybackStateChanged(PlaybackState state) { changed(); }
        @Override public void onMetadataChanged(MediaMetadata value) {
            metadata = value;
            art = null;
            artLoaded = false;
            changed();
        }
        String thumbnail() {
            if (!artLoaded) {
                art = encodeArt(metadata);
                artLoaded = true;
            }
            return art;
        }
        @Override public void onSessionDestroyed() {
            entries.remove(controller.getSessionToken());
            controller.unregisterCallback(this);
            changed();
        }
    }

    private static String text(CharSequence value) {
        if (value == null) return "";
        String s = value.toString().replace("\u0000", "");
        return s.codePointCount(0, s.length()) > 256 ? s.substring(0, s.offsetByCodePoints(0, 256)) : s;
    }

    // Only consume bitmaps already supplied by the app. Never open an app URI
    // with the privileges of this standalone Android helper.
    private static String encodeArt(MediaMetadata metadata) {
        if (metadata == null) return null;
        try {
            Bitmap source = metadata.getBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART);
            if (source == null) source = metadata.getBitmap(MediaMetadata.METADATA_KEY_ART);
            if (source == null) source = metadata.getBitmap(MediaMetadata.METADATA_KEY_DISPLAY_ICON);
            if (source == null || source.isRecycled()) return null;

            int width = source.getWidth(), height = source.getHeight();
            float scale = Math.min(1f, 160f / Math.max(width, height));
            Bitmap thumbnail = Bitmap.createScaledBitmap(source,
                Math.max(1, Math.round(width * scale)), Math.max(1, Math.round(height * scale)), true);
            ByteArrayOutputStream jpeg = new ByteArrayOutputStream();
            if (!thumbnail.compress(Bitmap.CompressFormat.JPEG, 82, jpeg) || jpeg.size() > 18000) return null;
            return Base64.encodeToString(jpeg.toByteArray(), Base64.NO_WRAP);
        } catch (RuntimeException ignored) {
            return null; // A bad image must not interrupt the player or controls.
        }
    }

    private static boolean playing(int state) {
        return state >= PlaybackState.STATE_PLAYING && state <= PlaybackState.STATE_BUFFERING
            || state >= PlaybackState.STATE_CONNECTING && state <= PlaybackState.STATE_SKIPPING_TO_QUEUE_ITEM;
    }

    private static long mediaTime(long value) { return Math.min(31536000000L, Math.max(0, value)); }

    private static void refresh(List<MediaController> controllers) {
        LinkedHashMap<MediaSession.Token, Entry> next = new LinkedHashMap<>();
        for (MediaController controller : controllers) {
            if (next.size() == 16) break;
            MediaSession.Token token = controller.getSessionToken();
            Entry entry = entries.remove(token);
            next.put(token, entry == null ? new Entry(controller) : entry);
        }
        for (Entry old : entries.values()) old.controller.unregisterCallback(old);
        entries.clear();
        entries.putAll(next);
        changed();
    }

    private static void changed() {
        if (pending) return;
        pending = true;
        handler.postDelayed(() -> { pending = false; snapshot(); }, 50);
    }

    private static void snapshot() {
        try {
            JSONArray sessions = new JSONArray();
            Entry selected = null;
            int index = 0;
            boolean foundPlaying = false;
            for (Entry entry : entries.values()) {
                PlaybackState state = entry.controller.getPlaybackState();
                MediaMetadata metadata = entry.metadata;
                if (selected == null || (!foundPlaying && state != null && playing(state.getState()))) {
                    selected = entry;
                    index = sessions.length();
                    foundPlaying = state != null && playing(state.getState());
                }
                JSONObject value = new JSONObject();
                value.put("id", entry.id);
                value.put("label", entry.label);
                value.put("package", text(entry.controller.getPackageName()));
                value.put("state", state == null ? 0 : state.getState());
                long actions = state == null ? 0 : Math.max(0, state.getActions());
                if (state != null && state.getPosition() < 0) actions &= ~PlaybackState.ACTION_SEEK_TO;
                value.put("actions", actions);
                value.put("position", state == null ? 0 : mediaTime(state.getPosition()));
                value.put("updated", state == null ? 0 : Math.max(0, state.getLastPositionUpdateTime()));
                float speed = state == null ? 1 : state.getPlaybackSpeed();
                value.put("speed", Float.isFinite(speed) && speed >= 0 && speed <= 16 ? speed : 1);
                value.put("duration", metadata == null ? 0 : mediaTime(metadata.getLong(MediaMetadata.METADATA_KEY_DURATION)));
                value.put("title", metadata == null ? "" : text(metadata.getText(MediaMetadata.METADATA_KEY_TITLE)));
                value.put("artist", metadata == null ? "" : text(metadata.getText(MediaMetadata.METADATA_KEY_ARTIST)));
                value.put("album", metadata == null ? "" : text(metadata.getText(MediaMetadata.METADATA_KEY_ALBUM)));
                sessions.put(value);
            }
            JSONObject frame = new JSONObject().put("pid", Process.myPid()).put("sessions", sessions);
            while (frame.toString().getBytes(StandardCharsets.UTF_8).length > 60000 && sessions.length() > 0) sessions.remove(sessions.length() - 1);
            // Preserve the existing wire bound and all session slots. Drop
            // optional art before sacrificing any text or controls.
            if (selected != null && index < sessions.length()) {
                String art = selected.thumbnail();
                if (art != null) {
                    JSONObject current = sessions.getJSONObject(index);
                    current.put("art", art);
                    if (frame.toString().getBytes(StandardCharsets.UTF_8).length > 60000)
                        current.remove("art");
                }
            }
            output.println(frame.toString());
            if (output.checkError()) System.exit(0);
        } catch (Exception ignored) { stop(); }
    }

    private static void command(JSONObject value) {
        String action = value.optString("command");
        if (action.equals("quit")) { stop(); return; }
        for (Entry entry : entries.values()) {
            if (!entry.id.equals(value.optString("id"))) continue;
            PlaybackState state = entry.controller.getPlaybackState();
            if (state == null) return;
            long actions = state.getActions();
            MediaController.TransportControls controls = entry.controller.getTransportControls();
            switch (action) {
            case "play": if ((actions & PlaybackState.ACTION_PLAY) != 0) controls.play(); else if ((actions & PlaybackState.ACTION_PLAY_PAUSE) != 0 && state.getState() != PlaybackState.STATE_PLAYING) toggle(entry); break;
            case "pause": if ((actions & PlaybackState.ACTION_PAUSE) != 0) controls.pause(); else if ((actions & PlaybackState.ACTION_PLAY_PAUSE) != 0 && state.getState() == PlaybackState.STATE_PLAYING) toggle(entry); break;
            case "playpause":
                if ((actions & PlaybackState.ACTION_PLAY_PAUSE) != 0) toggle(entry);
                else if (state.getState() == PlaybackState.STATE_PLAYING && (actions & PlaybackState.ACTION_PAUSE) != 0) controls.pause();
                else if (state.getState() != PlaybackState.STATE_PLAYING && (actions & PlaybackState.ACTION_PLAY) != 0) controls.play();
                break;
            case "seek":
                long target = value.optLong("position", -1);
                long duration = entry.metadata == null ? 0 : entry.metadata.getLong(MediaMetadata.METADATA_KEY_DURATION);
                if ((actions & PlaybackState.ACTION_SEEK_TO) != 0 && state.getPosition() >= 0
                    && target >= 0 && target == mediaTime(target) && (duration <= 0 || target <= duration))
                    controls.seekTo(target);
                break;
            case "next": if ((actions & PlaybackState.ACTION_SKIP_TO_NEXT) != 0) controls.skipToNext(); break;
            case "previous": if ((actions & PlaybackState.ACTION_SKIP_TO_PREVIOUS) != 0) controls.skipToPrevious(); break;
            case "stop": if ((actions & PlaybackState.ACTION_STOP) != 0) controls.stop(); break;
            }
            changed();
            return;
        }
    }

    private static void toggle(Entry entry) {
        entry.controller.dispatchMediaButtonEvent(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE));
        entry.controller.dispatchMediaButtonEvent(new KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE));
    }

    private static void stop() {
        try {
            manager.removeOnActiveSessionsChangedListener(listener);
            for (Entry entry : entries.values()) entry.controller.unregisterCallback(entry);
        } catch (Exception ignored) { }
        System.exit(0);
    }

    public static void main(String[] args) {
        try {
            if (args.length != 1 || !args[0].matches("[a-f0-9]{32}")) return;
            generation = args[0];
            Looper.prepareMainLooper();
            handler = new Handler(Looper.getMainLooper());
            Class<?> thread = Class.forName("android.app.ActivityThread");
            Object instance = thread.getMethod("systemMain").invoke(null);
            context = (Context) thread.getMethod("getSystemContext").invoke(instance);
            // Standalone app_process does not initialize this mainline wrapper.
            Class<?> initializer = Class.forName("android.media.MediaFrameworkPlatformInitializer");
            if (initializer.getMethod("getMediaServiceManager").invoke(null) == null) {
                Class<?> serviceManager = Class.forName("android.media.MediaServiceManager");
                initializer.getMethod("setMediaServiceManager", serviceManager).invoke(null, serviceManager.getConstructor().newInstance());
            }
            manager = (MediaSessionManager) context.getSystemService("media_session");
            // A system_server restart invalidates listeners without closing our
            // host pipe. Exit on binder death so the transport reconnects.
            service = (IBinder) Class.forName("android.os.ServiceManager")
                .getMethod("getService", String.class).invoke(null, "media_session");
            if (service == null) return;
            service.linkToDeath(() -> System.exit(0), 0);
            manager.addOnActiveSessionsChangedListener(listener, null, handler);
            refresh(manager.getActiveSessions(null));
            Thread input = new Thread(() -> {
                try (InputStreamReader reader = new InputStreamReader(new FileInputStream(FileDescriptor.in), StandardCharsets.UTF_8)) {
                    StringBuilder line = new StringBuilder();
                    for (int c; (c = reader.read()) != -1;) {
                        if (c == '\n') {
                            JSONObject value = new JSONObject(line.toString());
                            handler.post(() -> command(value));
                            line.setLength(0);
                        } else if (line.length() < 512) line.append((char)c);
                        else break;
                    }
                } catch (Exception ignored) { }
                handler.post(MediaBridge::stop);
            }, "media-commands");
            input.setDaemon(true);
            input.start();
            Looper.loop();
        } catch (Throwable error) {
            // Class names only: exception messages can contain private metadata.
            output.println("{\"unavailable\":true,\"error\":\"" + error.getClass().getSimpleName() + "\"}");
        }
    }
}
