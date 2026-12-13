#include "media.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>
#include <wmcodecdsp.h>
namespace cf {
// Limited range BT.709. Compress each 2x2 block to one pair of interleaved chroma values.
static void toNV12(const Surface& src, BYTE* dst) {
    int w = src.w, h = src.h;
    BYTE* chroma = dst + size_t(w) * h;
    for (int y = 0; y < h; y += 2) {
        const BYTE* a = reinterpret_cast<const BYTE*>(src.pixels + size_t(y) * w);
        const BYTE* b = a + w * 4;
        auto ya = dst + y * w;
        auto yb = ya + w;
        for (int x = 0; x < w; x += 2, a += 8, b += 8) {
            auto luma = [](const BYTE* p) { return BYTE(((47 * p[2] + 157 * p[1] + 16 * p[0] + 128) >> 8) + 16); };
            ya[x] = luma(a);
            ya[x + 1] = luma(a + 4);
            yb[x] = luma(b);
            yb[x + 1] = luma(b + 4);
            int r = a[2] + a[6] + b[2] + b[6], g = a[1] + a[5] + b[1] + b[5], bl = a[0] + a[4] + b[0] + b[4];
            *chroma++ = BYTE(((-26 * r - 86 * g + 112 * bl + 512) >> 10) + 128);
            *chroma++ = BYTE(((112 * r - 102 * g - 10 * bl + 512) >> 10) + 128);
        }
    }
}
static ComPtr<IMFMediaType> picture(GUID fmt, int w, int h, int fps) {
    ComPtr<IMFMediaType> p;
    check(MFCreateMediaType(&p), "无法创建图像类型");
    p->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    p->SetGUID(MF_MT_SUBTYPE, fmt);
    p->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    p->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    p->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    p->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    p->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    MFSetAttributeSize(p.Get(), MF_MT_FRAME_SIZE, w, h);
    MFSetAttributeRatio(p.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(p.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    return p;
}
static ComPtr<IMFMediaType> sound(bool aac) {
    ComPtr<IMFMediaType> p;
    check(MFCreateMediaType(&p), "无法创建声音类型");
    p->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    p->SetGUID(MF_MT_SUBTYPE, aac ? MFAudioFormat_AAC : MFAudioFormat_PCM);
    p->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    p->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    p->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    p->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, aac ? 12000 : rate * 2);
    p->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, aac ? 1 : 2);
    if (aac) {
        p->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        p->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
    }
    return p;
}
struct Movie::Impl {
    ComPtr<IMFSinkWriter> sink;
    DWORD video = 0, audio = DWORD(-1);
    Surface scaled;
    void open(const fs::path& file, int w, int h, Settings s, bool allow, bool fragments) {
        ComPtr<IMFAttributes> attr;
        check(MFCreateAttributes(&attr, 5), "无法创建编码参数");
        attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, allow);
        attr->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        attr->SetGUID(MF_TRANSCODE_CONTAINERTYPE,
                      fragments ? MFTranscodeContainerType_FMPEG4 : MFTranscodeContainerType_MPEG4);
        check(MFCreateSinkWriterFromURL(file.c_str(), nullptr, attr.Get(), &sink), "无法建立 MP4 文件");
        auto out = picture(MFVideoFormat_H264, w, h, s.fps);
        double density = std::array{.040, .076, .134}[s.quality];
        auto bitrate = clamp(int(double(w) * h * 30 * density * std::pow(s.fps / 30., .68)), 350000, 58000000);
        out->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        check(sink->AddStream(out.Get(), &video), "系统缺少 H.264 视频编码器");
        if (s.system || s.mic)
            check(sink->AddStream(sound(true).Get(), &audio), "系统缺少 AAC 音频编码器");
        auto in = picture(MFVideoFormat_NV12, w, h, s.fps);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
        ComPtr<IMFAttributes> opt;
        MFCreateAttributes(&opt, 4);
        opt->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        opt->SetUINT32(CODECAPI_AVEncMPVGOPSize, s.fps * 2);
        opt->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
        opt->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, bitrate);
        check(sink->SetInputMediaType(video, in.Get(), opt.Get()), "无法启用视频编码，请降低尺寸或帧率");
        if (audio != DWORD(-1))
            check(sink->SetInputMediaType(audio, sound(false).Get(), nullptr), "无法编码麦克风声音");
        check(sink->BeginWriting(), "无法启动编码器");
    }
    template <class Fill> void sample(DWORD stream, Tick start, Tick duration, DWORD n, Fill fill) {
        ComPtr<IMFSample> s;
        ComPtr<IMFMediaBuffer> b;
        BYTE* p = nullptr;
        check(MFCreateMemoryBuffer(n, &b), "无法分配媒体缓冲");
        check(b->Lock(&p, nullptr, nullptr), "无法写入媒体缓冲");
        fill(p);
        b->Unlock();
        b->SetCurrentLength(n);
        check(MFCreateSample(&s), "无法创建数据帧");
        s->AddBuffer(b.Get());
        s->SetSampleTime(start);
        s->SetSampleDuration(duration);
        check(sink->WriteSample(stream, s.Get()), "录制写入失败，请检查磁盘空间或降低帧率");
    }
};
Movie::Movie(const fs::path& file, int width, int height, const Settings& s, bool allowHardware) {
    if (fs::exists(file))
        throw std::runtime_error("录制文件已存在");
    double scale =
        std::min({1., double(s.maxEdge ? s.maxEdge : 4096) / max(width, height), 4096. / width, 2304. / height});
    w = max(64, int(width * scale) & ~1);
    h = max(64, int(height * scale) & ~1);
    for (bool fragments : {true, false})
        for (bool allow : {true, false}) {
            if (allow && !allowHardware)
                continue;
            try {
                impl = std::make_unique<Impl>();
                impl->open(file, w, h, s, allow, fragments);
                hardwareAllowed = allow;
                fragmented = fragments;
                return;
            } catch (...) {
                impl.reset();
                std::error_code ec;
                fs::remove(file, ec);
                if (!allow && !fragments)
                    throw;
            }
        }
}
Movie::~Movie() {
    if (impl && impl->sink)
        impl->sink->Finalize();
}
void Movie::frame(const Surface& frame, Tick pts, Tick duration) {
    const Surface* src = &frame;
    if (frame.w != w || frame.h != h) {
        impl->scaled.resize(w, h);
        impl->scaled.fit(frame);
        src = &impl->scaled;
    }
    impl->sample(impl->video, pts, duration, w * h * 3 / 2, [&](BYTE* dst) { toNV12(*src, dst); });
}
void Movie::audio(std::span<const int16_t> pcm, Tick firstSample) {
    if (pcm.empty() || impl->audio == DWORD(-1))
        return;
    Tick start = firstSample * second / rate, end = (firstSample + Tick(pcm.size())) * second / rate;
    impl->sample(impl->audio, start, end - start, DWORD(pcm.size_bytes()),
                 [&](BYTE* data) { memcpy(data, pcm.data(), pcm.size_bytes()); });
}
void Movie::close() {
    if (!impl->sink)
        return;
    HRESULT hr = impl->sink->Finalize();
    impl->sink.Reset();
    check(hr, "MP4 收尾失败，临时文件已保留");
}
} // namespace cf
