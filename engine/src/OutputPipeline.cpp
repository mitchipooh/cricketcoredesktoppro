#include "cc/OutputPipeline.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <mmsystem.h>
#include <shlobj.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#endif

namespace cc {

namespace {

std::string defaultVideosDir() {
    namespace fs = std::filesystem;
    std::string base = ".";
#ifdef _WIN32
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &path)) && path) {
        int size = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
        if (size > 1) {
            base.assign(static_cast<size_t>(size - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, path, -1, base.data(), size, nullptr, nullptr);
        }
        CoTaskMemFree(path);
    }
#endif
    fs::path dir = fs::path(base) / "CricketCoreDesktopPro";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.string();
}

std::string timestampFilename(const std::string& prefix, const std::string& ext) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    std::ostringstream oss;
    oss << prefix << "_" << std::put_time(&tmBuf, "%Y%m%d_%H%M%S") << ext;
    return oss.str();
}

struct EncodedPacket {
    bool isVideo = true;
    bool isKeyFrame = false;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    std::chrono::steady_clock::time_point enqueuedAt{};
    std::vector<uint8_t> bytes;
};

struct MuxerContext {
    AVFormatContext* fmtCtx = nullptr;
    AVStream* videoStream = nullptr;
    AVStream* audioStream = nullptr;
    bool headerWritten = false;
    bool gotFirstKeyframe = false;
    int64_t baseVideoDts = AV_NOPTS_VALUE;
    int64_t baseAudioDts = AV_NOPTS_VALUE;
    int64_t lastVideoOutDts = AV_NOPTS_VALUE;
    int64_t lastAudioOutDts = AV_NOPTS_VALUE;

    bool open(const std::string& urlOrPath, const char* formatName,
              const AVCodecContext* vEnc, const AVCodecContext* aEnc) {
        close();
        if (avformat_alloc_output_context2(&fmtCtx, nullptr, formatName, urlOrPath.c_str()) < 0 || !fmtCtx) {
            return false;
        }

        videoStream = avformat_new_stream(fmtCtx, nullptr);
        if (!videoStream || avcodec_parameters_from_context(videoStream->codecpar, vEnc) < 0) {
            close();
            return false;
        }
        videoStream->time_base = vEnc->time_base;

        audioStream = avformat_new_stream(fmtCtx, nullptr);
        if (!audioStream || avcodec_parameters_from_context(audioStream->codecpar, aEnc) < 0) {
            close();
            return false;
        }
        audioStream->time_base = aEnc->time_base;

        if (!(fmtCtx->oformat->flags & AVFMT_NOFILE)) {
            AVDictionary* ioOpts = nullptr;
            if (std::string(formatName) == "flv") {
                av_dict_set(&ioOpts, "rw_timeout", "5000000", 0); // 5s network timeout
            }
            const int openRes = avio_open2(&fmtCtx->pb, urlOrPath.c_str(), AVIO_FLAG_WRITE, nullptr, &ioOpts);
            av_dict_free(&ioOpts);
            if (openRes < 0) {
                close();
                return false;
            }
        }

        AVDictionary* muxOpts = nullptr;
        if (std::string(formatName) == "matroska") {
            av_dict_set(&muxOpts, "live", "1", 0);
        } else if (std::string(formatName) == "flv") {
            av_dict_set(&muxOpts, "flvflags", "no_duration_filesize", 0);
        }
        if (avformat_write_header(fmtCtx, &muxOpts) < 0) {
            av_dict_free(&muxOpts);
            close();
            return false;
        }
        av_dict_free(&muxOpts);
        headerWritten = true;
        gotFirstKeyframe = false;
        baseVideoDts = AV_NOPTS_VALUE;
        baseAudioDts = AV_NOPTS_VALUE;
        lastVideoOutDts = AV_NOPTS_VALUE;
        lastAudioOutDts = AV_NOPTS_VALUE;
        return true;
    }

    bool writePacket(const EncodedPacket& pkt, AVRational vSrcTb, AVRational aSrcTb) {
        if (!fmtCtx || !headerWritten) return false;
        const int64_t rawDts = (pkt.dts != AV_NOPTS_VALUE) ? pkt.dts : pkt.pts;
        const int64_t rawPts = (pkt.pts != AV_NOPTS_VALUE) ? pkt.pts : rawDts;

        if (!gotFirstKeyframe) {
            if (!pkt.isVideo || !pkt.isKeyFrame) return true; // wait cleanly for IDR keyframe
            gotFirstKeyframe = true;
            baseVideoDts = rawDts;
        }
        if (!pkt.isVideo && baseAudioDts == AV_NOPTS_VALUE) {
            baseAudioDts = rawDts;
        }

        AVPacket* avp = av_packet_alloc();
        if (!avp) return false;
        if (av_new_packet(avp, static_cast<int>(pkt.bytes.size())) < 0) {
            av_packet_free(&avp);
            return false;
        }
        std::memcpy(avp->data, pkt.bytes.data(), pkt.bytes.size());

        AVStream* st = pkt.isVideo ? videoStream : audioStream;
        const AVRational srcTb = pkt.isVideo ? vSrcTb : aSrcTb;
        const int64_t baseDts = pkt.isVideo ? baseVideoDts : baseAudioDts;
        // Preserve B-frame composition time offset (pts - dts >= 0) while starting DTS cleanly at 0
        const int64_t normDts = std::max<int64_t>(0, rawDts - baseDts);
        const int64_t normPts = std::max<int64_t>(normDts, rawPts - baseDts);

        int64_t outDts = av_rescale_q(normDts, srcTb, st->time_base);
        int64_t outPts = av_rescale_q(normPts, srcTb, st->time_base);
        int64_t& lastOutDts = pkt.isVideo ? lastVideoOutDts : lastAudioOutDts;
        if (lastOutDts != AV_NOPTS_VALUE && outDts <= lastOutDts) {
            outDts = lastOutDts + 1;
        }
        if (outPts < outDts) {
            outPts = outDts;
        }
        lastOutDts = outDts;

        avp->stream_index = st->index;
        avp->pts = outPts;
        avp->dts = outDts;
        avp->duration = av_rescale_q(std::max<int64_t>(1, pkt.duration), srcTb, st->time_base);
        if (pkt.isKeyFrame) avp->flags |= AV_PKT_FLAG_KEY;

        const int ret = av_interleaved_write_frame(fmtCtx, avp);
        av_packet_free(&avp);
        return ret >= 0;
    }

    void close() {
        if (fmtCtx) {
            if (headerWritten) {
                av_write_trailer(fmtCtx);
            }
            if (!(fmtCtx->oformat->flags & AVFMT_NOFILE) && fmtCtx->pb) {
                avio_closep(&fmtCtx->pb);
            }
            avformat_free_context(fmtCtx);
            fmtCtx = nullptr;
        }
        videoStream = nullptr;
        audioStream = nullptr;
        headerWritten = false;
        gotFirstKeyframe = false;
    }
};

