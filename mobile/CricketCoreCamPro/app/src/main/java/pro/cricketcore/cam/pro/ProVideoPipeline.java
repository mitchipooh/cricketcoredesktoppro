package pro.cricketcore.cam.pro;

import android.graphics.SurfaceTexture;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES30;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Dual-output OpenGL ES 3.0 GPU Enhancement & Super-Resolution Pipeline:
 *   Camera2 -> SurfaceTexture (OES) -> GLES 3.0 Shader -> Preview SurfaceView + MediaCodec Encoder Surface
 *
 * Ensures the camera operator sees the EXACT zoomed, denoised, sharpened, brightened, and
 * edge-reconstructed super-res image live on the phone screen BEFORE and DURING streaming.
 */
public class ProVideoPipeline implements SurfaceTexture.OnFrameAvailableListener {
    public static final int ENHANCE_OFF = 0;
    public static final int ENHANCE_GPU_SHARP = 1;
    public static final int ENHANCE_SUPER_RES = 2;

    private static final String VERT_SHADER =
            "#version 300 es\n" +
            "layout(location = 0) in vec2 aPos;\n" +
            "layout(location = 1) in vec2 aUv;\n" +
            "uniform mat4 uTexMatrix;\n" +
            "uniform float uDigitalZoom;\n" +
            "out vec2 vUv;\n" +
            "void main() {\n" +
            "    gl_Position = vec4(aPos, 0.0, 1.0);\n" +
            "    vec2 centered = (aUv - 0.5) / max(1.0, uDigitalZoom) + 0.5;\n" +
            "    vec4 transformed = uTexMatrix * vec4(centered, 0.0, 1.0);\n" +
            "    vUv = transformed.xy;\n" +
            "}\n";

