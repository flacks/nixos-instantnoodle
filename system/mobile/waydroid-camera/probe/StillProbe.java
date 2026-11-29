package org.mobilelinux.cameraprobe;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.ImageFormat;
import android.hardware.camera2.*;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Bundle;
import android.os.Handler;
import android.util.Log;
import android.util.Size;
import android.view.WindowManager;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.LinkedHashSet;
import java.util.Set;

/** Capture and decode the largest advertised JPEG in memory. */
public final class StillProbe extends Activity {
    private final Handler handler = new Handler();
    private CameraDevice camera;
    private CameraCaptureSession session;
    private ImageReader reader;
    private Size largest;
    private boolean closed;

    private void done(String result) {
        if (closed) return;
        closed = true;
        handler.removeCallbacksAndMessages(null);
        if (session != null) session.close();
        if (camera != null) camera.close();
        if (reader != null) reader.close();
        Log.i("StillProbe", result);
        finish();
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        handler.postDelayed(() -> done("result=FAIL timeout"), 15000);
        try {
            CameraManager manager = getSystemService(CameraManager.class);
            String id = CameraProbe.selectCamera(manager, getIntent());
            StreamConfigurationMap map = manager.getCameraCharacteristics(id)
                    .get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            Set<Size> sizes = new LinkedHashSet<>(Arrays.asList(map.getOutputSizes(ImageFormat.JPEG)));
            Size[] extra = map.getHighResolutionOutputSizes(ImageFormat.JPEG);
            if (extra != null) Collections.addAll(sizes, extra);
            largest = Collections.max(sizes, Comparator.comparingLong(s -> (long)s.getWidth() * s.getHeight()));
            Log.i("StillProbe", "camera=" + id + " jpeg_sizes=" + sizes + " largest=" + largest);
            reader = ImageReader.newInstance(largest.getWidth(), largest.getHeight(), ImageFormat.JPEG, 2);
            reader.setOnImageAvailableListener(source -> {
                String result = "result=FAIL no JPEG";
                try (Image image = source.acquireNextImage()) {
                    if (image != null) {
                        ByteBuffer data = image.getPlanes()[0].getBuffer();
                        byte[] bytes = new byte[data.remaining()];
                        data.get(bytes);
                        Bitmap frame = BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
                        if (frame != null) {
                            Size decoded = new Size(frame.getWidth(), frame.getHeight());
                            frame.recycle();
                            result = "result=" + (largest.equals(decoded) ? "PASS" : "FAIL") +
                                    " decoded=" + decoded + " bytes=" + bytes.length;
                        }
                    }
                } catch (RuntimeException e) { result = "result=FAIL " + e; }
                done(result);
            }, handler);
            manager.openCamera(id, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice device) {
                    if (closed) { device.close(); return; }
                    camera = device;
                    try {
                        camera.createCaptureSession(Collections.singletonList(reader.getSurface()),
                            new CameraCaptureSession.StateCallback() {
                                @Override public void onConfigured(CameraCaptureSession configured) {
                                    if (closed) { configured.close(); return; }
                                    session = configured;
                                    try {
                                        CaptureRequest.Builder req = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
                                        req.addTarget(reader.getSurface());
                                        session.capture(req.build(), null, handler);
                                    } catch (Exception e) { done("result=FAIL " + e); }
                                }
                                @Override public void onConfigureFailed(CameraCaptureSession failed) {
                                    done("result=FAIL configure");
                                }
                            }, handler);
                    } catch (Exception e) { done("result=FAIL " + e); }
                }
                @Override public void onDisconnected(CameraDevice device) {
                    device.close(); done("result=FAIL disconnected");
                }
                @Override public void onError(CameraDevice device, int code) {
                    device.close(); done("result=FAIL camera_error=" + code);
                }
            }, handler);
        } catch (Exception e) { done("result=FAIL " + e); }
    }

    @Override public void onPause() {
        done("result=FAIL paused");
        super.onPause();
    }
}