struct RtmpWorker {
    StreamDestination dest;
    std::atomic<bool> running{false};
    std::atomic<bool> connected{false};
    std::mutex qMutex;
    std::condition_variable qCv;
    std::deque<EncodedPacket> queue;
    std::thread thread;
};

} // namespace

struct OutputPipeline::Impl {
    OutputConfig config;
    std::atomic<bool> running{false};

    // FFmpeg encoders (created & owned by encoderThread)
    AVCodecContext* vEnc = nullptr;
    AVCodecContext* aEnc = nullptr;
    SwsContext* swsCtx = nullptr;
    AVFrame* vFrame = nullptr;
    AVFrame* aFrame = nullptr;
    std::mutex codecMetaMutex;
    AVRational vTimeBase{1, 30};
    AVRational aTimeBase{1, 48000};

    // Video input queue (bounded to 4 frames so D3D11 never stalls)
    std::mutex vInMutex;
    std::condition_variable vInCv;
    std::deque<VideoFrame> vInQueue;
    std::deque<AVFrame*> vGpuQueue;

#ifdef _WIN32
    // Zero-copy D3D11 -> Hardware Encoder (QSV / NVENC / AMF) GPU pipeline
    std::mutex gpuInitMutex;
    std::atomic<bool> gpuPipelineReady{false};
    bool useQsvMappedFrames = false;
    AVBufferRef* d3d11DevCtx = nullptr;
    AVBufferRef* d3d11FramesCtx = nullptr;
    AVBufferRef* qsvDevCtx = nullptr;
    AVBufferRef* qsvFramesCtx = nullptr;
    ID3D11VideoProcessorEnumerator* vpEnum = nullptr;
    ID3D11VideoProcessor* vp = nullptr;
    ID3D11Texture2D* nv12ScratchTex = nullptr;
    ID3D11VideoProcessorOutputView* vpOutView = nullptr;
    uint32_t vpSrcW = 0;
    uint32_t vpSrcH = 0;

    void releaseGpuContexts() {
        gpuPipelineReady.store(false);
        std::lock_guard<std::mutex> lock(gpuInitMutex);
        if (vpOutView) { vpOutView->Release(); vpOutView = nullptr; }
        if (nv12ScratchTex) { nv12ScratchTex->Release(); nv12ScratchTex = nullptr; }
        if (vp) { vp->Release(); vp = nullptr; }
        if (vpEnum) { vpEnum->Release(); vpEnum = nullptr; }
        vpSrcW = 0;
        vpSrcH = 0;
        if (qsvFramesCtx) av_buffer_unref(&qsvFramesCtx);
        if (qsvDevCtx) av_buffer_unref(&qsvDevCtx);
        if (d3d11FramesCtx) av_buffer_unref(&d3d11FramesCtx);
        if (d3d11DevCtx) av_buffer_unref(&d3d11DevCtx);
        useQsvMappedFrames = false;
    }

    bool initGpuDirectContexts(const std::string& codecName) {
        releaseGpuContexts();
        if (!config.d3d11Device) return false;
        auto* rawDev = static_cast<ID3D11Device*>(config.d3d11Device);

        // Verify the shared D3D11 device supports D3D11 Video Processor (GPU BGRA->NV12)
        ID3D11VideoDevice* probeVd = nullptr;
        if (FAILED(rawDev->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(&probeVd))) || !probeVd) {
            return false;
        }
        probeVd->Release();

        std::lock_guard<std::mutex> lock(gpuInitMutex);
        d3d11DevCtx = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (!d3d11DevCtx) return false;
        auto* hwDev = reinterpret_cast<AVHWDeviceContext*>(d3d11DevCtx->data);
        auto* d3dHw = reinterpret_cast<AVD3D11VADeviceContext*>(hwDev->hwctx);
        d3dHw->device = rawDev;
        rawDev->AddRef();
        d3dHw->BindFlags = D3D11_BIND_DECODER;
        if (av_hwdevice_ctx_init(d3d11DevCtx) < 0) {
            av_buffer_unref(&d3d11DevCtx);
            return false;
        }
        if (!d3dHw->video_device || !d3dHw->video_context) {
            av_buffer_unref(&d3d11DevCtx);
            return false;
        }

        d3d11FramesCtx = av_hwframe_ctx_alloc(d3d11DevCtx);
        if (!d3d11FramesCtx) {
            av_buffer_unref(&d3d11DevCtx);
            return false;
        }
        auto* fctx = reinterpret_cast<AVHWFramesContext*>(d3d11FramesCtx->data);
        fctx->format = AV_PIX_FMT_D3D11;
        fctx->sw_format = AV_PIX_FMT_NV12;
        fctx->width = static_cast<int>(config.width);
        fctx->height = static_cast<int>(config.height);
        fctx->initial_pool_size = 16;
        auto* d3dFrames = reinterpret_cast<AVD3D11VAFramesContext*>(fctx->hwctx);
        d3dFrames->BindFlags = D3D11_BIND_DECODER;
        if (av_hwframe_ctx_init(d3d11FramesCtx) < 0) {
            av_buffer_unref(&d3d11FramesCtx);
            av_buffer_unref(&d3d11DevCtx);
            return false;
        }