    // Edge-Adaptive Spatial Upsampling (EASU-style 12-tap directional reconstruction)
    // + Edge-Preserving Bilateral Denoise + AMD Contrast Adaptive Sharpening (CAS)
    // + Brightness / Contrast / Vibrance
    private static final String FRAG_SHADER =
            "#version 300 es\n" +
            "#extension GL_OES_EGL_image_external_essl3 : require\n" +
            "precision highp float;\n" +
            "uniform samplerExternalOES uTex;\n" +
            "uniform vec2 uTexelSize;\n" +
            "uniform int uEnhanceMode;\n" +       // 0 = Off, 1 = GPU Sharp, 2 = Super-Res (EASU + RCAS)
            "uniform float uSharpness;\n" +      // 0.0 .. 1.5
            "uniform float uDenoise;\n" +        // 0.0 .. 1.0
            "uniform float uBrightness;\n" +     // -0.35 .. +0.35
            "uniform float uContrast;\n" +       // 0.75 .. 1.45
            "uniform float uDigitalZoom;\n" +    // >= 1.0
            "in vec2 vUv;\n" +
            "out vec4 fragColor;\n" +
            "\n" +
            "float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n" +
            "\n" +
            "vec3 sampleClamp(vec2 uv) {\n" +
            "    return texture(uTex, clamp(uv, vec2(0.001), vec2(0.999))).rgb;\n" +
            "}\n" +
            "\n" +
            "// Fast 5-tap edge-preserving denoise (removes zoom grain without blurring crisp edges)\n" +
            "vec3 edgeDenoise(vec2 uv, vec2 t, float strength) {\n" +
            "    vec3 c  = sampleClamp(uv);\n" +
            "    if (strength <= 0.01) return c;\n" +
            "    vec3 n  = sampleClamp(uv + vec2(0.0, -t.y));\n" +
            "    vec3 s  = sampleClamp(uv + vec2(0.0,  t.y));\n" +
            "    vec3 w  = sampleClamp(uv + vec2(-t.x, 0.0));\n" +
            "    vec3 e  = sampleClamp(uv + vec2( t.x, 0.0));\n" +
            "    float sigma = mix(0.025, 0.11, strength);\n" +
            "    float inv2s = 1.0 / max(0.0001, 2.0 * sigma * sigma);\n" +
            "    float wn = exp(-dot(n - c, n - c) * inv2s);\n" +
            "    float ws = exp(-dot(s - c, s - c) * inv2s);\n" +
            "    float ww = exp(-dot(w - c, w - c) * inv2s);\n" +
            "    float we = exp(-dot(e - c, e - c) * inv2s);\n" +
            "    float wSum = 1.0 + wn + ws + ww + we;\n" +
            "    vec3 avg = (c + n * wn + s * ws + w * ww + e * we) / wSum;\n" +
            "    return mix(c, avg, strength * 0.85);\n" +
            "}\n" +
            "\n" +
            "// Directional edge-adaptive reconstruction + Robust Contrast Adaptive Sharpening (RCAS)\n" +
            "vec3 superResReconstruct(vec2 uv, vec2 t, float sharpAmt, float denoiseAmt, float dZoom) {\n" +
            "    // Step scales gently with digital zoom so pixel reconstruction targets actual source texels\n" +
            "    vec2 stepT = t * clamp(sqrt(dZoom), 1.0, 2.5);\n" +
            "    vec3 c  = edgeDenoise(uv, stepT, denoiseAmt);\n" +
            "    vec3 n  = sampleClamp(uv + vec2(0.0, -stepT.y));\n" +
            "    vec3 s  = sampleClamp(uv + vec2(0.0,  stepT.y));\n" +
            "    vec3 w  = sampleClamp(uv + vec2(-stepT.x, 0.0));\n" +
            "    vec3 e  = sampleClamp(uv + vec2( stepT.x, 0.0));\n" +
            "    vec3 nw = sampleClamp(uv + vec2(-stepT.x, -stepT.y));\n" +
            "    vec3 ne = sampleClamp(uv + vec2( stepT.x, -stepT.y));\n" +
            "    vec3 sw = sampleClamp(uv + vec2(-stepT.x,  stepT.y));\n" +
            "    vec3 se = sampleClamp(uv + vec2( stepT.x,  stepT.y));\n" +
            "\n" +
            "    // Estimate local edge direction (Sobel gradient) to reconstruct crisp lines along edges\n" +
            "    float gx = (luma(ne) + 2.0 * luma(e) + luma(se)) - (luma(nw) + 2.0 * luma(w) + luma(sw));\n" +
            "    float gy = (luma(sw) + 2.0 * luma(s) + luma(se)) - (luma(nw) + 2.0 * luma(n) + luma(ne));\n" +
            "    float edgeMag = length(vec2(gx, gy));\n" +
            "    vec2 tangent = (edgeMag > 0.015) ? normalize(vec2(-gy, gx)) : vec2(0.0);\n" +
            "    vec3 alongA = sampleClamp(uv + tangent * stepT * 0.65);\n" +
            "    vec3 alongB = sampleClamp(uv - tangent * stepT * 0.65);\n" +
            "    vec3 dirSmooth = 0.5 * c + 0.25 * (alongA + alongB);\n" +
            "    // Blend directional smoothing on strong edges to eliminate stair-stepping/pixelation\n" +
            "    float edgeBlend = smoothstep(0.04, 0.28, edgeMag) * 0.42;\n" +
            "    vec3 base = mix(c, dirSmooth, edgeBlend);\n" +
            "\n" +
            "    // RCAS (halo-free contrast adaptive sharpening)\n" +
            "    vec3 mn = min(min(min(n, s), min(w, e)), base);\n" +
            "    vec3 mx = max(max(max(n, s), max(w, e)), base);\n" +
            "    vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(0.001)), 0.0, 1.0);\n" +
            "    amp = sqrt(amp);\n" +
            "    float peak = -1.0 / mix(8.0, 4.2, clamp(sharpAmt, 0.0, 1.0));\n" +
            "    vec3 weight = amp * peak;\n" +
            "    vec3 sharp = (base + (n + s + w + e) * weight) / (1.0 + 4.0 * weight);\n" +
            "    // Extra fine-detail micro-contrast pop when zoomed past optical range\n" +
            "    vec3 blur8 = (n + s + w + e + nw + ne + sw + se) * 0.125;\n" +
            "    vec3 detail = base - blur8;\n" +
            "    float detailGain = clamp(sharpAmt * 0.45 * (1.0 + 0.25 * (dZoom - 1.0)), 0.0, 0.85);\n" +
            "    return clamp(sharp + detail * detailGain, 0.0, 1.0);\n" +
            "}\n" +
            "\n" +
            "void main() {\n" +
            "    vec3 col;\n" +
            "    if (uEnhanceMode == 2) {\n" +
            "        col = superResReconstruct(vUv, uTexelSize, uSharpness, uDenoise, uDigitalZoom);\n" +
            "    } else if (uEnhanceMode == 1) {\n" +
            "        vec3 base = edgeDenoise(vUv, uTexelSize, uDenoise * 0.65);\n" +
            "        vec3 n = sampleClamp(vUv + vec2(0.0, -uTexelSize.y));\n" +
            "        vec3 s = sampleClamp(vUv + vec2(0.0,  uTexelSize.y));\n" +
            "        vec3 w = sampleClamp(vUv + vec2(-uTexelSize.x, 0.0));\n" +
            "        vec3 e = sampleClamp(vUv + vec2( uTexelSize.x, 0.0));\n" +
            "        vec3 mn = min(min(min(n, s), min(w, e)), base);\n" +
            "        vec3 mx = max(max(max(n, s), max(w, e)), base);\n" +
            "        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(0.001)), 0.0, 1.0));\n" +
            "        float peak = -1.0 / mix(8.0, 5.0, clamp(uSharpness, 0.0, 1.0));\n" +
            "        vec3 wt = amp * peak;\n" +
            "        col = clamp((base + (n + s + w + e) * wt) / (1.0 + 4.0 * wt), 0.0, 1.0);\n" +
            "    } else {\n" +
            "        col = sampleClamp(vUv);\n" +
            "    }\n" +
            "\n" +
            "    // Brightness + Contrast + gentle broadcast vibrance\n" +
            "    col = (col - 0.5) * uContrast + 0.5 + vec3(uBrightness);\n" +
            "    float l = luma(col);\n" +
            "    col = mix(vec3(l), col, 1.08);\n" +
            "    fragColor = vec4(clamp(col, 0.0, 1.0), 1.0);\n" +
            "}\n";

