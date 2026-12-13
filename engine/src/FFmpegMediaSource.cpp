#include "cc/VideoSource.h"

#include <algorithm>
#include <chrono>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace cc {

namespace {
uint64_t nowNs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace

FFmpegMediaSource::FFmpegMediaSource(std::string id, std::string name, std::string urlOrPath,
                                     SourceKind kind, bool loop, float playbackSpeed)
    : m_id(std::move(id)),
      m_name(std::move(name)),
      m_urlOrPath(std::move(urlOrPath)),
      m_kind(kind),
      m_loop(loop),
      m_playbackSpeed(std::clamp(playbackSpeed, 0.25f, 2.0f)) {}

FFmpegMediaSource::~FFmpegMediaSource() {
    stop();
}

void FFmpegMediaSource::setPlaybackFinishedCallback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_onFinished = std::move(cb);
}

void FFmpegMediaSource::setAudioCallback(std::function<void(const float*, size_t, uint32_t)> cb) {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_onAudio = std::move(cb);
}

void FFmpegMediaSource::seekToFraction(float fraction) {
    m_pendingSeekFraction.store(std::clamp(fraction, 0.0f, 1.0f));
    if (m_paused.load()) {
        m_stepBudget.store(1);
    }
}

void FFmpegMediaSource::stepFrame(int dir) {
    m_paused.store(true);
    if (dir >= 0) {
        m_stepBudget.store(1);
    } else {
        const double dur = m_durationSec.load();
        const double fps = std::clamp(m_fps.load(), 10.0, 120.0);
        if (dur > 0.0) {
            const double prevSec = std::max(0.0, m_positionSec.load() - (1.0 / fps));
            m_pendingSeekFraction.store(static_cast<float>(std::clamp(prevSec / dur, 0.0, 1.0)));
            m_stepBudget.store(1);
        }
    }
}

void FFmpegMediaSource::restart() {
    m_paused.store(false);
    if (m_running.load()) {
        m_pendingSeekFraction.store(0.0f);
        return;
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
    m_positionSec.store(0.0);
    start();
}

bool FFmpegMediaSource::start() {
    if (m_running.load()) return true;
    m_running.store(true);
    m_thread = std::thread(&FFmpegMediaSource::decodeLoop, this);
    return true;
}

void FFmpegMediaSource::stop() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

bool FFmpegMediaSource::latestFrame(VideoFrame& outFrame) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_latest.isValid()) return false;
    outFrame = m_latest;
    return true;
}

