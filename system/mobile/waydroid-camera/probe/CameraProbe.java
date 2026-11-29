package org.mobilelinux.cameraprobe;

import android.app.Activity;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.MeteringRectangle;
import android.media.Image;
import android.media.ImageReader;
import android.os.Bundle;
import android.os.Handler;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.os.SystemClock;
import java.util.Arrays;
import java.util.Locale;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import java.util.ArrayList;
import java.util.List;

/** Bounded Camera2 preview/analysis probe; never reads or saves image pixels. */
public final class CameraProbe extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "MobileCameraProbe";
    private final Handler handler = new Handler();
    private CameraDevice camera;
    private CameraCaptureSession session;
    private ImageReader reader;
    private SurfaceView preview;
    private int frames, width, height, fps;
    private long firstImageNs, lastImageNs, firstDeliveryNs, lastDeliveryNs;
    private long maxIntervalNs;
    private int timestampErrors;
    private Range<Integer> targetRange;
    private Rect activeArray;
    private boolean closing;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        preview = new SurfaceView(this);
        width = getIntent().getIntExtra("width", 1280);
        height = getIntent().getIntExtra("height", 720);
        fps = getIntent().getIntExtra("fps", 0);
        preview.getHolder().setFixedSize(width, height);
        preview.getHolder().addCallback(this);
        setContentView(preview);
        handler.postDelayed(this::finish, 15000);
    }

    static String selectCamera(CameraManager manager, android.content.Intent intent)
            throws android.hardware.camera2.CameraAccessException {
        String[] ids = manager.getCameraIdList();
        String requested = intent.getStringExtra("camera_id");
        if (requested != null) {
            if (Arrays.asList(ids).contains(requested)) return requested;
            throw new IllegalStateException("requested camera ID missing");
        }
        String lens = intent.getStringExtra("lens_facing");
        if (lens != null && !"front".equals(lens) && !"back".equals(lens))
            throw new IllegalArgumentException("lens_facing must be front or back");
        int facing = "front".equals(lens) ? CameraCharacteristics.LENS_FACING_FRONT :
                CameraCharacteristics.LENS_FACING_BACK;
        for (String id : ids) {
            if (Integer.valueOf(facing).equals(manager.getCameraCharacteristics(id)
                    .get(CameraCharacteristics.LENS_FACING))) return id;
        }
        if (lens == null && ids.length != 0) return ids[0];
        throw new IllegalStateException("requested camera facing missing");
    }

    static Range<Integer> selectFpsRange(CameraCharacteristics chars, int fps) {
        Range<Integer> best = null;
        Range<Integer>[] ranges = chars.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
        if (ranges != null) {
            for (Range<Integer> range : ranges) {
                if (range.getUpper() == fps && (best == null || range.getLower() > best.getLower())) best = range;
            }
        }
        return best;
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {
        try {
            CameraManager manager = getSystemService(CameraManager.class);
            String selected = selectCamera(manager, getIntent());
            CameraCharacteristics chars = manager.getCameraCharacteristics(selected);
            activeArray = chars.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
            android.hardware.camera2.params.StreamConfigurationMap streams =
                    chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            Range<Integer>[] ranges = chars.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
            Size size = new Size(width, height);
            Log.i(TAG, "camera=" + selected + " yuv_sizes=" +
                    Arrays.toString(streams.getOutputSizes(ImageFormat.YUV_420_888)) +
                    " ae_ranges=" + Arrays.toString(ranges));
            if (fps > 0) {
                if (!Arrays.asList(streams.getOutputSizes(ImageFormat.YUV_420_888)).contains(size)) {
                    Log.e(TAG, "requested_size_unavailable=" + size);
                    finish();
                    return;
                }
                long minNs = streams.getOutputMinFrameDuration(ImageFormat.YUV_420_888, size);
                targetRange = selectFpsRange(chars, fps);
                Log.i(TAG, "requested=" + size + "@" + fps + " min_duration_ns=" + minNs +
                        " selected_ae_range=" + targetRange);
                if (targetRange == null || minNs == 0 || minNs > (1000000000L + fps - 1) / fps) {
                    Log.e(TAG, "requested_fps_unavailable");
                    finish();
                    return;
                }
            }
            reader = ImageReader.newInstance(width, height,
                    ImageFormat.YUV_420_888, 3);
            reader.setOnImageAvailableListener(source -> {
                try (Image image = source.acquireLatestImage()) {
                    if (image != null) {
                        long stamp = image.getTimestamp(), delivery = SystemClock.elapsedRealtimeNanos();
                        if (frames == 0) {
                            firstImageNs = stamp;
                            firstDeliveryNs = delivery;
                        } else {
                            if (stamp <= lastImageNs) ++timestampErrors;
                            maxIntervalNs = Math.max(maxIntervalNs, stamp - lastImageNs);
                        }
                        lastImageNs = stamp;
                        lastDeliveryNs = delivery;
                        if (++frames % 30 == 0) Log.i(TAG, "analysis_frames=" + frames);
                    }
                }
            }, handler);
            manager.openCamera(selected, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice device) {
                    if (closing) { device.close(); return; }
                    camera = device;
                    configure(holder.getSurface());
                }
                @Override public void onDisconnected(CameraDevice device) {
                    device.close();
                    Log.e(TAG, "disconnected");
                    finish();
                }
                @Override public void onError(CameraDevice device, int error) {
                    device.close();
                    Log.e(TAG, "camera_error=" + error);
                    finish();
                }
            }, handler);
        } catch (Exception error) {
            Log.e(TAG, "open_failed=" + error.getClass().getSimpleName());
            finish();
        }
    }

    private void configure(Surface surface) {
        try {
            List<Surface> outputs = new ArrayList<>();
            outputs.add(reader.getSurface());
            if (!getIntent().getBooleanExtra("analysis_only", false)) outputs.add(surface);
            camera.createCaptureSession(outputs, new CameraCaptureSession.StateCallback() {
                @Override public void onConfigured(CameraCaptureSession configured) {
                    if (closing) { configured.close(); return; }
                    session = configured;
                    try {
                        CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                        for (Surface output : outputs) request.addTarget(output);
                        if (targetRange != null) request.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, targetRange);
                        CameraCaptureSession.CaptureCallback callback = new CameraCaptureSession.CaptureCallback() {
                            private Integer previous;
                            @Override public void onCaptureCompleted(CameraCaptureSession session,
                                    CaptureRequest request, TotalCaptureResult result) {
                                Integer value = result.get(CaptureResult.CONTROL_AF_STATE);
                                if (value != null && !value.equals(previous)) {
                                    Log.i(TAG, "af_state=" + value);
                                    previous = value;
                                }
                            }
                        };
                        boolean focus = getIntent().getBooleanExtra("focus_probe", false);
                        if (focus) {
                            request.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_AUTO);
                            int rw = activeArray.width() / 4, rh = activeArray.height() / 4;
                            request.set(CaptureRequest.CONTROL_AF_REGIONS, new MeteringRectangle[] {
                                new MeteringRectangle(activeArray.centerX() - rw / 2, activeArray.centerY() - rh / 2,
                                        rw, rh, MeteringRectangle.METERING_WEIGHT_MAX) });
                            handler.postDelayed(() -> {
                                if (closing || session == null) return;
                                try {
                                    request.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_START);
                                    session.capture(request.build(), callback, handler);
                                    request.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE);
                                    session.setRepeatingRequest(request.build(), callback, handler);
                                    Log.i(TAG, "af_trigger_sent");
                                } catch (Exception error) { Log.e(TAG, "focus_failed=" + error.getClass().getSimpleName()); }
                            }, 3000);
                        }
                        session.setRepeatingRequest(request.build(), callback, handler);
                        Log.i(TAG, "streaming");
                    } catch (Exception error) {
                        Log.e(TAG, "request_failed=" + error.getClass().getSimpleName());
                        finish();
                    }
                }
                @Override public void onConfigureFailed(CameraCaptureSession failed) {
                    Log.e(TAG, "configure_failed");
                    finish();
                }
            }, handler);
        } catch (Exception error) {
            Log.e(TAG, "configure_error=" + error.getClass().getSimpleName());
            finish();
        }
    }

    @Override public void onPause() {
        closing = true;
        handler.removeCallbacksAndMessages(null);
        if (session != null) session.close();
        if (camera != null) camera.close();
        if (reader != null) reader.close();
        session = null;
        camera = null;
        reader = null;
        double intervals = 1.0e9 * Math.max(0, frames - 1);
        Log.i(TAG, String.format(Locale.ROOT,
                "closed analysis_frames=%d size=%dx%d requested_fps=%d image_fps=%.2f delivered_fps=%.2f max_gap_ms=%.1f timestamp_errors=%d",
                frames, width, height, fps,
                lastImageNs > firstImageNs ? intervals / (lastImageNs - firstImageNs) : 0,
                lastDeliveryNs > firstDeliveryNs ? intervals / (lastDeliveryNs - firstDeliveryNs) : 0,
                maxIntervalNs / 1.0e6, timestampErrors));
        super.onPause();
        finish();
    }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}
    @Override public void surfaceDestroyed(SurfaceHolder holder) {}
}