    private static final float[] QUAD_VERTS = {
            -1f, -1f, 0f, 0f,
             1f, -1f, 1f, 0f,
            -1f,  1f, 0f, 1f,
             1f,  1f, 1f, 1f
    };

    private HandlerThread glThread;
    private Handler glHandler;

    private EGLDisplay eglDisplay = EGL14.EGL_NO_DISPLAY;
    private EGLContext eglContext = EGL14.EGL_NO_CONTEXT;
    private EGLConfig eglConfig;
    private EGLSurface dummySurface = EGL14.EGL_NO_SURFACE;
    private EGLSurface previewEglSurface = EGL14.EGL_NO_SURFACE;
    private EGLSurface encoderEglSurface = EGL14.EGL_NO_SURFACE;

    private int previewWidth = 1280;
    private int previewHeight = 720;
    private int encoderWidth = 1280;
    private int encoderHeight = 720;
    private int inputWidth = 1920;
    private int inputHeight = 1080;

    private int programId = 0;
    private int oesTexId = 0;
    private int uTexMatrixLoc = -1;
    private int uTexelSizeLoc = -1;
    private int uEnhanceModeLoc = -1;
    private int uSharpnessLoc = -1;
    private int uDenoiseLoc = -1;
    private int uBrightnessLoc = -1;
    private int uContrastLoc = -1;
    private int uDigitalZoomLoc = -1;

    private FloatBuffer quadBuf;
    private SurfaceTexture cameraTexture;
    private Surface cameraInputSurface;
    private final float[] texMatrix = new float[16];

