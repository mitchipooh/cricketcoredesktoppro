package pro.cricketcore.cam.pro;

import android.os.Build;
import android.provider.Settings;
import android.content.Context;

import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

public class CCamStreamer {
    public static final int DEFAULT_STREAM_PORT = 9400;
    public static final int DEFAULT_DISCOVERY_PORT = 9401;

    public static final byte TYPE_HELLO = 1;
    public static final byte TYPE_VIDEO_H264 = 2;
    public static final byte TYPE_TELEMETRY = 3;
    public static final byte TYPE_TALLY = 4;
    public static final byte TYPE_AUDIO_PCM = 6;

    public interface Listener {
        void onConnectionState(boolean connected, String status);
        void onTallyChanged(int tallyState); // 0=Idle, 1=Preview(Green), 2=Program(Red)
    }

    public interface DiscoveryCallback {
        void onStudioFound(String ip, int port);
    }

    private static final class FramePacket {
        final byte type;
        final short flags;
        final long ptsUs;
        final byte[] payload;

        FramePacket(byte type, short flags, long ptsUs, byte[] payload) {
            this.type = type;
            this.flags = flags;
            this.ptsUs = ptsUs;
            this.payload = payload;
        }
    }

    private final String deviceId;
    private final String deviceName;
    private final Listener listener;
    private final AtomicBoolean running = new AtomicBoolean(false);
    private final ArrayBlockingQueue<FramePacket> sendQueue = new ArrayBlockingQueue<>(120);
    private volatile boolean waitingForKeyframe = true;

    private String targetHost = "127.0.0.1";
    private int targetPort = DEFAULT_STREAM_PORT;
    private int streamWidth = 1280;
    private int streamHeight = 720;
    private volatile int batteryPct = 100;
    private volatile String activeLens = "1x";
    private volatile byte[] spsPpsConfig = null;

    private Thread writerThread;
    private volatile Socket activeSocket;

    public CCamStreamer(Context ctx, Listener listener) {
        String androidId = Settings.Secure.getString(ctx.getContentResolver(), Settings.Secure.ANDROID_ID);
        if (androidId == null || androidId.isEmpty()) androidId = "android1";
        this.deviceId = androidId.length() > 8 ? androidId.substring(0, 8) : androidId;
        String model = (Build.MODEL != null && !Build.MODEL.isEmpty()) ? Build.MODEL : "Android Cam";
        this.deviceName = model;
        this.listener = listener;
    }

    public static void discoverStudio(int discoveryPort, DiscoveryCallback cb) {
        new Thread(() -> {
            DatagramSocket sock = null;
            try {
                sock = new DatagramSocket();
                sock.setBroadcast(true);
                sock.setSoTimeout(1500);
                byte[] req = "CCAM_DISCOVER".getBytes(StandardCharsets.UTF_8);
                int targetDisc = (discoveryPort > 0 && discoveryPort <= 65535) ? discoveryPort : DEFAULT_DISCOVERY_PORT;
                DatagramPacket pkt = new DatagramPacket(req, req.length,
                        InetAddress.getByName("255.255.255.255"), targetDisc);
                sock.send(pkt);
                if (targetDisc != DEFAULT_DISCOVERY_PORT) {
                    DatagramPacket pkt2 = new DatagramPacket(req, req.length,
                            InetAddress.getByName("255.255.255.255"), DEFAULT_DISCOVERY_PORT);
                    sock.send(pkt2);
                }

                byte[] buf = new byte[256];
                DatagramPacket resp = new DatagramPacket(buf, buf.length);
                sock.receive(resp);
                String text = new String(resp.getData(), 0, resp.getLength(), StandardCharsets.UTF_8);
                if (text.contains("\"studio\"")) {
                    String ip = resp.getAddress().getHostAddress();
                    int port = DEFAULT_STREAM_PORT;
                    int pIdx = text.indexOf("\"port\":");
                    if (pIdx >= 0) {
                        String tail = text.substring(pIdx + 7).replaceAll("[^0-9].*", "");
                        if (!tail.isEmpty()) port = Integer.parseInt(tail);
                    }
                    if (cb != null && ip != null) cb.onStudioFound(ip, port);
                }
            } catch (Exception ignored) {
            } finally {
                if (sock != null) sock.close();
            }
        }, "CCamDiscover").start();
    }