        if (codecName == "h264_qsv") {
            if (av_hwdevice_ctx_create_derived(&qsvDevCtx, AV_HWDEVICE_TYPE_QSV, d3d11DevCtx, 0) < 0) {
                av_buffer_unref(&d3d11FramesCtx);
                av_buffer_unref(&d3d11DevCtx);
                return false;
            }
            if (av_hwframe_ctx_create_derived(&qsvFramesCtx, AV_PIX_FMT_QSV, qsvDevCtx, d3d11FramesCtx, 0) < 0) {
                av_buffer_unref(&qsvDevCtx);
                av_buffer_unref(&d3d11FramesCtx);
                av_buffer_unref(&d3d11DevCtx);
                return false;
            }
            useQsvMappedFrames = true;
        } else {
            useQsvMappedFrames = false;
        }
        return true;
    }

    bool ensureVideoProcessor(AVD3D11VADeviceContext* d3dHw, uint32_t srcW, uint32_t srcH) {
        if (vp && vpEnum && nv12ScratchTex && vpOutView && vpSrcW == srcW && vpSrcH == srcH) return true;
        if (vpOutView) { vpOutView->Release(); vpOutView = nullptr; }
        if (nv12ScratchTex) { nv12ScratchTex->Release(); nv12ScratchTex = nullptr; }
        if (vp) { vp->Release(); vp = nullptr; }
        if (vpEnum) { vpEnum->Release(); vpEnum = nullptr; }

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputWidth = srcW;
        desc.InputHeight = srcH;
        desc.OutputWidth = config.width;
        desc.OutputHeight = config.height;
        desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(d3dHw->video_device->CreateVideoProcessorEnumerator(&desc, &vpEnum)) || !vpEnum) {
            return false;
        }
        if (FAILED(d3dHw->video_device->CreateVideoProcessor(vpEnum, 0, &vp)) || !vp) {
            vpEnum->Release();
            vpEnum = nullptr;
            return false;
        }

        // Single GPU-only NV12 render target for VideoProcessorBlt -> VRAM CopySubresourceRegion into QSV/D3D11VA pool
        D3D11_TEXTURE2D_DESC td{};
        td.Width = config.width;
        td.Height = config.height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_NV12;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(d3dHw->device->CreateTexture2D(&td, nullptr, &nv12ScratchTex)) || !nv12ScratchTex) {
            vp->Release(); vp = nullptr;
            vpEnum->Release(); vpEnum = nullptr;
            return false;
        }
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
        outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        outDesc.Texture2D.MipSlice = 0;
        if (FAILED(d3dHw->video_device->CreateVideoProcessorOutputView(nv12ScratchTex, vpEnum, &outDesc, &vpOutView)) || !vpOutView) {
            nv12ScratchTex->Release(); nv12ScratchTex = nullptr;
            vp->Release(); vp = nullptr;
            vpEnum->Release(); vpEnum = nullptr;
            return false;
        }

        // Exact BT.709 RGB (full range 0..255) -> YUV (limited/MPEG 16..235) color conversion on GPU
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
        inCs.Usage = 0;
        inCs.RGB_Range = 0; // Full range [0..255]
        inCs.YCbCr_Matrix = 1; // BT.709
        inCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        d3dHw->video_context->VideoProcessorSetStreamColorSpace(vp, 0, &inCs);

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
        outCs.Usage = 0;
        outCs.RGB_Range = 1; // Studio/limited range
        outCs.YCbCr_Matrix = 1; // BT.709
        outCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        d3dHw->video_context->VideoProcessorSetOutputColorSpace(vp, &outCs);
        d3dHw->video_context->VideoProcessorSetStreamAutoProcessingMode(vp, 0, FALSE);

        vpSrcW = srcW;
        vpSrcH = srcH;
        return true;
    }
