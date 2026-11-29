package org.mobilelinux.cameraprobe;

import android.app.Activity;
import android.hardware.camera2.*;
import android.media.*;
import android.opengl.*;
import android.os.*;
import android.util.Log;
import android.util.Range;
import android.view.*;
import java.io.File;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** Camera2 to MediaRecorder qualification. Synthetic mode draws directly to the same recorder surface. */
public final class RecorderProbe extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "RecorderProbe", AVC = "video/avc";
    private final Handler handler = new Handler(Looper.getMainLooper());
    private SurfaceView view;
    private CameraDevice camera;
    private CameraCaptureSession session;
    private MediaRecorder recorder;
    private Surface video;
    private Pattern pattern;
    private Range<Integer> cameraFps;
    private File clip;
    private int width, height, fps, seconds, bitrate, frames;
    private long firstNs, lastNs, startedNs;
    private double minFps;
    private boolean synthetic, preview, keep, opening, recording, done;

    private static void log(String s) { Log.i(TAG, s); }
    private static String fmt(String s, Object... args) { return String.format(Locale.ROOT, s, args); }
    private static void require(boolean valid, String why) {
        if (!valid) throw new IllegalStateException(why);
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        width = getIntent().getIntExtra("width", 1920);
        height = getIntent().getIntExtra("height", 1080);
        fps = getIntent().getIntExtra("fps", 60);
        seconds = getIntent().getIntExtra("seconds", 8);
        bitrate = getIntent().getIntExtra("bitrate", width >= 3840 ? 32000000 : 8000000);
        minFps = getIntent().getFloatExtra("min_fps", fps * 0.9f);
        synthetic = getIntent().getBooleanExtra("synthetic", false);
        preview = getIntent().getBooleanExtra("preview", true) && !synthetic;
        keep = getIntent().getBooleanExtra("keep_clip", false);
        try {
            require(Build.VERSION.SDK_INT >= 29, "requires Android 10 or newer");
            require(width > 0 && height > 0 && fps >= 1 && fps <= 60 && seconds >= 2 && seconds <= 30 &&
                    bitrate >= 32000 && bitrate <= 160000000 && minFps > 0 && minFps <= fps, "invalid recording request");
            require(!keep || synthetic || getIntent().getBooleanExtra("test_pattern", false),
                    "keep_clip requires synthetic input or an externally enabled sensor test pattern");
            view = new SurfaceView(this);
            view.getHolder().setFixedSize(640, 480);
            view.getHolder().addCallback(this);
            setContentView(view);
            handler.postDelayed(() -> finishRun("timeout"), (seconds + 15) * 1000L);
        } catch (Exception e) { finishRun(e.toString()); }
    }
    @Override public void surfaceCreated(SurfaceHolder holder) {}
    @Override public void surfaceDestroyed(SurfaceHolder holder) { finishRun("surface destroyed"); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        if (opening || done) return;
        opening = true;
        try {
            MediaFormat request = MediaFormat.createVideoFormat(AVC, width, height);
            request.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
            request.setInteger(MediaFormat.KEY_BIT_RATE, bitrate);
            request.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
            MediaCodecList codecs = new MediaCodecList(MediaCodecList.REGULAR_CODECS);
            String selected = codecs.findEncoderForFormat(request);
            String expected = getIntent().getStringExtra("expected_encoder");
            if (expected == null) expected = "OMX.venus.video.encoder.avc";
            boolean hardware = false;
            for (MediaCodecInfo info : codecs.getCodecInfos()) {
                if (info.getName().equals(selected)) hardware = info.isEncoder() && info.isHardwareAccelerated();
            }
            log("selection=" + selected + " hardware=" + hardware + " expected=" + expected +
                    " request=" + width + "x" + height + "@" + fps + " preview=" + preview + " synthetic=" + synthetic);
            require(hardware && expected.equals(selected), "hardware encoder selection failed");

            CameraManager manager = getSystemService(CameraManager.class);
            boolean checkProfile = getIntent().getBooleanExtra("check_profile", false);
            String id = (!synthetic || checkProfile) ? CameraProbe.selectCamera(manager, getIntent()) : null;
            if (checkProfile) checkCamcorderProfile(id);

            clip = File.createTempFile("recorder-probe-", ".mp4", getCacheDir());
            recorder = new MediaRecorder();
            recorder.setOnErrorListener((mr, what, extra) -> finishRun("recorder error " + what + "/" + extra));
            recorder.setVideoSource(MediaRecorder.VideoSource.SURFACE);
            recorder.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
            recorder.setVideoEncoder(MediaRecorder.VideoEncoder.H264);
            recorder.setVideoSize(width, height);
            recorder.setVideoFrameRate(fps);
            recorder.setVideoEncodingBitRate(bitrate);
            recorder.setOutputFile(clip.getAbsolutePath());
            recorder.prepare();
            video = recorder.getSurface();
            if (synthetic) {
                pattern = new Pattern();
                pattern.open(video);
                startRecorder();
                drawPattern();
            } else {
                cameraFps = CameraProbe.selectFpsRange(manager.getCameraCharacteristics(id), fps);
                require(cameraFps != null, "requested camera frame rate unavailable");
                log("camera_id=" + id + " target_fps=" + cameraFps);
                manager.openCamera(id, new CameraDevice.StateCallback() {
                    @Override public void onOpened(CameraDevice c) {
                        if (done) { c.close(); return; }
                        camera = c;
                        configureCamera();
                    }
                    @Override public void onDisconnected(CameraDevice c) { c.close(); finishRun("camera disconnected"); }
                    @Override public void onError(CameraDevice c, int code) { c.close(); finishRun("camera error " + code); }
                }, handler);
            }
        } catch (Exception e) { finishRun(e.toString()); }
    }

    private void checkCamcorderProfile(String id) {
        require(Build.VERSION.SDK_INT >= 31, "getAll camera profiles requires Android 12 or newer");
        int quality;
        if (width == 640 && height == 480) quality = CamcorderProfile.QUALITY_480P;
        else if (width == 1280 && height == 720) quality = CamcorderProfile.QUALITY_720P;
        else if (width == 1920 && height == 1080) quality = CamcorderProfile.QUALITY_1080P;
        else if (width == 3840 && height == 2160) quality = CamcorderProfile.QUALITY_2160P;
        else throw new IllegalArgumentException("no named CamcorderProfile for " + width + "x" + height);
        boolean has = CamcorderProfile.hasProfile(Integer.parseInt(id), quality);
        EncoderProfiles profiles = CamcorderProfile.getAll(id, quality);
        log("profile_camera_id=" + id + " quality=" + quality + " has_profile=" + has +
                " video_profiles=" + (profiles == null ? 0 : profiles.getVideoProfiles().size()));
        require(has && profiles != null, "camera has no requested CamcorderProfile");
        boolean match = false;
        for (EncoderProfiles.VideoProfile videoProfile : profiles.getVideoProfiles()) {
            log(fmt("profile_camera_id=%s profile_codec=%d profile_size=%dx%d profile_fps=%d profile_bitrate=%d",
                    id, videoProfile.getCodec(), videoProfile.getWidth(), videoProfile.getHeight(),
                    videoProfile.getFrameRate(), videoProfile.getBitrate()));
            if (videoProfile.getCodec() == MediaRecorder.VideoEncoder.H264 &&
                    videoProfile.getWidth() == width && videoProfile.getHeight() == height) match = true;
        }
        require(match, "CamcorderProfile lacks AVC at requested dimensions");
    }

    private void configureCamera() {
        try {
            List<Surface> targets = new ArrayList<>();
            targets.add(video);
            if (preview) targets.add(view.getHolder().getSurface());
            CaptureRequest.Builder req = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD);
            for (Surface target : targets) req.addTarget(target);
            req.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, cameraFps);
            camera.createCaptureSession(targets, new CameraCaptureSession.StateCallback() {
                @Override public void onConfigured(CameraCaptureSession s) {
                    if (done) { s.close(); return; }
                    session = s;
                    try {
                        session.setRepeatingRequest(req.build(), new CameraCaptureSession.CaptureCallback() {
                            @Override public void onCaptureCompleted(CameraCaptureSession sess, CaptureRequest r, TotalCaptureResult result) {
                                Long t = result.get(CaptureResult.SENSOR_TIMESTAMP);
                                if (!done && t != null) countFrame(t);
                            }
                        }, handler);
                        startRecorder();
                    } catch (Exception e) { finishRun(e.toString()); }
                }
                @Override public void onConfigureFailed(CameraCaptureSession s) { s.close(); finishRun("capture session failed"); }
            }, handler);
        } catch (Exception e) { finishRun(e.toString()); }
    }

    private void startRecorder() {
        recorder.start();
        recording = true;
        startedNs = System.nanoTime();
        handler.postDelayed(() -> finishRun(null), seconds * 1000L);
    }
    private void countFrame(long t) {
        if (frames++ == 0) firstNs = t;
        lastNs = t;
    }
    private void drawPattern() {
        if (done) return;
        try {
            long now = System.nanoTime();
            pattern.draw(width, height, frames, now);
            countFrame(now);
            long target = startedNs + frames * 1000000000L / fps;
            handler.postDelayed(this::drawPattern, Math.max(0, (target - System.nanoTime()) / 1000000L));
        } catch (Exception e) { finishRun(e.toString()); }
    }

    private static int[] avcSps(MediaFormat format) {
        ByteBuffer csd = format.getByteBuffer("csd-0");
        require(csd != null, "missing AVC configuration");
        ByteBuffer b = csd.duplicate();
        // MP4Extractor supplies Annex B CSD. Also accept an AVCDecoderConfigurationRecord.
        int begin = b.position(), end = b.limit();
        if (end - begin >= 11 && b.get(begin) == 1 && (b.get(begin + 5) & 31) > 0) {
            int size = ((b.get(begin + 6) & 255) << 8) | (b.get(begin + 7) & 255);
            if (size >= 4 && begin + 8 + size <= end && (b.get(begin + 8) & 31) == 7)
                return new int[] {b.get(begin + 9) & 255, b.get(begin + 10) & 255, b.get(begin + 11) & 255};
        }
        for (int i = begin + 2; i + 4 < end; ++i) {
            if (b.get(i - 2) == 0 && b.get(i - 1) == 0 && b.get(i) == 1 && (b.get(i + 1) & 31) == 7)
                return new int[] {b.get(i + 2) & 255, b.get(i + 3) & 255, b.get(i + 4) & 255};
        }
        throw new IllegalStateException("missing SPS in AVC configuration");
    }

    private static String optionalInt(MediaFormat format, String key) {
        return format.containsKey(key) ? Integer.toString(format.getInteger(key)) : "absent";
    }
    private void inspect(long wallNs) throws Exception {
        MediaExtractor extractor = new MediaExtractor();
        try {
            extractor.setDataSource(clip.getPath());
            int track = 0;
            while (track < extractor.getTrackCount() && !AVC.equals(extractor.getTrackFormat(track).getString(MediaFormat.KEY_MIME))) ++track;
            require(track < extractor.getTrackCount(), "no H.264 track");
            extractor.selectTrack(track);
            MediaFormat format = extractor.getTrackFormat(track);
            int w = format.getInteger(MediaFormat.KEY_WIDTH), h = format.getInteger(MediaFormat.KEY_HEIGHT);
            int[] sps = avcSps(format);
            int count = 0, regressions = 0, keyframes = 0;
            long first = 0, last = 0, maxGap = 0;
            for (long t; (t = extractor.getSampleTime()) >= 0; ) {
                if (count++ == 0) first = t;
                else {
                    if (t <= last) regressions++;
                    maxGap = Math.max(maxGap, t - last);
                }
                last = t;
                if ((extractor.getSampleFlags() & MediaExtractor.SAMPLE_FLAG_SYNC) != 0) keyframes++;
                if (!extractor.advance()) break;
            }
            long duration = format.containsKey(MediaFormat.KEY_DURATION) ? format.getLong(MediaFormat.KEY_DURATION) : -1;
            double trackFps = (count - 1) * 1.0e6 / Math.max(last - first, 1);
            double wallFps = count * 1.0e9 / Math.max(wallNs, 1);
            log(fmt("track=%s size=%dx%d sps_profile=%d sps_constraints=%d sps_level=%d color_standard=%s color_transfer=%s color_range=%s " +
                    "frames=%d keyframes=%d duration_us=%d first_us=%d last_us=%d track_fps=%.2f wall_fps=%.2f max_gap_ms=%.2f nonmonotonic=%d min_fps=%.2f",
                    AVC, w, h, sps[0], sps[1], sps[2], optionalInt(format, MediaFormat.KEY_COLOR_STANDARD),
                    optionalInt(format, MediaFormat.KEY_COLOR_TRANSFER), optionalInt(format, MediaFormat.KEY_COLOR_RANGE),
                    count, keyframes, duration, first, last, trackFps, wallFps, maxGap / 1000., regressions, minFps));
            require(w == width && h == height, "encoded dimensions changed");
            require(count > 1 && keyframes > 0 && duration > 0 && regressions == 0, "incomplete video track");
            require(trackFps >= minFps && wallFps >= minFps, "recorded cadence below threshold");
        } finally { extractor.release(); }
    }

    private void finishRun(String failure) {
        if (done) return;
        done = true;
        handler.removeCallbacksAndMessages(null);
        long wall = recording ? System.nanoTime() - startedNs : 0;
        if (session != null) {
            try { session.stopRepeating(); } catch (Exception ignored) {}
        }
        if (recording) {
            try { recorder.stop(); } catch (RuntimeException e) { if (failure == null) failure = "stop: " + e; }
        }
        if (session != null) session.close();
        if (camera != null) camera.close();
        if (pattern != null) pattern.close();
        if (video != null) video.release();
        if (recorder != null) recorder.release();
        if (clip != null && clip.length() > 0) {
            try { inspect(wall); } catch (Exception e) { if (failure == null) failure = e.toString(); }
        } else if (failure == null) failure = "empty MP4";
        long size = clip == null ? 0 : clip.length();
        if (clip != null && keep && size > 0) log("private_clip=cache/" + clip.getName());
        else if (clip != null && !clip.delete()) log("cache cleanup failed");
        log(fmt("result=%s reason=%s input_frames=%d input_fps=%.2f record_wall_ms=%.1f bytes=%d",
                failure == null ? "PASS" : "FAIL", failure == null ? "complete" : failure, frames,
                frames > 1 ? (frames - 1) * 1.0e9 / Math.max(1, lastNs - firstNs) : 0, wall / 1.0e6, size));
        finish();
    }
    @Override public void onPause() {
        finishRun("paused");
        super.onPause();
    }

    private static final class Pattern {
        private EGLDisplay display = EGL14.EGL_NO_DISPLAY;
        private EGLContext context = EGL14.EGL_NO_CONTEXT;
        private EGLSurface surface = EGL14.EGL_NO_SURFACE;
        void open(Surface target) {
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            int[] versions = new int[2], num = new int[1];
            require(EGL14.eglInitialize(display, versions, 0, versions, 1), "eglInitialize failed");
            int[] attrs = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT,
                    EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, 0x3142 /* EGL_RECORDABLE_ANDROID */, 1, EGL14.EGL_NONE};
            EGLConfig[] configs = new EGLConfig[1];
            require(EGL14.eglChooseConfig(display, attrs, 0, configs, 0, 1, num, 0) && num[0] == 1, "no recordable EGL configuration");
            int[] ctxAttrs = {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE};
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, ctxAttrs, 0);
            surface = EGL14.eglCreateWindowSurface(display, configs[0], target, new int[]{EGL14.EGL_NONE}, 0);
            require(EGL14.eglMakeCurrent(display, surface, surface, context), "eglMakeCurrent failed");
        }
        void draw(int w, int h, int frame, long ptsNs) {
            GLES20.glEnable(GLES20.GL_SCISSOR_TEST);
            for (int i = 0; i < 8; ++i) {
                int left = i * w / 8;
                GLES20.glScissor(left, 0, (i + 1) * w / 8 - left, h);
                GLES20.glClearColor((i & 4) == 0 ? 1 : 0, (i & 2) == 0 ? 1 : 0, (i & 1) == 0 ? 1 : 0, 1);
                GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
            }
            GLES20.glScissor(frame % w, h / 2, 16, 16);
            GLES20.glClearColor(0.5f, 0.5f, 0.5f, 1);
            GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
            require(EGLExt.eglPresentationTimeANDROID(display, surface, ptsNs) && EGL14.eglSwapBuffers(display, surface), "EGL submission failed");
        }
        void close() {
            if (display == EGL14.EGL_NO_DISPLAY) return;
            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
            if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
            EGL14.eglTerminate(display);
        }
    }
}
