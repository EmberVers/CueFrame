#include "audio.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <mmsystem.h>
#include <future>
namespace cf {
static ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> e;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e)),
          "无法连接 Windows 音频服务");
    return e;
}
json devices() {
    json list = json::array();
    ComPtr<IMMDeviceCollection> items;
    check(enumerator()->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &items), "无法获取麦克风列表");
    UINT n = 0;
    items->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> d;
        ComPtr<IPropertyStore> props;
        if (FAILED(items->Item(i, &d)) || FAILED(d->OpenPropertyStore(STGM_READ, &props)))
            continue;
        LPWSTR id = nullptr;
        PROPVARIANT name{};
        if (SUCCEEDED(d->GetId(&id)) && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) &&
            name.vt == VT_LPWSTR)
            list.push_back({{"id", utf8(id)}, {"name", utf8(name.pwszVal)}});
        PropVariantClear(&name);
        CoTaskMemFree(id);
    }
    return list;
}
Levels Mixer::process(std::span<const float> mic, std::span<const float> loop, std::span<int16_t> out) {
    Levels l;
    const float manual = std::pow(10.f, cfg.gain / 20.f);
    // 10 ms detection blocks. Change gain smoothly, never amplify digital silence.
    for (size_t i = 0; i < out.size();) {
        size_t n = min<size_t>(480, out.size() - i);
        float sum = 0, buf[480]{};
        for (size_t j = 0; j < n; ++j) {
            float x = cfg.mic ? mic[i + j] : 0;
            if (!std::isfinite(x))
                x = 0;
            l.input = max(l.input, std::abs(x));
            float hp = 0.991f * (prevY + x - prevX);
            prevY = hp;
            prevX = x;
            buf[j] = cfg.enhance ? hp : x;
            sum += buf[j] * buf[j];
        }
        float rms = std::sqrt(sum / float(n));
        if (rms > .0009f)
            l.silent = false;
        // Auto boost is bounded by +12 dB on top of the user's gain.
        if (cfg.enhance && rms > .0014f) {
            float target = clamp(.115f / (rms * manual), .25f, 4.f);
            autoGain += (target - autoGain) * (target < autoGain ? .26f : .045f);
        }
        float gate = cfg.enhance ? clamp((rms - .00018f) * 1000.f, .20f, 1.f) : 1.f;
        for (size_t j = 0; j < n; ++j) {
            floorGain += (gate - floorGain) * (gate > floorGain ? .022f : .00023f);
            float x = buf[j] * floorGain * manual * autoGain;
            float a = std::abs(x);
            envelope = max(a, envelope * .99975f);
            float desired = cfg.enhance && envelope > .39f ? std::pow(.39f / envelope, .75f) : 1.f;
            compressor += (desired - compressor) * (desired < compressor ? .04f : .00023f);
            float voice = x * compressor;
            l.speech = max(l.speech, std::abs(voice));
            float mixed = voice + (cfg.system ? loop[i + j] * cfg.systemVolume * .01f : 0);
            if (!std::isfinite(mixed))
                mixed = 0;
            // Smooth knee prevents wrap-around even on suddenly loud syllables.
            float absV = std::abs(mixed);
            if (absV > .77f)
                mixed = std::copysign(.77f + .18f * std::tanh((absV - .77f) / .18f), mixed);
            l.peak = max(l.peak, std::abs(mixed));
            out[i + j] = int16_t(std::lround(mixed * 32767));
        }
        i += n;
    }
    return l;
}
struct AudioDevice::Impl {
    // Packet timestamps rather than the number of delivered packets determine placement.
    // This keeps silence in loopback and removes a pause from both sources identically.
    struct Chunk {
        Tick at;
        vector<float> samples;
        Tick end() const { return at + Tick(samples.size()) * second / rate; }
    };
    std::atomic<bool> paused = false;
    std::mutex lock;
    std::deque<Chunk> queue;
    string error;
    std::jthread worker;
    void run(const string& id, bool system, std::promise<void>& started, std::stop_token stop,
             std::stop_token cancelled) {
        auto stopping = [&] { return stop.stop_requested() || cancelled.stop_requested(); };
        auto e = enumerator();
        ComPtr<IMMDevice> device;
        if (system || id.empty())
            check(e->GetDefaultAudioEndpoint(system ? eRender : eCapture, eConsole, &device),
                  system ? "未找到默认扬声器，请关闭系统声音或连接设备" : "未找到默认麦克风，请连接设备或关闭麦克风");
        else
            check(e->GetDevice(wide(id).c_str(), &device), "所选麦克风已断开，请重新选择");
        ComPtr<IAudioClient> client;
        check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client), "无法启用音频设备");
        WAVEFORMATEX* raw = nullptr;
        check(client->GetMixFormat(&raw), "无法获取音频格式");
        std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> format(raw, CoTaskMemFree);
        auto tag = raw->wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE && raw->cbSize >= 22)
            tag = WORD(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(raw)->SubFormat.Data1);
        const bool floating = tag == WAVE_FORMAT_IEEE_FLOAT;
        const int stride = raw->wBitsPerSample / 8;
        if (!raw->nChannels || raw->nSamplesPerSec < 8000 || raw->nSamplesPerSec > 384000 ||
            !((floating && stride == 4) || (tag == WAVE_FORMAT_PCM && stride >= 2 && stride <= 4)))
            throw std::runtime_error("设备格式不兼容。请在系统中选用 16 位或浮点格式");
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, system ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0, 2000000, 0, raw,
                                 nullptr),
              system ? "系统声音不可用，请关闭后重试" : "麦克风不可用，请检查 Windows 麦克风隐私权限和设备占用");
        ComPtr<IAudioCaptureClient> capture;
        check(client->GetService(IID_PPV_ARGS(&capture)), "无法连接音频流");
        if (stopping())
            throw std::runtime_error("已取消录制");
        check(client->Start(), "音频输入启动失败");
        started.set_value();
        DWORD task = 0;
        HANDLE priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
        struct Back {
            HANDLE h;
            ~Back() {
                if (h)
                    AvRevertMmThreadCharacteristics(h);
            }
        } back{priority};
        Tick last = 0;
        while (!stopping()) {
            if (paused.load()) {
                check(client->Stop(), "暂停音频设备失败");
                check(client->Reset(), "重置音频设备失败");
                while (paused.load() && !stopping())
                    Sleep(4);
                if (stopping())
                    break;
                last = 0;
                check(client->Start(), "无法恢复音频输入");
                continue;
            }
            UINT32 frames = 0;
            check(capture->GetNextPacketSize(&frames),
                  system ? "系统声音设备已断开" : "麦克风已断开，已停止录制并保留已有内容");
            if (!frames) {
                Sleep(3);
                continue;
            }
            BYTE* bytes = nullptr;
            DWORD flags = 0;
            UINT64 dev = 0, qpc = 0;
            check(capture->GetBuffer(&bytes, &frames, &flags, &dev, &qpc), "音频输入中断");
            auto sampleAt = [&](int f) {
                if (!bytes || (flags & AUDCLNT_BUFFERFLAGS_SILENT))
                    return 0.f;
                const BYTE* p = bytes + f * raw->nBlockAlign;
                float sum = 0, dominant = 0;
                for (int ch = 0; ch < raw->nChannels; ++ch, p += stride) {
                    float x = 0;
                    if (floating)
                        memcpy(&x, p, 4);
                    else {
                        int32_t v = 0;
                        memcpy(reinterpret_cast<BYTE*>(&v) + 4 - stride, p, stride);
                        x = float(v / 2147483648.);
                    }
                    if (std::abs(x) > std::abs(dominant))
                        dominant = x;
                    sum += x;
                }
                float mean = sum / raw->nChannels;
                return !system && std::abs(mean) < .45f * std::abs(dominant) ? dominant : mean;
            };
            Chunk c{Tick(qpc), {}};
            auto count = size_t(std::llround(double(frames) * rate / raw->nSamplesPerSec));
            if ((flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || !qpc || std::abs(c.at - now()) > second * 2)
                c.at = now() - Tick(count) * second / rate;
            if (last && std::abs(c.at - last) < 20000)
                c.at = last;
            c.samples.resize(count);
            for (size_t i = 0; i < count; ++i) {
                double f = double(i) * raw->nSamplesPerSec / rate;
                int k = min(int(f), int(frames) - 1);
                float a = sampleAt(k);
                c.samples[i] = a + (sampleAt(min(k + 1, int(frames) - 1)) - a) * float(f - k);
            }
            capture->ReleaseBuffer(frames);
            last = c.end();
            std::lock_guard hold(lock);
            queue.emplace_back(std::move(c));
            while (!queue.empty() && queue.front().end() < last - 8 * second)
                queue.pop_front();
        }
        client->Stop();
    }
};
AudioDevice::AudioDevice(const string& id, bool system, std::stop_token cancelled) : impl(std::make_unique<Impl>()) {
    std::promise<void> ready;
    auto initialized = ready.get_future();
    impl->worker = std::jthread([this, id, system, cancelled, started = std::move(ready)](std::stop_token st) mutable {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try {
            check(hr, "音频线程初始化失败");
            impl->run(id, system, started, st, cancelled);
        } catch (const std::exception& ex) {
            std::lock_guard hold(impl->lock);
            impl->error = ex.what();
            try {
                started.set_exception(std::current_exception());
            } catch (...) {
            }
        }
        if (SUCCEEDED(hr))
            CoUninitialize();
    });
    initialized.get();
}
AudioDevice::~AudioDevice() = default;
void AudioDevice::suspend(bool paused) {
    impl->paused = paused;
}
void AudioDevice::read(Tick at, std::span<float> out) {
    std::fill(out.begin(), out.end(), 0.f);
    std::lock_guard hold(impl->lock);
    if (!impl->error.empty())
        throw std::runtime_error(impl->error);
    while (!impl->queue.empty() && impl->queue.front().end() < at - 20000)
        impl->queue.pop_front();
    for (auto& c : impl->queue) {
        int pos = int(std::llround((c.at - at) * double(rate) / second));
        if (pos >= int(out.size()))
            break;
        int start = max(0, -pos), end = min(int(c.samples.size()), int(out.size()) - pos);
        if (end > start)
            std::copy(c.samples.begin() + start, c.samples.begin() + end, out.begin() + (pos + start));
    }
}
Audition::~Audition() {
    stop();
}
void Audition::stop() {
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    buffer.clear();
}
void Audition::finish() {
    if (!finishAt.load())
        finishAt = now();
}
static string wave(const vector<int16_t>& b) {
    DWORD n = DWORD(b.size() * 2);
    string out("RIFF....WAVEfmt \x10\0\0\0\x01\0\x01\0\x80\xbb\0\0\0\x77\x01\0\x02\0\x10\0data....", 44);
    memcpy(out.data() + 40, &n, 4);
    n += 36;
    memcpy(out.data() + 4, &n, 4);
    out.append(reinterpret_cast<const char*>(b.data()), b.size() * 2);
    return "data:audio/wav;base64," + base64(out);
}
json Audition::render(Settings s) {
    if (buffer.empty())
        throw std::runtime_error("没有录到声音，请再试一次");
    s.mic = true;
    s.system = false;
    Mixer mixer(s);
    vector<int16_t> raw(buffer.size()), processed(buffer.size());
    double energy = 0;
    float maxIn = 0, maxOut = 0;
    int active = 0;
    for (size_t i = 0; i < buffer.size(); i += 2400) {
        size_t n = min<size_t>(2400, buffer.size() - i);
        auto slice = std::span(buffer).subspan(i, n);
        auto l = mixer.process(slice, {}, std::span(processed).subspan(i, n));
        maxIn = max(maxIn, l.input);
        maxOut = max(maxOut, l.peak);
        for (size_t j = 0; j < n; j++) {
            float x = slice[j];
            raw[i + j] = int16_t(clamp(x, -1.f, 1.f) * 32767);
            if (!l.silent) {
                energy += double(x) * x;
                active++;
            }
        }
    }
    float rms = float(std::sqrt(energy / max(1, active)));
    int suggest = clamp(int(std::round(20 * std::log10(.09f / max(.00001f, rms)))), 0, 30);
    return {{"event", "audition"},
            {"raw", wave(raw)},
            {"out", wave(processed)},
            {"suggest", suggest},
            {"max", maxIn},
            {"peak", maxOut},
            {"heard", active >= rate / 10},
            {"duration", buffer.size() / double(rate)}};
}
void Audition::adjust(Settings s, std::function<void(json)> post) {
    if (worker.joinable())
        worker.join();
    if (!buffer.empty())
        post(render(s));
}
void Audition::start(Settings s, std::function<void(json)> post, std::unique_ptr<Sound> fixture) {
    stop();
    finishAt = 0;
    s.mic = true;
    s.system = false;
    worker = std::jthread([this, s, post, mic = std::move(fixture)](std::stop_token stop) mutable {
        try {
            if (!mic)
                mic = std::make_unique<AudioDevice>(s.device, false);
            Mixer mix(s);
            Tick t = now();
            vector<float> buf(2400);
            vector<int16_t> pcm(2400);
            // Early finish keeps every sample up to the click, including a partial last block.
            // Navigation/cancellation uses stop_requested and drops the sample instead.
            constexpr int maxDuration = 30;
            while (buffer.size() < rate * maxDuration) {
                Tick at = t + Tick(buffer.size()) * second / rate;
                Tick until = at + second / 20;
                while (!stop.stop_requested()) {
                    Tick limit = finishAt.load();
                    if (limit)
                        until = min(until, limit);
                    if (now() >= until + second / 25)
                        break;
                    Sleep(4);
                }
                if (stop.stop_requested())
                    return;
                if (until <= at)
                    break;
                size_t n = min<size_t>(buf.size(), size_t((until - at) * rate / second));
                if (!n)
                    break;
                auto in = std::span(buf).first(n);
                mic->read(at, in);
                auto l = mix.process(in, {}, std::span(pcm).first(n));
                buffer.insert(buffer.end(), in.begin(), in.end());
                post({{"event", "level"},
                      {"input", l.input},
                      {"out", l.peak},
                      {"duration", buffer.size() / double(rate)}});
                if (finishAt.load() && until >= finishAt.load())
                    break;
            }
            mic.reset();
            if (!stop.stop_requested())
                post(render(s));
        } catch (const std::exception& e) {
            if (!stop.stop_requested())
                post({{"event", "error"}, {"error", e.what()}});
        }
    });
}
} // namespace cf