#endif

    // Audio stereo float32 ring queue
    std::mutex aInMutex;
    std::deque<float> aStereoQueue;
    SwrContext* resampler = nullptr;
    uint32_t inputRate = 0;
    std::vector<float> converted;
    ~Impl() {
        for (AVFrame* f : vGpuQueue) av_frame_free(&f);
        vGpuQueue.clear();
#ifdef _WIN32
        releaseGpuContexts();
#endif
        swr_free(&resampler);
    }

    // Circular RAM Replay Buffer
    std::mutex replayMutex;
    bool replayEnabled = true;
    int replayDurationSec = 20;
    std::deque<EncodedPacket> replayRing;

    // Decoupled MKV Recorder thread
    std::atomic<bool> recActive{false};
    std::string recFilePath;
    std::mutex recMutex;
    std::condition_variable recCv;
    std::deque<EncodedPacket> recQueue;
    std::thread recThread;

    // Decoupled Multi-RTMP Fan-Out workers
    std::mutex rtmpListMutex;
    std::vector<std::unique_ptr<RtmpWorker>> rtmpWorkers;
    std::atomic<bool> streamActive{false};
    std::atomic<bool> streamDelayEnabled{true};
    std::atomic<int> streamDelaySec{5};
    std::atomic<uint64_t> totalStreamBytes{0};

    // Main encoder thread
    std::thread encoderThread;

    // Telemetry
    mutable std::mutex telMutex;
    OutputTelemetry tel;
    uint64_t bytesInBitrateWindow = 0;
    std::chrono::steady_clock::time_point bitrateWindowStart = std::chrono::steady_clock::now();

    bool openVideoEncoder() {
        // OBS-matched 100% GPL-free priority order: NVIDIA NVENC -> Intel QSV -> AMD AMF -> OpenH264 -> MPEG4
        const char* candidates[] = {
            "h264_nvenc",
            "h264_qsv",
            "h264_amf",
            "libopenh264",
            "mpeg4"
        };

        auto tryOpen = [&](const char* name, bool highQualityMode, bool tryGpuDirect) -> bool {
            const AVCodec* codec = avcodec_find_encoder_by_name(name);
            if (!codec) return false;

            const std::string codecName(name);
            const bool isHw = (codecName == "h264_qsv" || codecName == "h264_nvenc" || codecName == "h264_amf");
            const bool supportsBFrames = (codecName == "h264_nvenc" || codecName == "h264_qsv");

            bool usingGpuDirect = false;
#ifdef _WIN32
            if (tryGpuDirect && isHw && config.d3d11Device != nullptr) {
                if (initGpuDirectContexts(codecName)) {
                    usingGpuDirect = true;
                } else {
                    return false;
                }
            }
#else
            (void)tryGpuDirect;
#endif

            AVCodecContext* ctx = avcodec_alloc_context3(codec);
            if (!ctx) {
#ifdef _WIN32
                if (usingGpuDirect) releaseGpuContexts();
#endif
                return false;
            }

            ctx->width = static_cast<int>(config.width);
            ctx->height = static_cast<int>(config.height);
            ctx->time_base = AVRational{1, config.fps};
            ctx->framerate = AVRational{config.fps, 1};
            ctx->gop_size = config.fps * 2; // Exact 2-second keyframe interval (YouTube Live requirement)
            ctx->keyint_min = config.fps * 2;
            // OBS uses 2 B-frames on NVENC/QSV for dramatically crisper motion & zero 2-second IDR quality pulsing
            ctx->max_b_frames = (supportsBFrames && highQualityMode) ? 2 : 0;
            ctx->bit_rate = static_cast<int64_t>(config.videoBitrateKbps) * 1000;
            ctx->rc_max_rate = ctx->bit_rate;
            if (codecName == "h264_qsv") {
                // On Intel UHD QSV, forcing rc_min_rate == rc_max_rate with 1x bufsize causes VPL CBR collapse (q=51 / 50-byte frames).
                // Verified on Intel UHD: maxrate=bitrate + 2x bufsize + bf=2 gives steady 14-46KB frames & 16.57 dB SSIM.
                ctx->rc_min_rate = 0;
                ctx->rc_buffer_size = static_cast<int>(ctx->bit_rate * 2);
            } else {
                ctx->rc_min_rate = ctx->bit_rate;
                ctx->rc_buffer_size = static_cast<int>(ctx->bit_rate);
            }
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

            // Broadcast HD BT.709 color metadata so YouTube preserves crisp, accurate colors like OBS
            ctx->color_range = AVCOL_RANGE_MPEG;
            ctx->colorspace = AVCOL_SPC_BT709;
            ctx->color_primaries = AVCOL_PRI_BT709;
            ctx->color_trc = AVCOL_TRC_BT709;

#ifdef _WIN32
            if (usingGpuDirect) {
                if (codecName == "h264_qsv") {
                    ctx->pix_fmt = AV_PIX_FMT_QSV;
                    ctx->hw_frames_ctx = av_buffer_ref(qsvFramesCtx);
                } else {
                    ctx->pix_fmt = AV_PIX_FMT_D3D11;
                    ctx->hw_frames_ctx = av_buffer_ref(d3d11FramesCtx);
                }
            } else {
                ctx->pix_fmt = isHw ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
            }
#else
            ctx->pix_fmt = isHw ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
#endif

            AVDictionary* opts = nullptr;
            if (codecName == "h264_nvenc") {
                if (highQualityMode) {
                    // Exact OBS Studio NVENC CBR + High Quality + Look-Ahead + Psycho Visual Tuning
                    av_dict_set(&opts, "preset", "p5", 0);
                    av_dict_set(&opts, "tune", "hq", 0);
                    av_dict_set(&opts, "rc", "cbr", 0);
                    av_dict_set(&opts, "multipass", "qres", 0);
                    av_dict_set(&opts, "profile", "high", 0);
                    av_dict_set(&opts, "spatial-aq", "1", 0);
                    av_dict_set(&opts, "temporal-aq", "1", 0);
                    av_dict_set(&opts, "rc-lookahead", "20", 0);
                    av_dict_set(&opts, "forced-idr", "1", 0);
                } else {
                    av_dict_set(&opts, "preset", "p4", 0);
                    av_dict_set(&opts, "rc", "cbr", 0);
                    av_dict_set(&opts, "profile", "high", 0);
                    av_dict_set(&opts, "forced-idr", "1", 0);
                }
            } else if (codecName == "h264_qsv") {
                av_dict_set(&opts, "preset", "medium", 0);
                av_dict_set(&opts, "async_depth", "4", 0);
                av_dict_set(&opts, "forced_idr", "1", 0);
                av_dict_set(&opts, "profile", "high", 0);
            } else if (codecName == "h264_amf") {
                av_dict_set(&opts, "usage", "transcoding", 0);
                av_dict_set(&opts, "quality", highQualityMode ? "quality" : "balanced", 0);
                av_dict_set(&opts, "profile", "high", 0);
                av_dict_set(&opts, "rc", "cbr", 0);
                if (highQualityMode) {
                    av_dict_set(&opts, "vbaq", "1", 0);
                    av_dict_set(&opts, "enforce_hrd", "1", 0);
                    av_dict_set(&opts, "filler_data", "1", 0);
                }
            } else if (codecName == "libopenh264") {
                av_dict_set(&opts, "profile", "high", 0);
                av_dict_set(&opts, "rc_mode", "buffer", 0);
                ctx->qmin = 16;
                ctx->qmax = 36;
            }

            if (avcodec_open2(ctx, codec, &opts) >= 0) {
                av_dict_free(&opts);
                vEnc = ctx;
#ifdef _WIN32
                gpuPipelineReady.store(usingGpuDirect);
#endif
                {
                    std::lock_guard<std::mutex> lock(codecMetaMutex);
                    vTimeBase = vEnc->time_base;
                }
                {
                    std::lock_guard<std::mutex> lock(telMutex);
                    tel.gpuZeroCopyActive = usingGpuDirect;
                    tel.activeVideoEncoder = codecName +
                        (usingGpuDirect ? " (Hardware D3D11 Zero-Copy)"
                                        : (isHw ? " (Hardware)" : " (Software LGPL)"));
                }
                return true;
            }
            av_dict_free(&opts);
            avcodec_free_context(&ctx);
#ifdef _WIN32
            if (usingGpuDirect) releaseGpuContexts();
#endif
            return false;
        };

        for (const char* name : candidates) {
            if (tryOpen(name, true, true) || tryOpen(name, false, true) ||
                tryOpen(name, true, false) || tryOpen(name, false, false)) {
                return true;
            }
        }
        return false;
    }

    bool openAudioEncoder() {
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!codec) return false;
        aEnc = avcodec_alloc_context3(codec);
        if (!aEnc) return false;

        aEnc->sample_rate = 48000;
        av_channel_layout_default(&aEnc->ch_layout, 2);
        aEnc->sample_fmt = AV_SAMPLE_FMT_FLTP;
        aEnc->bit_rate = static_cast<int64_t>(config.audioBitrateKbps) * 1000;
        aEnc->time_base = AVRational{1, 48000};
        aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

        if (avcodec_open2(aEnc, codec, nullptr) < 0) {
            avcodec_free_context(&aEnc);
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(codecMetaMutex);
            aTimeBase = aEnc->time_base;
        }
        return true;
    }

    void dispatchEncodedPacket(const EncodedPacket& pkt) {
        // Update bitrate telemetry
        bytesInBitrateWindow += pkt.bytes.size();
        const auto now = std::chrono::steady_clock::now();
        const double winSec = std::chrono::duration<double>(now - bitrateWindowStart).count();
        if (winSec >= 1.0) {
            std::lock_guard<std::mutex> lock(telMutex);
            tel.bitrateKbps = (static_cast<double>(bytesInBitrateWindow) * 8.0 / 1000.0) / winSec;
            bytesInBitrateWindow = 0;
            bitrateWindowStart = now;
        }

        // 1. Circular RAM Replay Buffer
        {
            std::lock_guard<std::mutex> lock(replayMutex);
            if (replayEnabled) {
                replayRing.push_back(pkt);
                const int64_t maxVideoSpan = static_cast<int64_t>(replayDurationSec) * config.fps;
                if (pkt.isVideo) {
                    const int64_t newestPts = pkt.pts;
                    while (!replayRing.empty()) {
                        const auto& front = replayRing.front();
                        if (front.isVideo && (newestPts - front.pts) <= maxVideoSpan) break;
                        if (!front.isVideo && replayRing.size() < 2000) break;
                        replayRing.pop_front();
                    }
                    // Estimate buffered seconds
                    int64_t firstVideoPts = -1;
                    for (const auto& p : replayRing) {
                        if (p.isVideo) { firstVideoPts = p.pts; break; }
                    }
                    const int sec = (firstVideoPts >= 0)
                        ? static_cast<int>((newestPts - firstVideoPts) / std::max(1, config.fps))
                        : 0;
                    std::lock_guard<std::mutex> tlock(telMutex);
                    tel.replayBufferedSeconds = std::clamp(sec, 0, replayDurationSec);
                }
            }
        }

        // 2. Decoupled MKV Recorder queue
        if (recActive.load()) {
            std::lock_guard<std::mutex> lock(recMutex);
            if (recQueue.size() < 512) {
                recQueue.push_back(pkt);
                recCv.notify_one();
            }
        }

        // 3. Decoupled Multi-RTMP fan-out queues
        if (streamActive.load()) {
            const int delaySec = streamDelayEnabled.load() ? std::clamp(streamDelaySec.load(), 0, 60) : 0;
            const size_t maxQueuePkts = std::max<size_t>(300, static_cast<size_t>(delaySec + 8) * static_cast<size_t>(config.fps + 55));
            EncodedPacket stamped = pkt;
            stamped.enqueuedAt = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lock(rtmpListMutex);
            for (auto& w : rtmpWorkers) {
                if (!w->running.load()) continue;
                std::lock_guard<std::mutex> ql(w->qMutex);
                if (w->queue.size() < maxQueuePkts) {
                    w->queue.push_back(stamped);
                    w->qCv.notify_one();
                }
            }
        }
    }

    void drainEncoderPackets(AVCodecContext* enc, bool isVideo) {
        AVPacket* pkt = av_packet_alloc();
        while (avcodec_receive_packet(enc, pkt) == 0) {
            EncodedPacket ep;
            ep.isVideo = isVideo;
            ep.isKeyFrame = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
            ep.pts = pkt->pts;
            ep.dts = pkt->dts;
            ep.duration = pkt->duration > 0 ? pkt->duration : 1;
            ep.bytes.assign(pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);

            if (isVideo) {
                std::lock_guard<std::mutex> lock(telMutex);
                ++tel.encodedVideoFrames;
            }
            dispatchEncodedPacket(ep);
        }
        av_packet_free(&pkt);
    }

    void encodeAudioIfReady(int64_t& audioSamplePts, int64_t targetAudioSamples) {
        if (!aEnc || !aFrame) return;
        const int frameSamples = aEnc->frame_size > 0 ? aEnc->frame_size : 1024;
        while (audioSamplePts + frameSamples <= targetAudioSamples) {
            if (av_frame_make_writable(aFrame) < 0) break;
            float* left = reinterpret_cast<float*>(aFrame->data[0]);
            float* right = reinterpret_cast<float*>(aFrame->data[1]);
            {
                std::lock_guard<std::mutex> lock(aInMutex);
                for (int i = 0; i < frameSamples; ++i) {
                    if (aStereoQueue.size() >= 2) {
                        left[i] = aStereoQueue.front(); aStereoQueue.pop_front();
                        right[i] = aStereoQueue.front(); aStereoQueue.pop_front();
                    } else {
                        left[i] = 0.0f;
                        right[i] = 0.0f;
                    }
                }
            }
            aFrame->pts = audioSamplePts;
            audioSamplePts += frameSamples;
            if (avcodec_send_frame(aEnc, aFrame) >= 0) {
                drainEncoderPackets(aEnc, false);
            }
        }
    }

    void encoderLoop() {
#ifdef _WIN32
        timeBeginPeriod(1); // 1ms Windows timer precision (exact OBS frame pacing)
#endif
        if (!openVideoEncoder() || !openAudioEncoder()) {
            running.store(false);
#ifdef _WIN32
            timeEndPeriod(1);
#endif
            return;
        }

        const bool isGpuMode =
#ifdef _WIN32
            gpuPipelineReady.load();
#else
            false;
#endif

        if (!isGpuMode) {
            vFrame = av_frame_alloc();
            vFrame->format = vEnc->pix_fmt;
            vFrame->width = vEnc->width;
            vFrame->height = vEnc->height;
            vFrame->color_range = AVCOL_RANGE_MPEG;
            vFrame->colorspace = AVCOL_SPC_BT709;
            vFrame->color_primaries = AVCOL_PRI_BT709;
            vFrame->color_trc = AVCOL_TRC_BT709;
            av_frame_get_buffer(vFrame, 32);
        }

        AVFrame* mappedHwFrame = isGpuMode ? av_frame_alloc() : nullptr;
        AVFrame* lastGoodGpuFrame = nullptr;

        aFrame = av_frame_alloc();
        aFrame->format = aEnc->sample_fmt;
        av_channel_layout_copy(&aFrame->ch_layout, &aEnc->ch_layout);
        aFrame->sample_rate = aEnc->sample_rate;
        aFrame->nb_samples = aEnc->frame_size > 0 ? aEnc->frame_size : 1024;
        av_frame_get_buffer(aFrame, 0);

        if (isGpuMode) {
            std::lock_guard<std::mutex> lock(vInMutex);
            vInQueue.clear();
        }

        int64_t videoPts = 0;
        int64_t audioPts = 0;
        uint32_t lastSrcW = 0, lastSrcH = 0;
        VideoFrame lastGoodFrame;
        const auto framePeriod = std::chrono::microseconds(1000000 / std::max(1, config.fps));

        while (running.load()) {
            bool receivedFrame = false;
            AVFrame* incomingGpuFrame = nullptr;
            // OBS single-clock lockstep: wake immediately when compositor pushes a frame and consume 1 frame
            // per encode tick (zero duplicate/drop judder). Only repeat lastGoodFrame if compositor stalls > 1.25 frames.
            {
                std::unique_lock<std::mutex> lock(vInMutex);
                vInCv.wait_for(lock, framePeriod + framePeriod / 4, [&]() {
                    return !running.load() || (isGpuMode ? !vGpuQueue.empty() : !vInQueue.empty());
                });
                if (!running.load()) break;
                if (isGpuMode) {
                    if (!vGpuQueue.empty()) {
                        receivedFrame = true;
                        incomingGpuFrame = vGpuQueue.front();
                        vGpuQueue.pop_front();
                    }
                } else {
                    if (!vInQueue.empty()) {
                        receivedFrame = true;
                        lastGoodFrame = std::move(vInQueue.front());
                        vInQueue.pop_front();
                    }
                }
            }

            if (isGpuMode) {
                if (incomingGpuFrame) {
                    if (lastGoodGpuFrame) av_frame_free(&lastGoodGpuFrame);
                    lastGoodGpuFrame = incomingGpuFrame;
                }
                if (!lastGoodGpuFrame) continue;
            } else {
                if (!lastGoodFrame.isValid()) continue;
            }

            // Only encode when at least one consumer (Recording, Streaming, or Replay Buffer) is active
            bool needEncode = recActive.load() || streamActive.load();
            if (!needEncode) {
                std::lock_guard<std::mutex> lock(replayMutex);
                needEncode = replayEnabled;
            }
            if (!needEncode) continue;

            if (isGpuMode) {
#ifdef _WIN32
                AVFrame* frameToSend = nullptr;
                if (useQsvMappedFrames) {
                    av_frame_unref(mappedHwFrame);
                    mappedHwFrame->format = AV_PIX_FMT_QSV;
                    mappedHwFrame->hw_frames_ctx = av_buffer_ref(qsvFramesCtx);
                    if (av_hwframe_map(mappedHwFrame, lastGoodGpuFrame, AV_HWFRAME_MAP_READ) == 0) {
                        mappedHwFrame->width = vEnc->width;
                        mappedHwFrame->height = vEnc->height;
                        mappedHwFrame->color_range = AVCOL_RANGE_MPEG;
                        mappedHwFrame->colorspace = AVCOL_SPC_BT709;
                        mappedHwFrame->color_primaries = AVCOL_PRI_BT709;
                        mappedHwFrame->color_trc = AVCOL_TRC_BT709;
                        mappedHwFrame->pts = videoPts++;
                        frameToSend = mappedHwFrame;
                    }
                } else {
                    lastGoodGpuFrame->pts = videoPts++;
                    frameToSend = lastGoodGpuFrame;
                }
                if (frameToSend && avcodec_send_frame(vEnc, frameToSend) >= 0) {
                    if (!receivedFrame) {
                        std::lock_guard<std::mutex> lock(telMutex);
                        ++tel.repeatedProgramFrames;
                    }
                    drainEncoderPackets(vEnc, true);
                }
                if (useQsvMappedFrames) {
                    av_frame_unref(mappedHwFrame);
                }
                const int64_t targetAudioSamples = (videoPts * 48000) / std::max(1, config.fps);
                encodeAudioIfReady(audioPts, targetAudioSamples);
#endif
                continue;
            }

            if (!swsCtx || lastSrcW != lastGoodFrame.width || lastSrcH != lastGoodFrame.height) {
                if (swsCtx) sws_freeContext(swsCtx);
                swsCtx = sws_getContext(
                    static_cast<int>(lastGoodFrame.width), static_cast<int>(lastGoodFrame.height), AV_PIX_FMT_BGRA,
                    vEnc->width, vEnc->height, vEnc->pix_fmt,
                    SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
                if (swsCtx) {
                    // Exact BT.709 RGB (full) -> YUV (TV/MPEG) matrix matching OBS & YouTube Live
                    const int* coeffs = sws_getCoefficients(SWS_CS_ITU709);
                    sws_setColorspaceDetails(swsCtx, coeffs, 1, coeffs, 0, 0, 1 << 16, 1 << 16);
                }
                lastSrcW = lastGoodFrame.width;
                lastSrcH = lastGoodFrame.height;
            }
            if (!swsCtx) continue;

            if (av_frame_make_writable(vFrame) >= 0) {
                const uint8_t* srcSlice[1] = {lastGoodFrame.data.data()};
                int srcStride[1] = {static_cast<int>(lastGoodFrame.stride)};
                sws_scale(swsCtx, srcSlice, srcStride, 0, static_cast<int>(lastGoodFrame.height),
                          vFrame->data, vFrame->linesize);
                vFrame->pts = videoPts++;

                if (avcodec_send_frame(vEnc, vFrame) >= 0) {
                    if (!receivedFrame) {
                        std::lock_guard<std::mutex> lock(telMutex);
                        ++tel.repeatedProgramFrames;
                    }
                    drainEncoderPackets(vEnc, true);
                }

                // Keep AAC audio stream strictly locked to video PTS
                const int64_t targetAudioSamples = (videoPts * 48000) / std::max(1, config.fps);
                encodeAudioIfReady(audioPts, targetAudioSamples);
            }
        }

        if (lastGoodGpuFrame) av_frame_free(&lastGoodGpuFrame);
        if (mappedHwFrame) av_frame_free(&mappedHwFrame);
        if (swsCtx) { sws_freeContext(swsCtx); swsCtx = nullptr; }
        if (vFrame) { av_frame_free(&vFrame); }
        if (aFrame) { av_frame_free(&aFrame); }
#ifdef _WIN32
        timeEndPeriod(1);
#endif
    }

    void recorderLoop() {
        MuxerContext mux;
        bool opened = false;
        while (recActive.load()) {
            EncodedPacket pkt;
            {
                std::unique_lock<std::mutex> lock(recMutex);
                recCv.wait_for(lock, std::chrono::milliseconds(100), [&]() {
                    return !recActive.load() || !recQueue.empty();
                });
                if (recQueue.empty()) continue;
                pkt = std::move(recQueue.front());
                recQueue.pop_front();
            }

            if (!opened) {
                if (!vEnc || !aEnc) continue;
                opened = mux.open(recFilePath, "matroska", vEnc, aEnc);
                if (!opened) {
                    recActive.store(false);
                    break;
                }
            }
            mux.writePacket(pkt, vTimeBase, aTimeBase);
        }
        mux.close();
    }

    void rtmpWorkerLoop(RtmpWorker* worker) {
        std::string fullUrl = worker->dest.rtmpUrl;
        if (!worker->dest.streamKey.empty()) {
            if (!fullUrl.empty() && fullUrl.back() != '/') fullUrl += '/';
            fullUrl += worker->dest.streamKey;
        }

        MuxerContext mux;
        int backoffSec = 2;

        while (worker->running.load()) {
            if (!vEnc || !aEnc) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            if (!mux.headerWritten) {
                if (mux.open(fullUrl, "flv", vEnc, aEnc)) {
                    worker->connected.store(true);
                    backoffSec = 2;
                } else {
                    worker->connected.store(false);
                    for (int i = 0; i < backoffSec * 10 && worker->running.load(); ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    backoffSec = std::min(15, backoffSec * 2);
                    continue;
                }
            }

            EncodedPacket pkt;
            {
                std::unique_lock<std::mutex> lock(worker->qMutex);
                worker->qCv.wait_for(lock, std::chrono::milliseconds(100), [&]() {
                    return !worker->running.load() || !worker->queue.empty();
                });
                if (!worker->running.load()) break;
                if (worker->queue.empty()) continue;

                // OBS-style Stream Delay cushion: hold packet until its target release time arrives
                const int delaySec = streamDelayEnabled.load() ? std::clamp(streamDelaySec.load(), 0, 60) : 0;
                if (delaySec > 0 && worker->queue.front().enqueuedAt.time_since_epoch().count() > 0) {
                    const auto releaseAt = worker->queue.front().enqueuedAt + std::chrono::seconds(delaySec);
                    const auto now = std::chrono::steady_clock::now();
                    if (now < releaseAt) {
                        const auto waitMs = std::min<int64_t>(
                            100,
                            std::chrono::duration_cast<std::chrono::milliseconds>(releaseAt - now).count());
                        if (waitMs > 0) {
                            worker->qCv.wait_for(lock, std::chrono::milliseconds(waitMs), [&]() {
                                return !worker->running.load();
                            });
                        }
                        continue;
                    }
                }

                pkt = std::move(worker->queue.front());
                worker->queue.pop_front();
            }

            if (!mux.writePacket(pkt, vTimeBase, aTimeBase)) {
                // Network drop! Close cleanly and auto-reconnect without affecting local MKV recording.
                mux.close();
                worker->connected.store(false);
            } else {
                // Count actual payload + ~15 bytes FLV tag framing uploaded to RTMP
                totalStreamBytes.fetch_add(pkt.bytes.size() + 15, std::memory_order_relaxed);
            }
        }
        mux.close();
        worker->connected.store(false);
    }
};

OutputPipeline::OutputPipeline() : m_impl(std::make_unique<Impl>()) {}

OutputPipeline::~OutputPipeline() {
    shutdown();
}

bool OutputPipeline::initialize(const OutputConfig& config) {
    m_impl->config = config;
    if (m_impl->config.outputDirectory.empty()) {
        m_impl->config.outputDirectory = defaultVideosDir();
    }
    m_impl->replayDurationSec = std::clamp(config.replayDurationSeconds, 5, 60);
    m_impl->replayEnabled = true;
    m_impl->streamDelayEnabled.store(config.streamDelayEnabled);
    m_impl->streamDelaySec.store(std::clamp(config.streamDelaySeconds, 0, 60));

    avformat_network_init();
    m_impl->running.store(true);
    m_impl->encoderThread = std::thread(&Impl::encoderLoop, m_impl.get());
    return true;
}

void OutputPipeline::shutdown() {
    stopStreaming();
    stopRecording();

    m_impl->running.store(false);
    m_impl->vInCv.notify_all();
    if (m_impl->encoderThread.joinable()) {
        m_impl->encoderThread.join();
    }

    if (m_impl->vEnc) avcodec_free_context(&m_impl->vEnc);
    if (m_impl->aEnc) avcodec_free_context(&m_impl->aEnc);
    {
        std::lock_guard<std::mutex> lock(m_impl->vInMutex);
        for (AVFrame* f : m_impl->vGpuQueue) av_frame_free(&f);
        m_impl->vGpuQueue.clear();
        m_impl->vInQueue.clear();
    }
#ifdef _WIN32
    m_impl->releaseGpuContexts();
#endif
    avformat_network_deinit();
}

void OutputPipeline::pushVideoFrame(const VideoFrame& bgraFrame) {
    if (!m_impl->running.load() || !bgraFrame.isValid()) return;
#ifdef _WIN32
    if (m_impl->gpuPipelineReady.load()) return;
#endif
    // D3D11Compositor is the single master video clock (paced to exact outFps); never double-throttle here.
    std::lock_guard<std::mutex> lock(m_impl->vInMutex);
    if (m_impl->vInQueue.size() >= 4) {
        m_impl->vInQueue.pop_front();
        std::lock_guard<std::mutex> tl(m_impl->telMutex);
        ++m_impl->tel.droppedVideoFrames;
    }
    m_impl->vInQueue.push_back(bgraFrame);
    m_impl->vInCv.notify_one();
}

bool OutputPipeline::pushD3D11Texture(void* d3d11Texture2D, uint32_t width, uint32_t height, uint64_t timestampNs) {
    (void)timestampNs;
#ifdef _WIN32
    if (!m_impl->gpuPipelineReady.load() || !d3d11Texture2D) return false;
    if (!m_impl->running.load()) return true;

    // Skip GPU conversion work if no consumer is active
    bool needEncode = m_impl->recActive.load() || m_impl->streamActive.load();
    if (!needEncode) {
        std::lock_guard<std::mutex> lock(m_impl->replayMutex);
        needEncode = m_impl->replayEnabled;
    }
    if (!needEncode) return true;

    std::lock_guard<std::mutex> glock(m_impl->gpuInitMutex);
    if (!m_impl->gpuPipelineReady.load() || !m_impl->d3d11DevCtx || !m_impl->d3d11FramesCtx) {
        return false;
    }

    AVFrame* nv12Frame = av_frame_alloc();
    if (!nv12Frame) return false;
    if (av_hwframe_get_buffer(m_impl->d3d11FramesCtx, nv12Frame, 0) < 0) {
        av_frame_free(&nv12Frame);
        return true; // Pool momentarily busy; don't fall back to CPU readback
    }

    auto* hwDev = reinterpret_cast<AVHWDeviceContext*>(m_impl->d3d11DevCtx->data);
    auto* d3dHw = reinterpret_cast<AVD3D11VADeviceContext*>(hwDev->hwctx);
    auto* srcTex = static_cast<ID3D11Texture2D*>(d3d11Texture2D);
    auto* dstTex = reinterpret_cast<ID3D11Texture2D*>(nv12Frame->data[0]);
    const UINT dstSlice = static_cast<UINT>(reinterpret_cast<intptr_t>(nv12Frame->data[1]));

    if (d3dHw->lock) d3dHw->lock(d3dHw->lock_ctx);
    bool bltOk = false;
    if (m_impl->ensureVideoProcessor(d3dHw, width, height)) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inDesc{};
        inDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inDesc.Texture2D.MipSlice = 0;
        inDesc.Texture2D.ArraySlice = 0;
        ID3D11VideoProcessorInputView* inView = nullptr;

        if (SUCCEEDED(d3dHw->video_device->CreateVideoProcessorInputView(srcTex, m_impl->vpEnum, &inDesc, &inView)) && inView) {
            D3D11_VIDEO_PROCESSOR_STREAM stream{};
            stream.Enable = TRUE;
            stream.pInputSurface = inView;
            if (SUCCEEDED(d3dHw->video_context->VideoProcessorBlt(m_impl->vp, m_impl->vpOutView, 0, 1, &stream))) {
                // GPU-to-GPU VRAM copy from NV12 scratch surface into leased D3D11VA/QSV array texture slice
                d3dHw->device_context->CopySubresourceRegion(dstTex, dstSlice, 0, 0, 0, m_impl->nv12ScratchTex, 0, nullptr);
                bltOk = true;
            }
            inView->Release();
        }
    }
    if (d3dHw->unlock) d3dHw->unlock(d3dHw->lock_ctx);

    if (!bltOk) {
        av_frame_free(&nv12Frame);
        return false;
    }

    nv12Frame->color_range = AVCOL_RANGE_MPEG;
    nv12Frame->colorspace = AVCOL_SPC_BT709;
    nv12Frame->color_primaries = AVCOL_PRI_BT709;
    nv12Frame->color_trc = AVCOL_TRC_BT709;

    {
        std::lock_guard<std::mutex> lock(m_impl->vInMutex);
        if (m_impl->vGpuQueue.size() >= 4) {
            AVFrame* old = m_impl->vGpuQueue.front();
            m_impl->vGpuQueue.pop_front();
            av_frame_free(&old);
            std::lock_guard<std::mutex> tl(m_impl->telMutex);
            ++m_impl->tel.droppedVideoFrames;
        }
        m_impl->vGpuQueue.push_back(nv12Frame);
    }
    m_impl->vInCv.notify_one();
    return true;
#else
    (void)d3d11Texture2D; (void)width; (void)height;
    return false;
#endif
}

