package org.mobilelinux.cameraprobe;

import android.app.Activity;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraCaptureSession;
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
    private int frames;
    private boolean closing;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        preview = new SurfaceView(this);
        preview.getHolder().setFixedSize(1280, getIntent().getIntExtra("height", 720));
        preview.getHolder().addCallback(this);
        setContentView(preview);
        handler.postDelayed(this::finish, 15000);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {
        try {
            CameraManager manager = getSystemService(CameraManager.class);
            String[] ids = manager.getCameraIdList();
            if (ids.length == 0) throw new IllegalStateException("no cameras");
            String selected = getIntent().getStringExtra("camera_id");
            if (selected == null) selected = ids[0];
            if (!java.util.Arrays.asList(ids).contains(selected))
                throw new IllegalStateException("requested camera missing");
            reader = ImageReader.newInstance(1280, getIntent().getIntExtra("height", 720),
                    ImageFormat.YUV_420_888, 3);
            reader.setOnImageAvailableListener(source -> {
                try (Image image = source.acquireLatestImage()) {
                    if (image != null && ++frames % 30 == 0)
                        Log.i(TAG, "analysis_frames=" + frames);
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
                            request.set(CaptureRequest.CONTROL_AF_REGIONS, new MeteringRectangle[] {
                                new MeteringRectangle(480, 360, 320, 240, MeteringRectangle.METERING_WEIGHT_MAX) });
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
        Log.i(TAG, "closed analysis_frames=" + frames);
        super.onPause();
        finish();
    }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}
    @Override public void surfaceDestroyed(SurfaceHolder holder) {}
}
