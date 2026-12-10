package pro.cricketcore.cam.pro;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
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
import android.view.OrientationEventListener;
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
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final int REQ_CAMERA = 101;
    private static final String PREFS = "cc_cam_pro_prefs";
    private static final float TOTAL_MAX_ZOOM = 20.0f;

    private SurfaceView previewView;
    private View tallyBorder;
    private TextView statusLabel;
    private EditText ipEdit;
    private EditText portEdit;
    private Button liveBtn;
    private Button qualityBtn;
    private Button lockAeBtn;
    private Button zoomBtn;
    private Button enhanceBtn;
    private Button brightBtn;
    private Button orientBtn;
    private Button micBtn;
    private Button modeBtn;
    private Button dimBtn;
    private SeekBar zoomSlider;
    private View dimOverlay;

    private CameraManager cameraManager;
    private CameraDevice cameraDevice;
    private CameraCaptureSession captureSession;
    private CaptureRequest.Builder previewBuilder;
    private HandlerThread camThread;
    private Handler camHandler;

    private ProVideoPipeline glPipeline;
    private Surface glCameraInputSurface;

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
    private int previewW = 1280;
    private int previewH = 720;

    private CCamStreamer streamer;
    private ScaleGestureDetector scaleDetector;

    private boolean useFrontCamera = false;
    private boolean portraitMode = false;
    private boolean aeAfLocked = false;
    private OrientationEventListener orientListener;
    private float currentZoom = 1.0f;
    private float hwMinZoom = 1.0f;
    private float hwMaxZoom = 8.0f;
    private Rect sensorRect;
    private boolean supportsOis = false;
    private boolean supportsEis = false;

    private int enhanceMode = ProVideoPipeline.ENHANCE_SUPER_RES;
    private final float[] brightnessSteps = {0.0f, 0.08f, 0.16f, 0.25f, -0.08f};
    private final String[] brightnessLabels = {"Bright 0", "Bright +1", "Bright +2", "Bright +3", "Bright -1"};
    private int brightnessIdx = 0;

    // Quality presets: {width, height, fps, bitrateBps}
    private final int[][] presets = {
            {1280, 720, 60, 5_500_000},
            {1920, 1080, 60, 8_500_000},
            {1920, 1080, 30, 5_500_000},
            {1280, 720, 30, 3_800_000}
    };
    private final String[] presetLabels = {"720p60", "1080p60", "1080p30", "720p30"};
    private int presetIndex = 1; // Default 1080p60 for maximum zoom sharpness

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

        orientListener = new OrientationEventListener(this) {
            @Override
            public void onOrientationChanged(int orientation) {
                syncDisplayRotationToPipeline();
            }
        };
        if (orientListener.canDetectOrientation()) orientListener.enable();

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
        topBar.setPadding(20, 12, 20, 12);
        topBar.setBackgroundColor(Color.parseColor("#AA0B1120"));

        statusLabel = new TextView(this);
        statusLabel.setText("CricketCore Cam PRO • Super-Res Ready");
        statusLabel.setTextColor(Color.parseColor("#38BDF8"));
        statusLabel.setTextSize(13f);
        topBar.addView(statusLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        ipEdit = new EditText(this);
        ipEdit.setText(sp.getString("studio_ip", "192.168.1.100"));
        ipEdit.setHint("Studio IP");
        ipEdit.setTextColor(Color.WHITE);
        ipEdit.setHintTextColor(Color.GRAY);
        ipEdit.setSingleLine(true);
        ipEdit.setTextSize(12f);
        ipEdit.setBackgroundColor(Color.parseColor("#CC1E293B"));
        ipEdit.setPadding(12, 8, 12, 8);
        LinearLayout.LayoutParams ipLp = new LinearLayout.LayoutParams(250, LinearLayout.LayoutParams.WRAP_CONTENT);
        ipLp.setMargins(6, 0, 4, 0);
        topBar.addView(ipEdit, ipLp);

        portEdit = new EditText(this);
        portEdit.setText(String.valueOf(sp.getInt("studio_port", CCamStreamer.DEFAULT_STREAM_PORT)));
        portEdit.setHint("Port");
        portEdit.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        portEdit.setTextColor(Color.WHITE);
        portEdit.setHintTextColor(Color.GRAY);
        portEdit.setSingleLine(true);
        portEdit.setTextSize(12f);
        portEdit.setBackgroundColor(Color.parseColor("#CC1E293B"));
        portEdit.setPadding(10, 8, 10, 8);
        LinearLayout.LayoutParams portLp = new LinearLayout.LayoutParams(115, LinearLayout.LayoutParams.WRAP_CONTENT);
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

        // Bottom container: Smooth 1x..20x Zoom Slider + Camera & Enhancement Controls
        LinearLayout bottomWrap = new LinearLayout(this);
        bottomWrap.setOrientation(LinearLayout.VERTICAL);
        bottomWrap.setBackgroundColor(Color.parseColor("#AA0B1120"));
        bottomWrap.setPadding(16, 6, 16, 10);

        LinearLayout zoomRow = new LinearLayout(this);
        zoomRow.setOrientation(LinearLayout.HORIZONTAL);
        zoomRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView zoomMinLbl = new TextView(this);
        zoomMinLbl.setText("1x");
        zoomMinLbl.setTextColor(Color.parseColor("#94A3B8"));
        zoomMinLbl.setTextSize(11f);
        zoomSlider = new SeekBar(this);
        zoomSlider.setMax(190); // 1.0x .. 20.0x in 0.1x steps
        zoomSlider.setProgress(0);
        zoomSlider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int progress, boolean fromUser) {
                if (fromUser) {
                    applyZoom(1.0f + (progress / 10.0f));
                }
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override public void onStopTrackingTouch(SeekBar sb) {}
        });
        TextView zoomMaxLbl = new TextView(this);
        zoomMaxLbl.setText("20x");
        zoomMaxLbl.setTextColor(Color.parseColor("#38BDF8"));
        zoomMaxLbl.setTextSize(11f);
        zoomRow.addView(zoomMinLbl);
        zoomRow.addView(zoomSlider, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        zoomRow.addView(zoomMaxLbl);
        bottomWrap.addView(zoomRow);

        LinearLayout botBar = new LinearLayout(this);
        botBar.setOrientation(LinearLayout.HORIZONTAL);
        botBar.setGravity(Gravity.CENTER_VERTICAL);
        botBar.setPadding(0, 6, 0, 0);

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

        zoomBtn = makeBtn("Zoom 1.0x", "#0F766E");
        zoomBtn.setOnClickListener(v -> {
            float[] steps = {1.0f, 2.0f, 3.0f, 5.0f, 10.0f, 15.0f, 20.0f};
            float next = 1.0f;
            for (float s : steps) {
                if (s > currentZoom + 0.15f && s <= TOTAL_MAX_ZOOM) { next = s; break; }
            }
            applyZoom(next);
        });
        botBar.addView(zoomBtn);

        enhanceBtn = makeBtn("Super-Res ON", "#7C3AED");
        enhanceBtn.setOnClickListener(v -> {
            enhanceMode = (enhanceMode + 1) % 3;
            applyEnhanceUiAndPipeline();
        });
        botBar.addView(enhanceBtn);

        brightBtn = makeBtn(brightnessLabels[brightnessIdx], "#1E293B");
        brightBtn.setOnClickListener(v -> {
            brightnessIdx = (brightnessIdx + 1) % brightnessSteps.length;
            brightBtn.setText(brightnessLabels[brightnessIdx]);
            brightBtn.setBackgroundColor(Color.parseColor(brightnessIdx == 0 ? "#1E293B" : "#D97706"));
            if (glPipeline != null) {
                glPipeline.setBrightness(brightnessSteps[brightnessIdx]);
            }
        });
        botBar.addView(brightBtn);

        orientBtn = makeBtn("Land", "#0284C7");
        orientBtn.setOnClickListener(v -> {
            portraitMode = !portraitMode;
            orientBtn.setText(portraitMode ? "Port" : "Land");
            orientBtn.setBackgroundColor(Color.parseColor(portraitMode ? "#7C3AED" : "#0284C7"));
            setRequestedOrientation(portraitMode
                    ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                    : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
            uiHandler.postDelayed(this::syncDisplayRotationToPipeline, 150);
            if (encoding) {
                stopStreaming();
                startStreaming();
            }
        });
        botBar.addView(orientBtn);

        lockAeBtn = makeBtn("AE/AF Auto", "#1E293B");
        lockAeBtn.setOnClickListener(v -> {
            aeAfLocked = !aeAfLocked;
            lockAeBtn.setText(aeAfLocked ? "AE/AF LOCK" : "AE/AF Auto");
            lockAeBtn.setBackgroundColor(Color.parseColor(aeAfLocked ? "#D97706" : "#1E293B"));
            updateCaptureRequest();
        });
        botBar.addView(lockAeBtn);

        Button flipBtn = makeBtn("Flip", "#1E293B");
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

        dimBtn = makeBtn("Dim", "#334155");
        dimBtn.setOnClickListener(v -> setScreenDimmed(true));
        botBar.addView(dimBtn);

        bottomWrap.addView(botBar);

        FrameLayout.LayoutParams botLp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM);
        root.addView(bottomWrap, botLp);

        // Battery-saving Dim / Touch Lock overlay (long-press to wake)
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

    private void applyEnhanceUiAndPipeline() {
        if (enhanceMode == ProVideoPipeline.ENHANCE_SUPER_RES) {
            enhanceBtn.setText("Super-Res ON");
            enhanceBtn.setBackgroundColor(Color.parseColor("#7C3AED"));
        } else if (enhanceMode == ProVideoPipeline.ENHANCE_GPU_SHARP) {
            enhanceBtn.setText("GPU Sharp");
            enhanceBtn.setBackgroundColor(Color.parseColor("#0284C7"));
        } else {
            enhanceBtn.setText("Enhance OFF");
            enhanceBtn.setBackgroundColor(Color.parseColor("#334155"));
        }
        if (glPipeline != null) {
            glPipeline.setEnhanceMode(enhanceMode);
            // Automatically scale sharpness/denoise gently when zoomed past 4x
            float zoomBoost = Math.min(1.0f, Math.max(0.0f, (currentZoom - 2.0f) / 14.0f));
            glPipeline.setSharpness(0.75f + 0.55f * zoomBoost);
            glPipeline.setDenoise(0.35f + 0.45f * zoomBoost);
        }
    }

    private Button makeBtn(String text, String hexBg) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setTextSize(11f);
        b.setAllCaps(false);
        b.setBackgroundColor(Color.parseColor(hexBg));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(5, 0, 5, 0);
        b.setLayoutParams(lp);
        b.setPadding(14, 8, 14, 8);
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
        int w = portraitMode ? p[1] : p[0];
        int h = portraitMode ? p[0] : p[1];
        int fps = p[2], bps = p[3];

        try {
            if (!micOnlyMode) {
                MediaFormat fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
                fmt.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
                fmt.setInteger(MediaFormat.KEY_BIT_RATE, bps);
                fmt.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
                fmt.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
                fmt.setInteger(MediaFormat.KEY_PRIORITY, 0);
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

                // Attach encoder surface to our live GLES 3.0 enhancement pipeline!
                if (glPipeline != null) {
                    glPipeline.setEncoderSurface(encoderSurface, w, h);
                }
            }
            encoding = true;
            streamer.start(host, port, micOnlyMode ? 0 : w, micOnlyMode ? 0 : h);

            if (!micOnlyMode) {
                encoderDrainThread = new Thread(this::drainEncoderLoop, "CCamProEncoder");
                encoderDrainThread.start();
            }
            if (micEnabled || micOnlyMode) {
                startAudioCapture();
            }

            startForegroundKeepAlive("Streaming PRO → " + host + ":" + port, micOnlyMode);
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
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc);
            else startService(svc);
        } catch (Exception ignored) {}
    }

    private void stopForegroundKeepAlive() {
        try { stopService(new Intent(this, CamForegroundService.class)); } catch (Exception ignored) {}
    }

    private void promptExitOrBackground() {
        if (encoding) {
            new AlertDialog.Builder(this)
                    .setTitle("CricketCore Cam Pro is LIVE")
                    .setMessage("Keep streaming in the background or stop and exit?")
                    .setPositiveButton("Keep in Background", (d, w) -> {
                        startForegroundKeepAlive("Running in background → " + ipEdit.getText().toString().trim(), micOnlyMode);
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
                    .setTitle("Exit CricketCore Cam Pro")
                    .setMessage("Keep running in background or exit?")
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
            final int bufBytes = Math.max(minBuf, 960 * 2 * 4);
            audioRecord = new AudioRecord(
                    MediaRecorder.AudioSource.MIC, sampleRate,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, bufBytes);
            if (audioRecord.getState() != AudioRecord.STATE_INITIALIZED) {
                audioRecord.release();
                audioRecord = null;
                return;
            }
            audioRecord.startRecording();
            audioCapturing = true;
            audioCaptureThread = new Thread(() -> {
                byte[] chunk = new byte[960 * 2];
                while (audioCapturing && audioRecord != null) {
                    int read = audioRecord.read(chunk, 0, chunk.length);
                    if (read > 0 && streamer != null && streamer.isRunning()) {
                        streamer.pushAudioPcm(chunk, read, System.nanoTime() / 1000L);
                    }
                }
            }, "CCamProAudio");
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
        if (glPipeline != null) {
            glPipeline.setEncoderSurface(null, 0, 0);
        }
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
        currentZoom = Math.max(1.0f, Math.min(TOTAL_MAX_ZOOM, z));
        // Use phone's full hardware optical/telephoto zoom first, then extend seamlessly with GPU digital zoom up to 20x
        float hwZoom = Math.min(currentZoom, hwMaxZoom);
        float extraDigitalZoom = (currentZoom > hwMaxZoom && hwMaxZoom >= 1.0f) ? (currentZoom / hwMaxZoom) : 1.0f;
        if (glPipeline != null) {
            glPipeline.setDigitalZoom(extraDigitalZoom);
            float zoomBoost = Math.min(1.0f, Math.max(0.0f, (currentZoom - 2.0f) / 14.0f));
            glPipeline.setSharpness(0.75f + 0.55f * zoomBoost);
            glPipeline.setDenoise(0.35f + 0.45f * zoomBoost);
        }
        updateCaptureRequest(hwZoom);
        final float uiZoom = currentZoom;
        runOnUiThread(() -> {
            if (zoomBtn != null) zoomBtn.setText(String.format("Zoom %.1fx", uiZoom));
            if (zoomSlider != null) {
                int prog = Math.max(0, Math.min(190, Math.round((uiZoom - 1.0f) * 10.0f)));
                if (zoomSlider.getProgress() != prog) zoomSlider.setProgress(prog);
            }
        });
    }

    private void updateCaptureRequest() {
        updateCaptureRequest(Math.min(currentZoom, hwMaxZoom));
    }

    private void updateCaptureRequest(float hwZoom) {
        if (captureSession == null || previewBuilder == null) return;
        try {
            int fps = presets[presetIndex][2];
            previewBuilder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, new Range<>(fps, fps));
            previewBuilder.set(CaptureRequest.CONTROL_AE_LOCK, aeAfLocked);
            previewBuilder.set(CaptureRequest.CONTROL_AWB_LOCK, aeAfLocked);

            // Hardware ISP quality sharpening, noise reduction, and OIS/EIS stabilization
            previewBuilder.set(CaptureRequest.EDGE_MODE, CaptureRequest.EDGE_MODE_HIGH_QUALITY);
            previewBuilder.set(CaptureRequest.NOISE_REDUCTION_MODE, CaptureRequest.NOISE_REDUCTION_MODE_HIGH_QUALITY);
            if (supportsOis) {
                previewBuilder.set(CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE,
                        CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_ON);
            }
            if (supportsEis) {
                previewBuilder.set(CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE,
                        CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON);
            }

            if (Build.VERSION.SDK_INT >= 30) {
                float clamped = Math.max(hwMinZoom, Math.min(hwMaxZoom, hwZoom));
                previewBuilder.set(CaptureRequest.CONTROL_ZOOM_RATIO, clamped);
            } else if (sensorRect != null && hwZoom > 1.0f) {
                int cw = (int) (sensorRect.width() / hwZoom);
                int ch = (int) (sensorRect.height() / hwZoom);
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
                    if (Build.VERSION.SDK_INT >= 30) {
                        Range<Float> zRange = cc.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE);
                        if (zRange != null) {
                            hwMinZoom = Math.max(0.5f, zRange.getLower());
                            hwMaxZoom = Math.min(TOTAL_MAX_ZOOM, Math.max(1.0f, zRange.getUpper()));
                        }
                    } else {
                        Float mz = cc.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM);
                        hwMaxZoom = (mz != null && mz > 1.0f) ? Math.min(mz, TOTAL_MAX_ZOOM) : 4.0f;
                    }
                    sensorRect = cc.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);

                    supportsOis = false;
                    int[] oisModes = cc.get(CameraCharacteristics.LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION);
                    if (oisModes != null) {
                        for (int m : oisModes) {
                            if (m == CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_ON) supportsOis = true;
                        }
                    }
                    supportsEis = false;
                    int[] eisModes = cc.get(CameraCharacteristics.CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES);
                    if (eisModes != null) {
                        for (int m : eisModes) {
                            if (m == CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON) supportsEis = true;
                        }
                    }
                    break;
                }
            }
            if (pickedId == null) return;

            if (glPipeline == null) {
                glPipeline = new ProVideoPipeline();
                glCameraInputSurface = glPipeline.start(1920, 1080);
                glPipeline.setEnhanceMode(enhanceMode);
                glPipeline.setBrightness(brightnessSteps[brightnessIdx]);
                syncDisplayRotationToPipeline();
                if (previewSurfaceReady && previewView.getHolder().getSurface() != null &&
                        previewView.getHolder().getSurface().isValid()) {
                    glPipeline.setPreviewSurface(previewView.getHolder().getSurface(), previewW, previewH);
                }
            }
            if (glCameraInputSurface == null) {
                runOnUiThread(() -> statusLabel.setText("GPU pipeline init failed"));
                return;
            }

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
        } catch (Exception e) {
            runOnUiThread(() -> statusLabel.setText("Camera error: " + e.getMessage()));
        }
    }

    private void createCameraSession() {
        if (cameraDevice == null || glCameraInputSurface == null) return;
        try {
            if (captureSession != null) {
                try { captureSession.close(); } catch (Exception ignored) {}
                captureSession = null;
            }
            previewBuilder = cameraDevice.createCaptureRequest(CameraDevice.TEMPLATE_RECORD);
            previewBuilder.addTarget(glCameraInputSurface);
            cameraDevice.createCaptureSession(
                    Collections.singletonList(glCameraInputSurface),
                    new CameraCaptureSession.StateCallback() {
                        @Override
                        public void onConfigured(CameraCaptureSession session) {
                            captureSession = session;
                            applyZoom(currentZoom);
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
        if (glPipeline != null) {
            glPipeline.release();
            glPipeline = null;
            glCameraInputSurface = null;
        }
        stopCamThread();
    }

    private void restartCamera() {
        closeCamera();
        openCamera();
    }

    private void startCamThread() {
        if (camThread != null) return;
        camThread = new HandlerThread("CCamProCamera2");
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
        previewW = Math.max(1, previewView.getWidth());
        previewH = Math.max(1, previewView.getHeight());
        if (glPipeline != null) {
            glPipeline.setPreviewSurface(holder.getSurface(), previewW, previewH);
        }
        if (cameraDevice == null) {
            openCamera();
        }
    }

    private void syncDisplayRotationToPipeline() {
        if (glPipeline == null) return;
        int rot = Surface.ROTATION_90;
        try {
            if (Build.VERSION.SDK_INT >= 30 && getDisplay() != null) {
                rot = getDisplay().getRotation();
            } else {
                rot = getWindowManager().getDefaultDisplay().getRotation();
            }
        } catch (Exception ignored) {}
        int deg = 0;
        if (rot == Surface.ROTATION_90) deg = 90;
        else if (rot == Surface.ROTATION_180) deg = 180;
        else if (rot == Surface.ROTATION_270) deg = 270;
        glPipeline.setDisplayRotationDegrees(deg);
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        syncDisplayRotationToPipeline();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        previewW = Math.max(1, width);
        previewH = Math.max(1, height);
        syncDisplayRotationToPipeline();
        if (glPipeline != null && holder.getSurface().isValid()) {
            glPipeline.setPreviewSurface(holder.getSurface(), previewW, previewH);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        previewSurfaceReady = false;
        if (glPipeline != null) {
            glPipeline.setPreviewSurface(null, 0, 0);
        }
        if (!encoding) {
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
        if (orientListener != null) orientListener.disable();
        uiHandler.removeCallbacks(telemetryTick);
        stopStreaming();
        closeCamera();
        super.onDestroy();
    }
}