    private volatile int enhanceMode = ENHANCE_SUPER_RES;
    private volatile float sharpness = 0.85f;
    private volatile float denoise = 0.45f;
    private volatile float brightness = 0.0f;
    private volatile float contrast = 1.05f;
    private volatile float digitalZoom = 1.0f;
    private volatile boolean released = false;

    public ProVideoPipeline() {
        quadBuf = ByteBuffer.allocateDirect(QUAD_VERTS.length * 4)
                .order(ByteOrder.nativeOrder()).asFloatBuffer();
        quadBuf.put(QUAD_VERTS).position(0);
    }

    public Surface start(int camWidth, int camHeight) {
        inputWidth = Math.max(320, camWidth);
        inputHeight = Math.max(240, camHeight);
        released = false;

        glThread = new HandlerThread("CCamProGL");
        glThread.start();
        glHandler = new Handler(glThread.getLooper());

        CountDownLatch latch = new CountDownLatch(1);
        glHandler.post(() -> {
            try {
                initEglAndShaders();
                cameraTexture = new SurfaceTexture(oesTexId);
                cameraTexture.setDefaultBufferSize(inputWidth, inputHeight);
                cameraTexture.setOnFrameAvailableListener(this, glHandler);
                cameraInputSurface = new Surface(cameraTexture);
            } catch (Exception ignored) {
            } finally {
                latch.countDown();
            }
        });
        try {
            latch.await(3, TimeUnit.SECONDS);
        } catch (InterruptedException ignored) {}
        return cameraInputSurface;
    }

    public void setPreviewSurface(Surface surface, int width, int height) {
        if (glHandler == null || released) return;
        glHandler.post(() -> {
            if (previewEglSurface != EGL14.EGL_NO_SURFACE) {
                EGL14.eglMakeCurrent(eglDisplay, dummySurface, dummySurface, eglContext);
                EGL14.eglDestroySurface(eglDisplay, previewEglSurface);
                previewEglSurface = EGL14.EGL_NO_SURFACE;
            }
            if (surface != null && surface.isValid() && eglDisplay != EGL14.EGL_NO_DISPLAY && eglConfig != null) {
                previewWidth = Math.max(1, width);
                previewHeight = Math.max(1, height);
                int[] attrs = {EGL14.EGL_NONE};
                previewEglSurface = EGL14.eglCreateWindowSurface(eglDisplay, eglConfig, surface, attrs, 0);
            }
        });
    }

    public void setEncoderSurface(Surface surface, int width, int height) {
        if (glHandler == null || released) return;
        CountDownLatch latch = new CountDownLatch(1);
        glHandler.post(() -> {
            try {
                if (encoderEglSurface != EGL14.EGL_NO_SURFACE) {
                    EGL14.eglMakeCurrent(eglDisplay, dummySurface, dummySurface, eglContext);
                    EGL14.eglDestroySurface(eglDisplay, encoderEglSurface);
                    encoderEglSurface = EGL14.EGL_NO_SURFACE;
                }
                if (surface != null && surface.isValid() && eglDisplay != EGL14.EGL_NO_DISPLAY && eglConfig != null) {
                    encoderWidth = Math.max(1, width);
                    encoderHeight = Math.max(1, height);
                    int[] attrs = {EGL14.EGL_NONE};
                    encoderEglSurface = EGL14.eglCreateWindowSurface(eglDisplay, eglConfig, surface, attrs, 0);
                }
            } finally {
                latch.countDown();
            }
        });
        try {
            latch.await(2, TimeUnit.SECONDS);
        } catch (InterruptedException ignored) {}
    }

    public void setEnhanceMode(int mode) { this.enhanceMode = mode; }
    public int getEnhanceMode() { return enhanceMode; }
    public void setSharpness(float s) { this.sharpness = Math.max(0f, Math.min(1.5f, s)); }
    public void setDenoise(float d) { this.denoise = Math.max(0f, Math.min(1.0f, d)); }
    public void setBrightness(float b) { this.brightness = Math.max(-0.35f, Math.min(0.35f, b)); }
    public void setContrast(float c) { this.contrast = Math.max(0.75f, Math.min(1.45f, c)); }
    public void setDigitalZoom(float dz) { this.digitalZoom = Math.max(1.0f, Math.min(10.0f, dz)); }