void OutputPipeline::pushAudioPcm(const float* stereoFloat, size_t frameCount, uint32_t sampleRate) {
    if (!m_impl->running.load() || !stereoFloat || frameCount == 0) return;
    std::lock_guard<std::mutex> lock(m_impl->aInMutex);
    if (!sampleRate || sampleRate > 384000 || frameCount > 384000) return;
    if (m_impl->inputRate != sampleRate) {
        swr_free(&m_impl->resampler);
        if (sampleRate != 48000) {
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            if (swr_alloc_set_opts2(&m_impl->resampler, &stereo, AV_SAMPLE_FMT_FLT, 48000,
                                    &stereo, AV_SAMPLE_FMT_FLT, sampleRate, 0, nullptr) < 0 ||
                swr_init(m_impl->resampler) < 0) {
                swr_free(&m_impl->resampler);
                m_impl->inputRate = 0;
                return;
            }
        }
        m_impl->inputRate = sampleRate;
    }
    if (m_impl->resampler) {
        const int capacity = swr_get_out_samples(m_impl->resampler, static_cast<int>(frameCount));
        if (capacity <= 0) return;
        m_impl->converted.resize(static_cast<size_t>(capacity) * 2);
        uint8_t* out = reinterpret_cast<uint8_t*>(m_impl->converted.data());
        const uint8_t* in = reinterpret_cast<const uint8_t*>(stereoFloat);
        const int count = swr_convert(m_impl->resampler, &out, capacity, &in, static_cast<int>(frameCount));
        if (count <= 0) return;
        stereoFloat = m_impl->converted.data();
        frameCount = static_cast<size_t>(count);
    }
    // Keep at most ~0.5s of queued PCM to stay tightly synced
    if (m_impl->aStereoQueue.size() > 48000) {
        m_impl->aStereoQueue.clear();
    }
    m_impl->aStereoQueue.insert(m_impl->aStereoQueue.end(), stereoFloat, stereoFloat + frameCount * 2);
}

