#pragma once
// One complete Annex B access unit per Cafe call. Packet-owned metadata
// follows the decoded picture through B-frame reordering, including drain.
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace nwii::runtime::h264 {
class SoftwareDecoder {
    struct Request {
        uint32_t destination;
        double timestamp;
    };
    AVCodecContext* ctx_{};
    AVPacket* packet_{};
    AVFrame* frame_{};
    std::vector<uint8_t> spare_;
public:
    void recycle(std::vector<uint8_t>& pixels) {
        if (pixels.size()<=4*1024*1024) spare_.swap(pixels);
    }
private:
    bool open() {
        const auto* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        if (!codec) return false;
        ctx_ = avcodec_alloc_context3(codec);
        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        if (ctx_ && packet_ && frame_) {
            ctx_->thread_count = 1;
            ctx_->thread_type = 0;
            ctx_->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
            if (avcodec_open2(ctx_, codec, nullptr) == 0) return true;
        }
        reset();
        return false;
    }
    template<class Frame>
    bool copy_picture(std::vector<Frame>& output) {
        const auto& f = *frame_;
        if (!f.opaque_ref || f.opaque_ref->size != sizeof(Request) || f.decode_error_flags ||
            f.width <= 0 || f.height <= 0 || f.width > 4096 || f.height > 4096 ||
            (f.width & 1) || (f.height & 1) || f.format != AV_PIX_FMT_YUV420P ||
            f.linesize[0] < f.width || f.linesize[1] < f.width / 2 || f.linesize[2] < f.width / 2)
            return false;
        Request req{};
        std::memcpy(&req, f.opaque_ref->data, sizeof req);
        const auto w = uint32_t(f.width), h = uint32_t(f.height), pitch = (w + 255u) & ~255u;
        Frame out{req.destination, w, h, pitch, req.timestamp, {}};
        const size_t bytes=size_t(pitch)*h*3/2;
        // The decoder fills every byte only when the rows are tightly packed.
        if(w==pitch && spare_.size()==bytes) out.pixels.swap(spare_);
        else out.pixels.resize(bytes);
        for (unsigned y = 0; y < h; ++y)
            std::memcpy(out.pixels.data() + y * pitch, f.data[0] + y * f.linesize[0], w);
        for (unsigned y = 0; y < h / 2; ++y) {
            const auto* u = f.data[1] + y * f.linesize[1];
            const auto* v = f.data[2] + y * f.linesize[2];
            auto* uv = out.pixels.data() + (h + y) * pitch;
            for (unsigned x = 0; x < w / 2; ++x) {
                uv[2*x] = u[x];
                uv[2*x+1] = v[x];
            }
        }
        output.push_back(std::move(out));
        return true;
    }
public:
    SoftwareDecoder() = default;
    SoftwareDecoder(const SoftwareDecoder&) = delete;
    SoftwareDecoder& operator=(const SoftwareDecoder&) = delete;
    ~SoftwareDecoder() { reset(); }
    void reset() {
        std::vector<uint8_t>().swap(spare_);
        av_packet_free(&packet_);
        av_frame_free(&frame_);
        avcodec_free_context(&ctx_);
    }
    bool active() const { return ctx_ != nullptr; }
    template<class Frame>
    bool submit(std::span<const uint8_t> bytes, uint32_t dest, double timestamp, std::vector<Frame>& out) {
        const bool drain = bytes.empty();
        if (!ctx_ && (drain || !open())) return drain;
        if (!drain) {
            if (bytes.size() > 32u * 1024 * 1024 || av_new_packet(packet_, int(bytes.size())) < 0)
                return false;
            std::memcpy(packet_->data, bytes.data(), bytes.size());
            const Request req{dest, timestamp};
            packet_->opaque_ref = av_buffer_alloc(sizeof req);
            if (!packet_->opaque_ref) { av_packet_unref(packet_); return false; }
            std::memcpy(packet_->opaque_ref->data, &req, sizeof req);
        }
        const int rc = avcodec_send_packet(ctx_, drain ? nullptr : packet_);
        av_packet_unref(packet_);
        if (rc < 0) return false;
        for (;;) {
            const int status = avcodec_receive_frame(ctx_, frame_);
            if (drain && status == AVERROR_EOF) { reset(); return true; }
            if (!drain && status == AVERROR(EAGAIN)) return true;
            if (status < 0) return false;
            const bool ok = copy_picture(out);
            av_frame_unref(frame_);
            if (!ok) return false;
        }
    }
};
} // namespace nwii::runtime::h264