    public void start(String host, int port, int width, int height) {
        stop();
        this.targetHost = host.trim();
        this.targetPort = port;
        this.streamWidth = width;
        this.streamHeight = height;
        this.sendQueue.clear();
        this.waitingForKeyframe = true;
        this.running.set(true);

        writerThread = new Thread(this::networkLoop, "CCamSender");
        writerThread.start();
    }

    public void stop() {
        running.set(false);
        Socket s = activeSocket;
        if (s != null) {
            try { s.close(); } catch (IOException ignored) {}
            activeSocket = null;
        }
        if (writerThread != null) {
            writerThread.interrupt();
            try { writerThread.join(1000); } catch (InterruptedException ignored) {}
            writerThread = null;
        }
        sendQueue.clear();
    }

    public boolean isRunning() {
        return running.get();
    }

    public void updateTelemetry(int battery, String lens) {
        this.batteryPct = battery;
        this.activeLens = lens;
        if (!running.get()) return;
        String json = "{\"battery\":" + battery + ",\"lens\":\"" + lens + "\"}";
        sendQueue.offer(new FramePacket(TYPE_TELEMETRY, (short) 0, 0L, json.getBytes(StandardCharsets.UTF_8)));
    }

    public void setSpsPps(byte[] configBytes) {
        this.spsPpsConfig = configBytes;
    }

    public void pushH264Frame(byte[] nalData, long ptsUs, boolean isKeyframe) {
        if (!running.get() || nalData == null || nalData.length == 0) return;

        // If a previous congestion event forced a drop, skip all dependent P-frames until a clean IDR Keyframe arrives!
        // Never drop a single P-frame mid-GOP (which causes blocky/discolored macroblock smearing).
        if (waitingForKeyframe) {
            if (!isKeyframe) return;
            waitingForKeyframe = false;
        }

        byte[] payload = nalData;
        if (isKeyframe && spsPpsConfig != null && spsPpsConfig.length > 0) {
            payload = new byte[spsPpsConfig.length + nalData.length];
            System.arraycopy(spsPpsConfig, 0, payload, 0, spsPpsConfig.length);
            System.arraycopy(nalData, 0, payload, spsPpsConfig.length, nalData.length);
        }

        if (!sendQueue.offer(new FramePacket(TYPE_VIDEO_H264, (short) (isKeyframe ? 1 : 0), ptsUs, payload))) {
            // Wi-Fi temporarily congested: enter keyframe-wait so we never send broken P-frames
            waitingForKeyframe = true;
        }
    }

    public void pushAudioPcm(byte[] pcm16Le, int length, long ptsUs) {
        if (!running.get() || pcm16Le == null || length <= 0) return;
        // Never evict a queued video P-frame to make room for audio!
        if (sendQueue.remainingCapacity() < 8) return;
        byte[] copy = new byte[length];
        System.arraycopy(pcm16Le, 0, copy, 0, length);
        sendQueue.offer(new FramePacket(TYPE_AUDIO_PCM, (short) 0, ptsUs, copy));
    }