bool OutputPipeline::startRecording(std::string& outFilePath) {
    if (m_impl->recActive.load()) {
        outFilePath = m_impl->recFilePath;
        return true;
    }
    namespace fs = std::filesystem;
    fs::path p = fs::path(m_impl->config.outputDirectory) / timestampFilename("match", ".mkv");
    m_impl->recFilePath = p.string();
    outFilePath = m_impl->recFilePath;

    {
        std::lock_guard<std::mutex> lock(m_impl->recMutex);
        m_impl->recQueue.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->telMutex);
        m_impl->tel.lastRecordingPath = outFilePath;
    }
    m_impl->recActive.store(true);
    m_impl->recThread = std::thread(&Impl::recorderLoop, m_impl.get());
    return true;
}

void OutputPipeline::stopRecording() {
    if (!m_impl->recActive.load()) return;
    m_impl->recActive.store(false);
    m_impl->recCv.notify_all();
    if (m_impl->recThread.joinable()) {
        m_impl->recThread.join();
    }
}

bool OutputPipeline::startStreaming(const std::vector<StreamDestination>& destinations) {
    stopStreaming();
    std::vector<StreamDestination> enabled;
    for (const auto& d : destinations) {
        if (d.enabled && !d.rtmpUrl.empty()) enabled.push_back(d);
    }
    if (enabled.empty()) return false;

    m_impl->totalStreamBytes.store(0);
    m_impl->streamActive.store(true);
    std::lock_guard<std::mutex> lock(m_impl->rtmpListMutex);
    for (const auto& d : enabled) {
        auto worker = std::make_unique<RtmpWorker>();
        worker->dest = d;
        worker->running.store(true);
        RtmpWorker* raw = worker.get();
        worker->thread = std::thread(&Impl::rtmpWorkerLoop, m_impl.get(), raw);
        m_impl->rtmpWorkers.push_back(std::move(worker));
    }
    return true;
}