    @Override
    public void onFrameAvailable(SurfaceTexture st) {
        if (released || eglDisplay == EGL14.EGL_NO_DISPLAY || cameraTexture == null) return;
        try {
            EGL14.eglMakeCurrent(eglDisplay, dummySurface, dummySurface, eglContext);
            cameraTexture.updateTexImage();
            cameraTexture.getTransformMatrix(texMatrix);
            long tsNs = cameraTexture.getTimestamp();

            if (previewEglSurface != EGL14.EGL_NO_SURFACE) {
                renderToSurface(previewEglSurface, previewWidth, previewHeight, -1L);
            }
            if (encoderEglSurface != EGL14.EGL_NO_SURFACE) {
                renderToSurface(encoderEglSurface, encoderWidth, encoderHeight, tsNs);
            }
        } catch (Exception ignored) {
        }
    }

    private void renderToSurface(EGLSurface surf, int w, int h, long ptsNs) {
        if (!EGL14.eglMakeCurrent(eglDisplay, surf, surf, eglContext)) return;
        GLES30.glViewport(0, 0, w, h);
        GLES30.glUseProgram(programId);

        GLES30.glActiveTexture(GLES30.GL_TEXTURE0);
        GLES30.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, oesTexId);

        GLES30.glUniformMatrix4fv(uTexMatrixLoc, 1, false, texMatrix, 0);
        GLES30.glUniform2f(uTexelSizeLoc, 1.0f / inputWidth, 1.0f / inputHeight);
        GLES30.glUniform1i(uEnhanceModeLoc, enhanceMode);
        GLES30.glUniform1f(uSharpnessLoc, sharpness);
        GLES30.glUniform1f(uDenoiseLoc, denoise);
        GLES30.glUniform1f(uBrightnessLoc, brightness);
        GLES30.glUniform1f(uContrastLoc, contrast);
        GLES30.glUniform1f(uDigitalZoomLoc, digitalZoom);

        quadBuf.position(0);
        GLES30.glEnableVertexAttribArray(0);
        GLES30.glVertexAttribPointer(0, 2, GLES30.GL_FLOAT, false, 16, quadBuf);
        quadBuf.position(2);
        GLES30.glEnableVertexAttribArray(1);
        GLES30.glVertexAttribPointer(1, 2, GLES30.GL_FLOAT, false, 16, quadBuf);

        GLES30.glDrawArrays(GLES30.GL_TRIANGLE_STRIP, 0, 4);

