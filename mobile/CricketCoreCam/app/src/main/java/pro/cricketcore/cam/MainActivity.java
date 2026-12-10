package pro.cricketcore.cam;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.drawable.GradientDrawable;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Range;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;

public class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final int REQ_CAMERA = 101;
    private static final String PREFS = "cc_cam_prefs";

    private SurfaceView previewView;
    private View tallyBorder;
    private TextView statusLabel;
    private EditText ipEdit;
    private EditText portEdit;
    private Button liveBtn;
    private Button qualityBtn;
    private Button lockAeBtn;
    private Button zoomBtn;
    private Button micBtn;
    private Button modeBtn;
    private Button dimBtn;
    private View dimOverlay;

    private CameraManager cameraManager;
    private CameraDevice cameraDevice;
    private CameraCaptureSession captureSession;
    private CaptureRequest.Builder previewBuilder;
    private HandlerThread camThread;
    private Handler camHandler;

    private MediaCodec encoder;
    private Surface encoderSurface;
    private Thread encoderDrainThread;
    private volatile boolean encoding = false;

    private AudioRecord audioRecord;
    private Thread audioCaptureThread;
    private volatile boolean audioCapturing = false;
    private boolean micEnabled = true;
    private boolean micOnlyMode = false;
    private volatile boolean previewSurfaceReady = false;

    private CCamStreamer streamer;
    private ScaleGestureDetector scaleDetector;

    private boolean useFrontCamera = false;
    private boolean aeAfLocked = false;
    private float currentZoom = 1.0f;
    private float maxZoom = 4.0f;
    private Rect sensorRect;

    // Quality presets: {width, height, fps, bitrateBps}
    private final int[][] presets = {
            {1280, 720, 60, 5_000_000},
            {1920, 1080, 60, 8_000_000},
            {1920, 1080, 30, 5_000_000},
            {1280, 720, 30, 3_500_000}
    };
    private final String[] presetLabels = {"720p60", "1080p60", "1080p30", "720p30"};
    private int presetIndex = 0;

    private final Handler uiHandler = new Handler();
    private final Runnable telemetryTick = new Runnable() {
        @Override
        public void run() {
            if (streamer != null && streamer.isRunning()) {
                BatteryManager bm = (BatteryManager) getSystemService(Context.BATTERY_SERVICE);
                int pct = bm != null ? bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY) : 100;
                streamer.updateTelemetry(pct, String.format("%.1fx", currentZoom));
            }
            uiHandler.postDelayed(this, 3000);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        cameraManager = (CameraManager) getSystemService(Context.CAMERA_SERVICE);
        streamer = new CCamStreamer(this, new CCamStreamer.Listener() {
            @Override
            public void onConnectionState(boolean connected, String status) {
                runOnUiThread(() -> {
                    statusLabel.setText(status);
                    statusLabel.setTextColor(connected ? Color.parseColor("#34D399") : Color.parseColor("#FBBF24"));
                });
            }

            @Override
            public void onTallyChanged(int tallyState) {
                runOnUiThread(() -> updateTallyBorder(tallyState));
            }
        });

        buildUi();
        autoDiscoverStudio();

        List<String> perms = new ArrayList<>();
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            perms.add(Manifest.permission.CAMERA);
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            perms.add(Manifest.permission.RECORD_AUDIO);
        }
        if (Build.VERSION.SDK_INT >= 33 &&
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            perms.add(Manifest.permission.POST_NOTIFICATIONS);
        }
        if (!perms.isEmpty()) {
            requestPermissions(perms.toArray(new String[0]), REQ_CAMERA);
        }
        uiHandler.postDelayed(telemetryTick, 3000);
    }

    private void buildUi() {
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);

        previewView = new SurfaceView(this);
        previewView.getHolder().addCallback(this);
        root.addView(previewView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        // Tally border overlay (Green = Preview, Red = Program ON AIR)
        tallyBorder = new View(this);
        tallyBorder.setClickable(false);
        root.addView(tallyBorder, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        updateTallyBorder(0);

        // Top control bar
        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setPadding(24, 16, 24, 16);
        topBar.setBackgroundColor(Color.parseColor("#AA0B1120"));

        statusLabel = new TextView(this);
        statusLabel.setText("CricketCore Cam • Ready");
        statusLabel.setTextColor(Color.WHITE);
        statusLabel.setTextSize(14f);
        topBar.addView(statusLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        ipEdit = new EditText(this);
        ipEdit.setText(sp.getString("studio_ip", "192.168.1.100"));
        ipEdit.setHint("Studio IP");
        ipEdit.setTextColor(Color.WHITE);
        ipEdit.setHintTextColor(Color.GRAY);
        ipEdit.setSingleLine(true);
        ipEdit.setTextSize(13f);
        ipEdit.setBackgroundColor(Color.parseColor("#CC1E293B"));
        ipEdit.setPadding(14, 10, 14, 10);
        LinearLayout.LayoutParams ipLp = new LinearLayout.LayoutParams(280, LinearLayout.LayoutParams.WRAP_CONTENT);
        ipLp.setMargins(6, 0, 4, 0);
        topBar.addView(ipEdit, ipLp);

        portEdit = new EditText(this);
        portEdit.setText(String.valueOf(sp.getInt("studio_port", CCamStreamer.DEFAULT_STREAM_PORT)));
        portEdit.setHint("Port");
        portEdit.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        portEdit.setTextColor(Color.WHITE);
        portEdit.setHintTextColor(Color.GRAY);
        portEdit.setSingleLine(true);
        portEdit.setTextSize(13f);
        portEdit.setBackgroundColor(Color.parseColor("#CC1E293B"));
        portEdit.setPadding(12, 10, 12, 10);
        LinearLayout.LayoutParams portLp = new LinearLayout.LayoutParams(130, LinearLayout.LayoutParams.WRAP_CONTENT);
        portLp.setMargins(2, 0, 6, 0);
        topBar.addView(portEdit, portLp);

        Button scanBtn = makeBtn("Scan", "#334155");
        scanBtn.setOnClickListener(v -> autoDiscoverStudio());
        topBar.addView(scanBtn);

        Button usbBtn = makeBtn("USB", "#0284C7");
        usbBtn.setOnClickListener(v -> {
            ipEdit.setText("127.0.0.1");
            Toast.makeText(this, "USB Mode (127.0.0.1) — tap GO LIVE", Toast.LENGTH_SHORT).show();
        });
        topBar.addView(usbBtn);

        liveBtn = makeBtn("GO LIVE", "#059669");
        liveBtn.setOnClickListener(v -> toggleStreaming());
        topBar.addView(liveBtn);

        Button exitBtn = makeBtn("Exit", "#475569");
        exitBtn.setOnClickListener(v -> promptExitOrBackground());
        topBar.addView(exitBtn);

        FrameLayout.LayoutParams topLp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP);
        root.addView(topBar, topLp);

        // Bottom camera controls bar
        LinearLayout botBar = new LinearLayout(this);
        botBar.setOrientation(LinearLayout.HORIZONTAL);
        botBar.setGravity(Gravity.CENTER_VERTICAL);
        botBar.setPadding(24, 14, 24, 14);
        botBar.setBackgroundColor(Color.parseColor("#AA0B1120"));

        qualityBtn = makeBtn(presetLabels[presetIndex], "#1E293B");
        qualityBtn.setOnClickListener(v -> {
            presetIndex = (presetIndex + 1) % presets.length;
            qualityBtn.setText(presetLabels[presetIndex]);
            if (encoding) {
                stopStreaming();
                startStreaming();
            }
        });
        botBar.addView(qualityBtn);

        zoomBtn = makeBtn("Zoom 1.0x", "#1E293B");
        zoomBtn.setOnClickListener(v -> {
            float[] steps = {1.0f, 2.0f, 3.0f, 5.0f};
            float next = 1.0f;
            for (float s : steps) {
                if (s > currentZoom + 0.1f && s <= maxZoom) { next = s; break; }
            }
            applyZoom(next);
        });
        botBar.addView(zoomBtn);

        lockAeBtn = makeBtn("AE/AF Auto", "#1E293B");
        lockAeBtn.setOnClickListener(v -> {
            aeAfLocked = !aeAfLocked;
            lockAeBtn.setText(aeAfLocked ? "AE/AF LOCKED" : "AE/AF Auto");
            lockAeBtn.setBackgroundColor(Color.parseColor(aeAfLocked ? "#D97706" : "#1E293B"));
            updateCaptureRequest();
        });
        botBar.addView(lockAeBtn);

        Button flipBtn = makeBtn("Flip Cam", "#1E293B");
        flipBtn.setOnClickListener(v -> {
            useFrontCamera = !useFrontCamera;
            restartCamera();
        });
        botBar.addView(flipBtn);

        micBtn = makeBtn("Mic ON", "#059669");
        micBtn.setOnClickListener(v -> {
            micEnabled = !micEnabled;
            micBtn.setText(micEnabled ? "Mic ON" : "Mic OFF");
            micBtn.setBackgroundColor(Color.parseColor(micEnabled ? "#059669" : "#475569"));
            if (encoding) {
                if (micEnabled) startAudioCapture();
                else stopAudioCapture();
            }
        });
        botBar.addView(micBtn);

        modeBtn = makeBtn("Cam+Mic", "#0284C7");
        modeBtn.setOnClickListener(v -> {
            micOnlyMode = !micOnlyMode;
            modeBtn.setText(micOnlyMode ? "Mic Only" : "Cam+Mic");
            modeBtn.setBackgroundColor(Color.parseColor(micOnlyMode ? "#7C3AED" : "#0284C7"));
            if (micOnlyMode && !micEnabled) {
                micEnabled = true;
                micBtn.setText("Mic ON");
                micBtn.setBackgroundColor(Color.parseColor("#059669"));
            }
            if (encoding) {
                stopStreaming();
                startStreaming();
            }
        });
        botBar.addView(modeBtn);

        dimBtn = makeBtn("Dim Lock", "#334155");
        dimBtn.setOnClickListener(v -> setScreenDimmed(true));
        botBar.addView(dimBtn);

        FrameLayout.LayoutParams botLp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM);
        root.addView(botBar, botLp);

        // Battery-saving Dim / Touch Lock overlay (double-tap to wake)
        dimOverlay = new View(this);
        dimOverlay.setBackgroundColor(Color.parseColor("#E6000000"));
        dimOverlay.setVisibility(View.GONE);
        dimOverlay.setOnLongClickListener(v -> {
            setScreenDimmed(false);
            return true;
        });
        dimOverlay.setOnClickListener(v -> Toast.makeText(this, "Long-press to unlock screen", Toast.LENGTH_SHORT).show());
        root.addView(dimOverlay, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        scaleDetector = new ScaleGestureDetector(this, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
            @Override
            public boolean onScale(ScaleGestureDetector detector) {
                applyZoom(currentZoom * detector.getScaleFactor());
                return true;
            }
        });

        setContentView(root);
    }

    private Button makeBtn(String text, String hexBg) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setTextSize(12f);
        b.setAllCaps(false);
        b.setBackgroundColor(Color.parseColor(hexBg));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(8, 0, 8, 0);
        b.setLayoutParams(lp);
        b.setPadding(20, 10, 20, 10);
        return b;
    }

    private void setScreenDimmed(boolean dimmed) {
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.screenBrightness = dimmed ? 0.03f : WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE;
        getWindow().setAttributes(lp);
        dimOverlay.setVisibility(dimmed ? View.VISIBLE : View.GONE);
    }

    private void updateTallyBorder(int tallyState) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(Color.TRANSPARENT);
        if (tallyState == 2) {
            gd.setStroke(20, Color.parseColor("#EF4444")); // RED = ON AIR
        } else if (tallyState == 1) {
            gd.setStroke(14, Color.parseColor("#10B981")); // GREEN = PREVIEW
        } else {
            gd.setStroke(0, Color.TRANSPARENT);
        }
        tallyBorder.setBackground(gd);
    }

    private int parsedPort() {
        try {
            int p = Integer.parseInt(portEdit.getText().toString().trim());
            if (p >= 1024 && p <= 65535) return p;
        } catch (Exception ignored) {}
        return CCamStreamer.DEFAULT_STREAM_PORT;
    }

    private void autoDiscoverStudio() {
        statusLabel.setText("Scanning Wi-Fi for CricketCore Studio...");
        int curPort = parsedPort();
        int discPort = (curPort < 65535) ? (curPort + 1) : (curPort - 1);
        CCamStreamer.discoverStudio(discPort, (ip, port) -> runOnUiThread(() -> {
            ipEdit.setText(ip);
            portEdit.setText(String.valueOf(port));
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString("studio_ip", ip)
                    .putInt("studio_port", port)
                    .apply();
            statusLabel.setText("Found Studio @ " + ip + ":" + port + " — Tap GO LIVE");
            statusLabel.setTextColor(Color.parseColor("#38BDF8"));
        }));
    }

    private void toggleStreaming() {
        if (encoding) {
            stopStreaming();
        } else {
            startStreaming();
        }
    }

    private void startStreaming() {
        String host = ipEdit.getText().toString().trim();
        if (host.isEmpty()) {
            Toast.makeText(this, "Enter Studio IP or tap Scan / USB", Toast.LENGTH_SHORT).show();
            return;
        }
        int port = parsedPort();
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putString("studio_ip", host)
                .putInt("studio_port", port)
                .apply();

        int[] p = presets[presetIndex];
        int w = p[0], h = p[1], fps = p[2], bps = p[3];

        try {
            if (!micOnlyMode) {
                MediaFormat fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
                fmt.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
                fmt.setInteger(MediaFormat.KEY_BIT_RATE, bps);
                fmt.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
                fmt.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
                fmt.setInteger(MediaFormat.KEY_PRIORITY, 0); // Real-time
                if (Build.VERSION.SDK_INT >= 29) {
                    fmt.setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0);
                }
                if (Build.VERSION.SDK_INT >= 30) {
                    fmt.setInteger(MediaFormat.KEY_LATENCY, 1);
                }

                encoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
                encoder.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
                encoderSurface = encoder.createInputSurface();
                encoder.start();
            }
            encoding = true;

            streamer.start(host, port, micOnlyMode ? 0 : w, micOnlyMode ? 0 : h);

            if (!micOnlyMode) {
                encoderDrainThread = new Thread(this::drainEncoderLoop, "CCamEncoder");
                encoderDrainThread.start();
                createCameraSession();
            }
            if (micEnabled || micOnlyMode) {
                startAudioCapture();
            }

            // Start Foreground Service so Android keeps camera + mic alive when app is in background
            startForegroundKeepAlive("Streaming → " + host + ":" + port, micOnlyMode);

            liveBtn.setText("STOP");
            liveBtn.setBackgroundColor(Color.parseColor("#DC2626"));
        } catch (Exception e) {
            Toast.makeText(this, "Stream error: " + e.getMessage(), Toast.LENGTH_LONG).show();
            stopStreaming();
        }
    }

    private void startForegroundKeepAlive(String statusText, boolean micOnly) {
        try {
            Intent svc = new Intent(this, CamForegroundService.class);
            svc.putExtra(CamForegroundService.EXTRA_STATUS, statusText);
            svc.putExtra(CamForegroundService.EXTRA_MIC_ONLY, micOnly);
            if (Build.VERSION.SDK_INT >= 26) {
                startForegroundService(svc);
            } else {
                startService(svc);
            }
        } catch (Exception ignored) {
        }
    }

    private void stopForegroundKeepAlive() {
        try {
            stopService(new Intent(this, CamForegroundService.class));
        } catch (Exception ignored) {
        }
    }

    private void promptExitOrBackground() {
        if (encoding) {
            new AlertDialog.Builder(this)
                    .setTitle("CricketCore Cam is LIVE")
                    .setMessage("Do you want to keep streaming in the background or stop and exit?")
                    .setPositiveButton("Keep in Background", (d, w) -> {
                        startForegroundKeepAlive("Running in background → " + ipEdit.getText().toString().trim(), micOnlyMode);
                        Toast.makeText(this, "Running in background — tap notification to return", Toast.LENGTH_LONG).show();
                        moveTaskToBack(true);
                    })
                    .setNegativeButton("Stop & Exit", (d, w) -> {
                        stopStreaming();
                        closeCamera();
                        finish();
                    })
                    .setNeutralButton("Cancel", null)
                    .show();
        } else {
            new AlertDialog.Builder(this)
                    .setTitle("Exit CricketCore Cam")
                    .setMessage("Do you want to keep CricketCore Cam running in the background or exit?")
                    .setPositiveButton("Keep in Background", (d, w) -> moveTaskToBack(true))
                    .setNegativeButton("Exit", (d, w) -> {
                        closeCamera();
                        finish();
                    })
                    .setNeutralButton("Cancel", null)
                    .show();
        }
    }

    @Override
    public void onBackPressed() {
        promptExitOrBackground();
    }

    private void startAudioCapture() {
        if (audioCapturing) return;
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_CAMERA);
            return;
        }
        try {
            final int sampleRate = 48000;
            final int minBuf = AudioRecord.getMinBufferSize(
                    sampleRate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            final int bufBytes = Math.max(minBuf, 960 * 2 * 4); // >= 4x 20ms chunks
            audioRecord = new AudioRecord(
                    MediaRecorder.AudioSource.MIC,
                    sampleRate,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    bufBytes);
            if (audioRecord.getState() != AudioRecord.STATE_INITIALIZED) {
                audioRecord.release();
                audioRecord = null;
                return;
            }
            audioRecord.startRecording();
            audioCapturing = true;
            audioCaptureThread = new Thread(() -> {
                byte[] chunk = new byte[960 * 2]; // 20ms @ 48kHz mono 16-bit LE
                while (audioCapturing && audioRecord != null) {
                    int read = audioRecord.read(chunk, 0, chunk.length);
                    if (read > 0 && streamer != null && streamer.isRunning()) {
                        streamer.pushAudioPcm(chunk, read, System.nanoTime() / 1000L);
                    }
                }
            }, "CCamAudio");
            audioCaptureThread.start();
        } catch (Exception ignored) {
            stopAudioCapture();
        }
    }

    private void stopAudioCapture() {
        audioCapturing = false;
        if (audioRecord != null) {
            try { audioRecord.stop(); } catch (Exception ignored) {}
            try { audioRecord.release(); } catch (Exception ignored) {}
            audioRecord = null;
        }
        if (audioCaptureThread != null) {
            audioCaptureThread.interrupt();
            try { audioCaptureThread.join(500); } catch (InterruptedException ignored) {}
            audioCaptureThread = null;
        }
    }

    private void stopStreaming() {
        encoding = false;
        stopAudioCapture();
        stopForegroundKeepAlive();
        if (streamer != null) streamer.stop();
        if (encoderDrainThread != null) {
            encoderDrainThread.interrupt();
            try { encoderDrainThread.join(1000); } catch (InterruptedException ignored) {}
            encoderDrainThread = null;
        }
        if (encoder != null) {
            try { encoder.stop(); } catch (Exception ignored) {}
            try { encoder.release(); } catch (Exception ignored) {}
            encoder = null;
        }
        if (encoderSurface != null) {
            encoderSurface.release();
            encoderSurface = null;
        }
        liveBtn.setText("GO LIVE");
        liveBtn.setBackgroundColor(Color.parseColor("#059669"));
        updateTallyBorder(0);
        if (cameraDevice != null) createCameraSession();
    }

    private void drainEncoderLoop() {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        while (encoding && encoder != null) {
            try {
                int idx = encoder.dequeueOutputBuffer(info, 20_000);
                if (idx >= 0) {
                    ByteBuffer buf = encoder.getOutputBuffer(idx);
                    if (buf != null && info.size > 0) {
                        buf.position(info.offset);
                        buf.limit(info.offset + info.size);
                        byte[] bytes = new byte[info.size];
                        buf.get(bytes);

                        if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                            streamer.setSpsPps(bytes);
                        } else {
                            boolean isKey = (info.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0;
                            streamer.pushH264Frame(bytes, info.presentationTimeUs, isKey);
                        }
                    }
                    encoder.releaseOutputBuffer(idx, false);
                }
            } catch (Exception e) {
                if (!encoding) break;
            }
        }
    }

    private void applyZoom(float z) {
        currentZoom = Math.max(1.0f, Math.min(maxZoom, z));
        zoomBtn.setText(String.format("Zoom %.1fx", currentZoom));
        updateCaptureRequest();
    }

    private void updateCaptureRequest() {
        if (captureSession == null || previewBuilder == null) return;
        try {
            int fps = presets[presetIndex][2];
            previewBuilder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, new Range<>(fps, fps));
            previewBuilder.set(CaptureRequest.CONTROL_AE_LOCK, aeAfLocked);
            previewBuilder.set(CaptureRequest.CONTROL_AWB_LOCK, aeAfLocked);
            if (Build.VERSION.SDK_INT >= 30) {
                previewBuilder.set(CaptureRequest.CONTROL_ZOOM_RATIO, currentZoom);
            } else if (sensorRect != null && currentZoom > 1.0f) {
                int cw = (int) (sensorRect.width() / currentZoom);
                int ch = (int) (sensorRect.height() / currentZoom);
                int dx = (sensorRect.width() - cw) / 2;
                int dy = (sensorRect.height() - ch) / 2;
                previewBuilder.set(CaptureRequest.SCALER_CROP_REGION, new Rect(dx, dy, dx + cw, dy + ch));
            }
            captureSession.setRepeatingRequest(previewBuilder.build(), null, camHandler);
        } catch (Exception ignored) {
        }
    }

    private void openCamera() {
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return;
        startCamThread();
        try {
            String pickedId = null;
            int desiredFacing = useFrontCamera ? CameraCharacteristics.LENS_FACING_FRONT : CameraCharacteristics.LENS_FACING_BACK;
            for (String id : cameraManager.getCameraIdList()) {
                CameraCharacteristics cc = cameraManager.getCameraCharacteristics(id);
                Integer facing = cc.get(CameraCharacteristics.LENS_FACING);
                if (facing != null && facing == desiredFacing) {
                    pickedId = id;
                    Float mz = cc.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM);
                    maxZoom = (mz != null && mz > 1.0f) ? Math.min(mz, 8.0f) : 4.0f;
                    sensorRect = cc.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
                    break;
                }
            }
            if (pickedId == null) return;
            cameraManager.openCamera(pickedId, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice camera) {
                    cameraDevice = camera;
                    createCameraSession();
                }

                @Override
                public void onDisconnected(CameraDevice camera) {
                    camera.close();
                    cameraDevice = null;
                }

                @Override
                public void onError(CameraDevice camera, int error) {
                    camera.close();
                    cameraDevice = null;
                }
            }, camHandler);
        } catch (CameraAccessException ignored) {
        }
    }

    private void createCameraSession() {
        if (cameraDevice == null) return;
        try {
            if (captureSession != null) {
                try { captureSession.close(); } catch (Exception ignored) {}
                captureSession = null;
            }
            List<Surface> targets = new ArrayList<>();
            previewBuilder = cameraDevice.createCaptureRequest(
                    encoding ? CameraDevice.TEMPLATE_RECORD : CameraDevice.TEMPLATE_PREVIEW);
            if (previewSurfaceReady && previewView.getHolder().getSurface() != null &&
                    previewView.getHolder().getSurface().isValid()) {
                Surface previewSurf = previewView.getHolder().getSurface();
                targets.add(previewSurf);
                previewBuilder.addTarget(previewSurf);
            }
            if (encoding && encoderSurface != null) {
                targets.add(encoderSurface);
                previewBuilder.addTarget(encoderSurface);
            }
            if (targets.isEmpty()) return;
            cameraDevice.createCaptureSession(targets, new CameraCaptureSession.StateCallback() {
                @Override
                public void onConfigured(CameraCaptureSession session) {
                    captureSession = session;
                    updateCaptureRequest();
                }

                @Override
                public void onConfigureFailed(CameraCaptureSession session) {}
            }, camHandler);
        } catch (Exception ignored) {
        }
    }

    private void closeCamera() {
        if (captureSession != null) {
            try { captureSession.close(); } catch (Exception ignored) {}
            captureSession = null;
        }
        if (cameraDevice != null) {
            cameraDevice.close();
            cameraDevice = null;
        }
        stopCamThread();
    }

    private void restartCamera() {
        closeCamera();
        openCamera();
    }

    private void startCamThread() {
        if (camThread != null) return;
        camThread = new HandlerThread("CCamCamera2");
        camThread.start();
        camHandler = new Handler(camThread.getLooper());
    }

    private void stopCamThread() {
        if (camThread != null) {
            camThread.quitSafely();
            try { camThread.join(1000); } catch (InterruptedException ignored) {}
            camThread = null;
            camHandler = null;
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (scaleDetector != null) scaleDetector.onTouchEvent(event);
        return super.onTouchEvent(event);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        previewSurfaceReady = true;
        if (cameraDevice == null) {
            openCamera();
        } else {
            // Returning from background while still streaming — re-attach preview without dropping the stream!
            createCameraSession();
        }
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        previewSurfaceReady = false;
        if (encoding && !micOnlyMode) {
            // Keep Camera2 -> MediaCodec running in the background with only encoderSurface attached!
            createCameraSession();
        } else if (!encoding) {
            closeCamera();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        if (requestCode == REQ_CAMERA && grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
            openCamera();
        }
    }

    @Override
    protected void onDestroy() {
        uiHandler.removeCallbacks(telemetryTick);
        stopStreaming();
        closeCamera();
        super.onDestroy();
    }
}