void FFmpegMediaSource::decodeLoop() {
    const bool isNetwork = (m_kind == SourceKind::NetworkStream || m_kind == SourceKind::MobileWebRTC);

    while (m_running.load()) {
        AVFormatContext* fmt = nullptr;
        AVDictionary* opts = nullptr;
        if (isNetwork) {
            av_dict_set(&opts, "fflags", "nobuffer", 0);
            av_dict_set(&opts, "flags", "low_delay", 0);
            av_dict_set(&opts, "rtsp_transport", "tcp", 0);
            av_dict_set(&opts, "rw_timeout", "5000000", 0);
        }

        if (avformat_open_input(&fmt, m_urlOrPath.c_str(), nullptr, &opts) < 0) {
            av_dict_free(&opts);
            if (!isNetwork && !m_loop.load()) break;
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }
        av_dict_free(&opts);

        if (avformat_find_stream_info(fmt, nullptr) < 0) {
            avformat_close_input(&fmt);
            if (!isNetwork && !m_loop.load()) break;
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        int vIdx = -1;
        int aIdx = -1;
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            if (vIdx < 0 && fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                vIdx = static_cast<int>(i);
            } else if (aIdx < 0 && fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                aIdx = static_cast<int>(i);
            }
        }
        if (vIdx < 0 && aIdx < 0) {
            avformat_close_input(&fmt);
            break;
        }

        const AVStream* stream = (vIdx >= 0) ? fmt->streams[vIdx] : fmt->streams[aIdx];
        AVCodecContext* decCtx = nullptr;
        if (vIdx >= 0) {
            const AVCodec* dec = avcodec_find_decoder(fmt->streams[vIdx]->codecpar->codec_id);
            decCtx = dec ? avcodec_alloc_context3(dec) : nullptr;
            if (!dec || !decCtx || avcodec_parameters_to_context(decCtx, fmt->streams[vIdx]->codecpar) < 0 ||
                avcodec_open2(decCtx, dec, nullptr) < 0) {
                if (decCtx) avcodec_free_context(&decCtx);
                decCtx = nullptr;
                vIdx = -1;
            }
        }

        AVCodecContext* aDecCtx = nullptr;
        SwrContext* swr = nullptr;
        if (aIdx >= 0) {
            const AVCodec* aDec = avcodec_find_decoder(fmt->streams[aIdx]->codecpar->codec_id);
            aDecCtx = aDec ? avcodec_alloc_context3(aDec) : nullptr;
            if (aDec && aDecCtx && avcodec_parameters_to_context(aDecCtx, fmt->streams[aIdx]->codecpar) >= 0 &&
                avcodec_open2(aDecCtx, aDec, nullptr) >= 0) {
                AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
                AVChannelLayout inLayout{};
                if (aDecCtx->ch_layout.nb_channels > 0) {
                    av_channel_layout_copy(&inLayout, &aDecCtx->ch_layout);
                } else {
                    av_channel_layout_default(&inLayout, 2);
                }
                if (swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_FLT, 48000,
                                        &inLayout, aDecCtx->sample_fmt,
                                        aDecCtx->sample_rate > 0 ? aDecCtx->sample_rate : 48000,
                                        0, nullptr) < 0 || !swr || swr_init(swr) < 0) {
                    if (swr) swr_free(&swr);
                }
                av_channel_layout_uninit(&inLayout);
            } else {
                if (aDecCtx) avcodec_free_context(&aDecCtx);
                aDecCtx = nullptr;
                aIdx = -1;
            }
        }
        m_hasAudio.store(aIdx >= 0 && aDecCtx != nullptr && swr != nullptr);

        if (vIdx < 0 && aIdx < 0) {
            avformat_close_input(&fmt);
            break;
        }

        // Compute pacing interval for local video files (respects slow-motion playbackSpeed!)
        double fps = 30.0;
        double baseFrameDelayMs = 33.33;
        if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0) {
            const double candidate = av_q2d(stream->avg_frame_rate);
            if (candidate > 1.0 && candidate < 120.0) {
                fps = candidate;
                baseFrameDelayMs = 1000.0 / fps;
            }
        }
        const double tbSec = av_q2d(stream->time_base);
        double streamDur = 0.0;
        if (fmt->duration > 0 && fmt->duration != AV_NOPTS_VALUE) {
            streamDur = static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE);
        } else if (stream->duration > 0 && stream->duration != AV_NOPTS_VALUE && tbSec > 0.0) {
            streamDur = static_cast<double>(stream->duration) * tbSec;
        } else if (fmt->bit_rate > 0 && fmt->pb) {
            const int64_t fsz = avio_size(fmt->pb);
            if (fsz > 0) {
                streamDur = (static_cast<double>(fsz) * 8.0) / static_cast<double>(fmt->bit_rate);
            }
        }
        m_fps.store(fps);
        m_durationSec.store(streamDur);
        m_positionSec.store(0.0);

        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        AVFrame* aFrame = av_frame_alloc();
        SwsContext* sws = nullptr;
        int lastW = 0, lastH = 0;
        AVPixelFormat lastFmt = AV_PIX_FMT_NONE;
        uint64_t decodedFrames = 0;
        uint64_t decodedAudioFrames = 0;
        double seekTargetSec = -1.0;
        std::vector<float> audioOutBuf;

        while (m_running.load()) {
            const float reqSeek = m_pendingSeekFraction.exchange(-1.0f);
            if (!isNetwork && reqSeek >= 0.0f) {
                const double knownDur = m_durationSec.load();
                const int64_t totalUs = (fmt->duration > 0 && fmt->duration != AV_NOPTS_VALUE)
                    ? fmt->duration
                    : static_cast<int64_t>(knownDur * static_cast<double>(AV_TIME_BASE));
                if (totalUs > 0) {
                    const int64_t targetUs = static_cast<int64_t>(static_cast<double>(totalUs) * static_cast<double>(reqSeek));
                    if (av_seek_frame(fmt, -1, targetUs, AVSEEK_FLAG_BACKWARD) >= 0) {
                        if (decCtx) avcodec_flush_buffers(decCtx);
                        if (aDecCtx) avcodec_flush_buffers(aDecCtx);
                        seekTargetSec = static_cast<double>(targetUs) / static_cast<double>(AV_TIME_BASE);
                        m_positionSec.store(seekTargetSec);
                    }
                }
            }

            const bool stepping = (m_stepBudget.load() > 0 || seekTargetSec >= 0.0);
            if (m_paused.load() && !stepping) {
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                continue;
            }

            const auto t0 = std::chrono::steady_clock::now();
            const int ret = av_read_frame(fmt, pkt);
            if (ret < 0) {
                if (m_loop.load() && !isNetwork && (decodedFrames > 1 || decodedAudioFrames > 0)) {
                    av_seek_frame(fmt, -1, 0, AVSEEK_FLAG_BACKWARD);
                    if (decCtx) avcodec_flush_buffers(decCtx);
                    if (aDecCtx) avcodec_flush_buffers(aDecCtx);
                    continue;
                }
                if (decodedFrames == 1 && decodedAudioFrames == 0 && m_loop.load() && !isNetwork) {
                    // Static image (PNG/JPG) — keep last frame alive without busy spinning
                    while (m_running.load() && m_loop.load()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                }
                break;
            }

            if (pkt->stream_index == aIdx && aDecCtx && swr) {
                if (avcodec_send_packet(aDecCtx, pkt) >= 0) {
                    while (m_running.load() && avcodec_receive_frame(aDecCtx, aFrame) == 0) {
                        const int outSamples = static_cast<int>(av_rescale_rnd(
                            swr_get_delay(swr, aDecCtx->sample_rate > 0 ? aDecCtx->sample_rate : 48000) + aFrame->nb_samples,
                            48000,
                            aDecCtx->sample_rate > 0 ? aDecCtx->sample_rate : 48000,
                            AV_ROUND_UP));
                        if (outSamples > 0) {
                            audioOutBuf.resize(static_cast<size_t>(outSamples) * 2);
                            uint8_t* outPtr[1] = {reinterpret_cast<uint8_t*>(audioOutBuf.data())};
                            const int conv = swr_convert(swr, outPtr, outSamples,
                                                         const_cast<const uint8_t**>(aFrame->extended_data),
                                                         aFrame->nb_samples);
                            if (conv > 0) {
                                decodedAudioFrames += static_cast<uint64_t>(conv);
                                std::function<void(const float*, size_t, uint32_t)> aCb;
                                {
                                    std::lock_guard<std::mutex> lock(m_cbMutex);
                                    aCb = m_onAudio;
                                }
                                if (aCb) {
                                    aCb(audioOutBuf.data(), static_cast<size_t>(conv), 48000);
                                }
                                if (vIdx < 0 && !isNetwork) {
                                    // Audio-only file: pace smoothly at 48kHz real time & track position
                                    const double aTb = av_q2d(fmt->streams[aIdx]->time_base);
                                    double pos = static_cast<double>(decodedAudioFrames) / 48000.0;
                                    if (aFrame->best_effort_timestamp != AV_NOPTS_VALUE && aTb > 0.0) {
                                        pos = std::max(0.0, static_cast<double>(aFrame->best_effort_timestamp) * aTb);
                                    }
                                    m_positionSec.store(pos);
                                    if (pos > m_durationSec.load()) m_durationSec.store(pos);
                                    const double curSpeed = static_cast<double>(std::clamp(m_playbackSpeed.load(), 0.25f, 2.0f));
                                    const double waitMs = (static_cast<double>(conv) * 1000.0 / 48000.0) / curSpeed;
                                    if (waitMs > 1.0) {
                                        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(waitMs * 1000.0)));
                                    }
                                }
                            }
                        }
                    }
                }
                av_packet_unref(pkt);
                continue;
            }

            if (pkt->stream_index != vIdx || !decCtx) {
                av_packet_unref(pkt);
                continue;
            }

            if (avcodec_send_packet(decCtx, pkt) >= 0) {
                while (m_running.load() && avcodec_receive_frame(decCtx, frame) == 0) {
                    if (seekTargetSec >= 0.0) {
                        if (m_pendingSeekFraction.load() >= 0.0f) {
                            break; // Newer scrub position arrived; jump straight to it
                        }
                        if (frame->best_effort_timestamp != AV_NOPTS_VALUE && tbSec > 0.0) {
                            const double frameSec = std::max(0.0, static_cast<double>(frame->best_effort_timestamp) * tbSec);
                            if (frameSec + (0.5 / std::max(1.0, fps)) < seekTargetSec) {
                                continue; // Fast-forward from keyframe to exact target frame
                            }
                        }
                        seekTargetSec = -1.0;
                    }
                    const int w = frame->width;
                    const int h = frame->height;
                    const auto srcFmt = static_cast<AVPixelFormat>(frame->format);
                    if (w <= 0 || h <= 0) continue;

                    if (!sws || lastW != w || lastH != h || lastFmt != srcFmt) {
                        if (sws) sws_freeContext(sws);
                        sws = sws_getContext(w, h, srcFmt, w, h, AV_PIX_FMT_BGRA,
                                             SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                        lastW = w;
                        lastH = h;
                        lastFmt = srcFmt;
                    }
                    if (!sws) continue;

                    VideoFrame out;
                    out.width = static_cast<uint32_t>(w);
                    out.height = static_cast<uint32_t>(h);
                    out.stride = out.width * 4;
                    out.format = PixelFormat::BGRA8;
                    out.timestampNs = nowNs();
                    out.data.resize(static_cast<size_t>(out.stride) * out.height);

                    uint8_t* dstData[4] = {out.data.data(), nullptr, nullptr, nullptr};
                    int dstLinesize[4] = {static_cast<int>(out.stride), 0, 0, 0};
                    sws_scale(sws, frame->data, frame->linesize, 0, h, dstData, dstLinesize);

                    {
                        std::lock_guard<std::mutex> lock(m_frameMutex);
                        m_latest = std::move(out);
                        ++m_revision;
                    }
                    ++decodedFrames;
                    if (!isNetwork) {
                        double pos = static_cast<double>(decodedFrames) / fps;
                        if (frame->best_effort_timestamp != AV_NOPTS_VALUE && tbSec > 0.0) {
                            pos = std::max(0.0, static_cast<double>(frame->best_effort_timestamp) * tbSec);
                        }
                        m_positionSec.store(pos);
                        if (pos > m_durationSec.load()) m_durationSec.store(pos);
                        const double trimOut = m_trimOutSec.load();
                        if (!m_loop.load() && trimOut > 0.1 && pos >= trimOut) {
                            av_packet_unref(pkt);
                            goto finish_clip;
                        }
                    }

                    if (m_stepBudget.load() > 0) {
                        m_stepBudget.fetch_sub(1);
                    } else if (!isNetwork) {
                        const double curSpeed = static_cast<double>(std::clamp(m_playbackSpeed.load(), 0.25f, 2.0f));
                        const double curFrameDelayMs = baseFrameDelayMs / curSpeed;
                        const auto elapsedMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0).count();
                        const double waitMs = curFrameDelayMs - elapsedMs;
                        if (waitMs > 1.0) {
                            std::this_thread::sleep_for(
                                std::chrono::microseconds(static_cast<int64_t>(waitMs * 1000.0)));
                        }
                    }
                }
            }
            av_packet_unref(pkt);
        }
finish_clip:
        if (sws) sws_freeContext(sws);
        if (swr) swr_free(&swr);
        av_frame_free(&aFrame);
        av_frame_free(&frame);
        av_packet_free(&pkt);
        if (aDecCtx) avcodec_free_context(&aDecCtx);
        if (decCtx) avcodec_free_context(&decCtx);
        avformat_close_input(&fmt);

        if (!isNetwork && !m_loop.load()) {
            break;
        }
        if (isNetwork && m_running.load()) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }

    const bool naturalEnd = m_running.load();
    m_running.store(false);
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        cb = m_onFinished;
    }
    if (naturalEnd && cb) {
        cb();
    }
}

} // namespace cc