        if (ptsNs >= 0) {
            EGLExt.eglPresentationTimeANDROID(eglDisplay, surf, ptsNs);
        }
        EGL14.eglSwapBuffers(eglDisplay, surf);
    }

    private void initEglAndShaders() {
        eglDisplay = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] version = new int[2];
        EGL14.eglInitialize(eglDisplay, version, 0, version, 1);

        int[] cfgAttrs = {
                EGL14.EGL_RED_SIZE, 8,
                EGL14.EGL_GREEN_SIZE, 8,
                EGL14.EGL_BLUE_SIZE, 8,
                EGL14.EGL_ALPHA_SIZE, 8,
                EGL14.EGL_RENDERABLE_TYPE, EGLExt.EGL_OPENGL_ES3_BIT_KHR,
                0x3142, 1, // EGL_RECORDABLE_ANDROID
                EGL14.EGL_NONE
        };
        EGLConfig[] configs = new EGLConfig[1];
        int[] numCfg = new int[1];
        EGL14.eglChooseConfig(eglDisplay, cfgAttrs, 0, configs, 0, 1, numCfg, 0);
        eglConfig = configs[0];

        int[] ctxAttrs = {EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE};
        eglContext = EGL14.eglCreateContext(eglDisplay, eglConfig, EGL14.EGL_NO_CONTEXT, ctxAttrs, 0);

        int[] pbAttrs = {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE};
        dummySurface = EGL14.eglCreatePbufferSurface(eglDisplay, eglConfig, pbAttrs, 0);
        EGL14.eglMakeCurrent(eglDisplay, dummySurface, dummySurface, eglContext);

        int vs = compileShader(GLES30.GL_VERTEX_SHADER, VERT_SHADER);
        int fs = compileShader(GLES30.GL_FRAGMENT_SHADER, FRAG_SHADER);
        programId = GLES30.glCreateProgram();
        GLES30.glAttachShader(programId, vs);
        GLES30.glAttachShader(programId, fs);
        GLES30.glLinkProgram(programId);
        GLES30.glDeleteShader(vs);
        GLES30.glDeleteShader(fs);

        uTexMatrixLoc = GLES30.glGetUniformLocation(programId, "uTexMatrix");
        uTexelSizeLoc = GLES30.glGetUniformLocation(programId, "uTexelSize");
        uEnhanceModeLoc = GLES30.glGetUniformLocation(programId, "uEnhanceMode");
        uSharpnessLoc = GLES30.glGetUniformLocation(programId, "uSharpness");
        uDenoiseLoc = GLES30.glGetUniformLocation(programId, "uDenoise");
        uBrightnessLoc = GLES30.glGetUniformLocation(programId, "uBrightness");
        uContrastLoc = GLES30.glGetUniformLocation(programId, "uContrast");
        uDigitalZoomLoc = GLES30.glGetUniformLocation(programId, "uDigitalZoom");

        int[] tex = new int[1];
        GLES30.glGenTextures(1, tex, 0);
        oesTexId = tex[0];
        GLES30.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, oesTexId);
        GLES30.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES30.GL_TEXTURE_MIN_FILTER, GLES30.GL_LINEAR);
        GLES30.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES30.GL_TEXTURE_MAG_FILTER, GLES30.GL_LINEAR);
        GLES30.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES30.GL_TEXTURE_WRAP_S, GLES30.GL_CLAMP_TO_EDGE);
        GLES30.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES30.GL_TEXTURE_WRAP_T, GLES30.GL_CLAMP_TO_EDGE);
    }

    private int compileShader(int type, String src) {
        int id = GLES30.glCreateShader(type);
        GLES30.glShaderSource(id, src);
        GLES30.glCompileShader(id);
        return id;
    }

    public void release() {
        if (released) return;
        released = true;
        if (glHandler != null) {
            CountDownLatch latch = new CountDownLatch(1);
            glHandler.post(() -> {
                try {
                    if (cameraInputSurface != null) { cameraInputSurface.release(); cameraInputSurface = null; }
                    if (cameraTexture != null) { cameraTexture.release(); cameraTexture = null; }
                    if (eglDisplay != EGL14.EGL_NO_DISPLAY) {
                        EGL14.eglMakeCurrent(eglDisplay, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                        if (previewEglSurface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(eglDisplay, previewEglSurface);
                        if (encoderEglSurface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(eglDisplay, encoderEglSurface);
                        if (dummySurface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(eglDisplay, dummySurface);
                        if (eglContext != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(eglDisplay, eglContext);
                        EGL14.eglTerminate(eglDisplay);
                    }
                    eglDisplay = EGL14.EGL_NO_DISPLAY;
                    eglContext = EGL14.EGL_NO_CONTEXT;
                    previewEglSurface = EGL14.EGL_NO_SURFACE;
                    encoderEglSurface = EGL14.EGL_NO_SURFACE;
                    dummySurface = EGL14.EGL_NO_SURFACE;
                } finally {
                    latch.countDown();
                }
            });
            try { latch.await(2, TimeUnit.SECONDS); } catch (InterruptedException ignored) {}
        }
        if (glThread != null) {
            glThread.quitSafely();
            try { glThread.join(500); } catch (InterruptedException ignored) {}
            glThread = null;
            glHandler = null;
        }
    }
}