void OutputPipeline::stopStreaming() {
    m_impl->streamActive.store(false);
    std::vector<std::unique_ptr<RtmpWorker>> toStop;
    {
        std::lock_guard<std::mutex> lock(m_impl->rtmpListMutex);
        toStop.swap(m_impl->rtmpWorkers);
    }
    for (auto& w : toStop) {
        w->running.store(false);
        w->qCv.notify_all();
        if (w->thread.joinable()) w->thread.join();
    }
}

void OutputPipeline::setReplayBufferEnabled(bool enabled, int durationSeconds) {
    std::lock_guard<std::mutex> lock(m_impl->replayMutex);
    m_impl->replayEnabled = enabled;
    m_impl->replayDurationSec = std::clamp(durationSeconds, 5, 60);
    if (!enabled) m_impl->replayRing.clear();
}

void OutputPipeline::setStreamDelay(bool enabled, int durationSeconds) {
    m_impl->streamDelayEnabled.store(enabled);
    m_impl->streamDelaySec.store(std::clamp(durationSeconds, 0, 60));
}

bool OutputPipeline::saveReplayClip(std::string& outFilePath, const std::string& nameSuffix) {
    if (!m_impl->vEnc || !m_impl->aEnc) return false;
    std::vector<EncodedPacket> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_impl->replayMutex);
        if (m_impl->replayRing.empty()) return false;
        snapshot.assign(m_impl->replayRing.begin(), m_impl->replayRing.end());
    }

    namespace fs = std::filesystem;
    std::string ext = ".mkv";
    if (!nameSuffix.empty()) {
        std::string safe;
        safe.reserve(nameSuffix.size());
        for (char c : nameSuffix) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
                safe.push_back(c);
            } else if (c == ' ') {
                safe.push_back('_');
            }
        }
        if (!safe.empty()) ext = "_" + safe + ".mkv";
    }
    fs::path p = fs::path(m_impl->config.outputDirectory) / timestampFilename("replay", ext);
    outFilePath = p.string();

    MuxerContext mux;
    if (!mux.open(outFilePath, "matroska", m_impl->vEnc, m_impl->aEnc)) {
        return false;
    }
    for (const auto& pkt : snapshot) {
        mux.writePacket(pkt, m_impl->vTimeBase, m_impl->aTimeBase);
    }
    mux.close();

    {
        std::lock_guard<std::mutex> lock(m_impl->telMutex);
        m_impl->tel.lastReplayPath = outFilePath;
    }
    return true;
}

void OutputPipeline::setOutputDirectory(const std::string& dir) {
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::lock_guard<std::mutex> lock(m_impl->telMutex);
    m_impl->config.outputDirectory = dir;
}

std::string OutputPipeline::outputDirectory() const {
    std::lock_guard<std::mutex> lock(m_impl->telMutex);
    return m_impl->config.outputDirectory;
}

OutputTelemetry OutputPipeline::telemetry() const {
    OutputTelemetry t;
    {
        std::lock_guard<std::mutex> lock(m_impl->telMutex);
        t = m_impl->tel;
    }
    t.recordingActive = m_impl->recActive.load();
    t.streamingActive = m_impl->streamActive.load();
    t.totalStreamBytesSent = m_impl->totalStreamBytes.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_impl->replayMutex);
        t.replayBufferActive = m_impl->replayEnabled;
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->rtmpListMutex);
        t.rtmpTotalCount = static_cast<int>(m_impl->rtmpWorkers.size());
        int conn = 0;
        for (const auto& w : m_impl->rtmpWorkers) {
            if (w->connected.load()) ++conn;
        }
        t.rtmpConnectedCount = conn;
    }
    return t;
}

} // namespace cc
