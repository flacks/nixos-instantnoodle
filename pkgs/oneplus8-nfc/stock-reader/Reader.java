// SPDX-License-Identifier: MIT
package org.mobilenixos.instantnoodle.blanktag;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.nfc.NfcAdapter;
import android.nfc.Tag;
import android.nfc.tech.NfcA;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.TextView;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

public final class Reader extends Activity {
    private final Session session = new Session();
    private final Handler main = new Handler(Looper.getMainLooper());
    private NfcAdapter nfc;
    private TextView label;
    private boolean armed;
    private volatile int active;
    private volatile int watching;
    private volatile NfcA link;

    private void cancel() {
        active = 0;
        watching = 0;
        NfcA old = link;
        if (old != null) new Thread(() -> {
            try { old.close(); } catch (IOException | RuntimeException ignored) {}
        }).start();
    }

    private void report(String msg) {
        label.setText("Blank tag check\n\n" + msg + "\n\nDetected   " + session.total +
                      "\nRemoved   " + session.removed);
        String row = SystemClock.elapsedRealtime() + " " + session.state + " " +
                     session.total + " " + session.removed + "\n";
        try (FileOutputStream out = openFileOutput("events", MODE_APPEND)) {
            out.write(row.getBytes(StandardCharsets.US_ASCII));
        } catch (IOException e) {
            session.stop("error");
            disarm();
            label.setText("Result file unavailable");
        }
    }

    private void disarm() {
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        cancel();
        if (armed) {
            armed = false;
            try { nfc.disableReaderMode(this); }
            catch (RuntimeException e) { session.stop("error"); }
        }
    }

    private void fail(String why) {
        session.stop(why);
        disarm();
        report("Inconclusive");
    }

    private void found(int token, Tag tag) {
        if (active != token) return;
        if (!session.detect(token)) {
            if ("duplicate".equals(session.state)) {
                disarm();
                report("Inconclusive");
            }
            return;
        }
        int number = session.total;
        watching = number;
        new Thread(() -> observe(token, number, tag)).start();
        main.postDelayed(() -> {
            if (session.generation == token && session.pending && session.total == number)
                fail("timeout");
        }, 30000);
    }

    // Serialize link use across pause/resume. A stale worker must never finish
    // a new presentation. Closing the old link can also end isConnected().
    private synchronized void observe(int token, int number, Tag tag) {
        if (active != token || watching != number) return;
        try (NfcA radio = NfcA.get(tag)) {
            if (radio == null) throw new IOException();
            link = radio;
            if (active != token || watching != number) return;
            radio.connect();
            if (!radio.isConnected()) throw new IOException();
            long start = SystemClock.elapsedRealtime();
            main.post(() -> {
                if (active == token && watching == number) report("Tag detected");
            });
            while (active == token && watching == number && radio.isConnected()) {
                Thread.sleep(100);
            }
            if (active != token || watching != number) return;
            if (SystemClock.elapsedRealtime() - start < 500) throw new IOException();
        } catch (IOException | RuntimeException | InterruptedException e) {
            main.post(() -> {
                if (active == token && watching == number) fail("untracked");
            });
            return;
        } finally { link = null; }
        main.post(() -> {
            if (session.finish(token, number)) {
                watching = 0;
                report("Tag removed");
            }
        });
    }

    @Override
    public void onCreate(Bundle b) {
        super.onCreate(b);
        label = new TextView(this);
        label.setGravity(Gravity.CENTER);
        label.setTextSize(24);
        label.setPadding(32, 32, 32, 32);
        setContentView(label);
    }

    @Override
    protected void onResume() {
        super.onResume();
        try {
            nfc = NfcAdapter.getDefaultAdapter(this);
            if (nfc == null || !nfc.isEnabled()) {
                session.stop("off");
                disarm();
                report("NFC is off or unavailable");
                return;
            }
            int token = session.begin();
            active = token;
            nfc.enableReaderMode(this, tag -> main.post(() -> found(token, tag)),
                NfcAdapter.FLAG_READER_NFC_A | NfcAdapter.FLAG_READER_SKIP_NDEF_CHECK |
                NfcAdapter.FLAG_READER_NO_PLATFORM_SOUNDS, null);
            armed = true;
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            report("Ready");
            main.postDelayed(() -> {
                if (session.generation == token) {
                    session.stop("expired");
                    disarm();
                    report("Check ended");
                }
            }, 240000);
        } catch (RuntimeException e) { fail("error"); }
    }

    @Override
    protected void onPause() {
        boolean waiting = session.pending;
        session.stop(waiting ? "interrupted" : "paused");
        main.removeCallbacksAndMessages(null);
        disarm();
        report("Paused");
        super.onPause();
    }
}