    private void writePacket(OutputStream out, byte type, short flags, long ptsUs, byte[] payload) throws IOException {
        ByteBuffer hdr = ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN);
        hdr.put((byte) 'C').put((byte) 'C').put((byte) 'A').put((byte) 'M');
        hdr.put((byte) 1);
        hdr.put(type);
        hdr.putShort(flags);
        hdr.putInt(payload != null ? payload.length : 0);
        hdr.putLong(ptsUs);
        out.write(hdr.array());
        if (payload != null && payload.length > 0) {
            out.write(payload);
        }
        out.flush();
    }

    private void networkLoop() {
        int failCount = 0;
        while (running.get()) {
            Socket sock = null;
            try {
                if (listener != null) listener.onConnectionState(false, "Connecting to " + targetHost + ":" + targetPort + "...");
                sock = new Socket();
                sock.setTcpNoDelay(true);
                sock.setSendBufferSize(256 * 1024);
                sock.connect(new InetSocketAddress(targetHost, targetPort), 2500);
                activeSocket = sock;
                failCount = 0;
                waitingForKeyframe = true;

                OutputStream out = new BufferedOutputStream(sock.getOutputStream(), 65536);

                // Send HELLO packet
                String hello = "{\"id\":\"" + deviceId + "\",\"name\":\"" + deviceName.replace("\"", "")
                        + "\",\"width\":" + streamWidth + ",\"height\":" + streamHeight
                        + ",\"battery\":" + batteryPct + ",\"lens\":\"" + activeLens + "\"}";
                writePacket(out, TYPE_HELLO, (short) 0, 0L, hello.getBytes(StandardCharsets.UTF_8));

                if (listener != null) listener.onConnectionState(true, "LIVE â†’ " + targetHost + ":" + targetPort);

                // Start tally reader thread on same socket
                final Socket tallySock = sock;
                Thread tallyThread = new Thread(() -> readTallyLoop(tallySock), "CCamTally");
                tallyThread.start();

                while (running.get() && !sock.isClosed()) {
                    FramePacket fp = sendQueue.poll(250, TimeUnit.MILLISECONDS);
                    if (fp == null) continue;
                    writePacket(out, fp.type, fp.flags, fp.ptsUs, fp.payload);
                }
            } catch (Exception e) {
                ++failCount;
                if (listener != null && running.get()) {
                    listener.onConnectionState(false, "Reconnecting (" + targetHost + ":" + targetPort + ")...");
                    listener.onTallyChanged(0);
                }
                // Auto-rediscover Studio on LAN every 2nd failure (skip in USB 127.0.0.1 mode)
                if (running.get() && failCount % 2 == 0 && !"127.0.0.1".equals(targetHost)) {
                    int discPort = (targetPort < 65535) ? (targetPort + 1) : DEFAULT_DISCOVERY_PORT;
                    discoverStudio(discPort, (foundIp, foundPort) -> {
                        if (foundIp != null && !foundIp.isEmpty()) {
                            targetHost = foundIp;
                            targetPort = foundPort;
                        }
                    });
                }
                try { Thread.sleep(1000); } catch (InterruptedException ignored) {}
            } finally {
                if (sock != null) {
                    try { sock.close(); } catch (IOException ignored) {}
                }
                activeSocket = null;
            }
        }
        if (listener != null) {
            listener.onConnectionState(false, "Disconnected");
            listener.onTallyChanged(0);
        }
    }

    private void readTallyLoop(Socket sock) {
        try {
            DataInputStream in = new DataInputStream(sock.getInputStream());
            byte[] hdrBytes = new byte[20];
            while (running.get() && !sock.isClosed()) {
                in.readFully(hdrBytes);
                ByteBuffer bb = ByteBuffer.wrap(hdrBytes).order(ByteOrder.LITTLE_ENDIAN);
                if (bb.get() != 'C' || bb.get() != 'C' || bb.get() != 'A' || bb.get() != 'M') break;
                bb.get(); // version
                byte type = bb.get();
                bb.getShort(); // flags
                int len = bb.getInt();
                bb.getLong(); // pts
                if (len < 0 || len > 65536) break;
                byte[] payload = new byte[len];
                if (len > 0) in.readFully(payload);
                if (type == TYPE_TALLY && len >= 1 && listener != null) {
                    listener.onTallyChanged(payload[0] & 0xFF);
                }
            }
        } catch (Exception ignored) {
        }
    }
}

