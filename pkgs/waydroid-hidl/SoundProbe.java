// Android 13 shell-only exercise of the framework's startup sound loader.
// Never play a sample or open an audio input.
import android.media.AudioAttributes;
import android.media.SoundPool;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;

import java.io.BufferedReader;
import java.io.FileReader;
import java.io.IOException;
import java.util.HashMap;
import java.util.Map;

public final class SoundProbe {
    private static final String[] EFFECTS = {
        "Effect_Tick", "KeypressStandard", "KeypressSpacebar",
        "KeypressDelete", "KeypressReturn", "KeypressInvalid"
    };

    private static void checkLibrary() throws IOException {
        String expected = System.getenv("LD_LIBRARY_PATH");
        if (expected == null) expected = "/system/lib64";
        int matches = 0;
        try (BufferedReader maps = new BufferedReader(new FileReader("/proc/self/maps"))) {
            String line;
            while ((line = maps.readLine()) != null) {
                if (!line.contains(" r-xp ") || !line.endsWith("/libhidlbase.so")) continue;
                String path = line.substring(line.indexOf('/'));
                if (!path.equals(expected + "/libhidlbase.so")) {
                    throw new IllegalStateException("Unexpected platform library");
                }
                matches++;
            }
        }
        if (matches != 1) throw new IllegalStateException("Expected one executable mapping");
        System.out.println("library=" + expected + "/libhidlbase.so");
    }

    public static void main(String[] args) throws IOException {
        if (Process.myUid() != 2000 || args.length != 0) {
            throw new IllegalArgumentException("Run as Android shell without arguments");
        }
        Looper.prepare();
        Looper looper = Looper.myLooper();
        checkLibrary();
        System.out.println("pid=" + Process.myPid());
        long start = SystemClock.elapsedRealtime();
        SoundPool pool = new SoundPool.Builder().setMaxStreams(4)
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                .build();
        try {
            // SoundPool posts all callbacks to this thread after the loads are queued.
            Map<Integer, Integer> pending = new HashMap<>();
            pool.setOnLoadCompleteListener((source, sample, status) -> {
                Integer index = pending.remove(sample);
                if (source != pool || status != 0 || index == null) {
                    throw new IllegalStateException("Invalid completion");
                }
                System.out.println("loaded=" + index);
                if (pending.isEmpty()) looper.quit();
            });
            for (int i = 0; i < EFFECTS.length; i++) {
                int id = pool.load("/system/product/media/audio/ui/" + EFFECTS[i] + ".ogg", 0);
                if (id <= 0 || pending.put(id, i) != null) {
                    throw new IllegalStateException("Invalid sample ID");
                }
            }
            new Handler(looper).postDelayed(looper::quit, 4000);
            Looper.loop();
            if (!pending.isEmpty()) throw new IllegalStateException("Incomplete load");
        } finally {
            pool.release();
        }
        System.out.println("released=" + EFFECTS.length
                + " elapsed_ms=" + (SystemClock.elapsedRealtime() - start));
    }
}
