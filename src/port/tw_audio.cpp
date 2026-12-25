/*
 * AVFoundation audio on AAudio.
 *
 * Sound effects: AVAudioPlayerNode voices play decoded buffers with pitch and
 * looping. Music: AVAudioPlayer streams its file through MediaCodec. Both are
 * mixed in the AAudio callback.
 */
#include "macho_loader.h"
#include "tw_platform.h"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
int oh2_libc_wrapper_translate_path(const char *darwin_path, char *out_buf, size_t out_sz);
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TW_AUDIO", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TW_AUDIO", __VA_ARGS__)

namespace {

using Samples = std::shared_ptr<std::vector<float>>;   /* mono */

void *retain(void *o) { return oh2_objc_retain_object(o); }

std::string real_path(void *ns_path) {
    char b[1024], out[1024];
    const char *s = ns_path ? darwin_cfstring_utf8(ns_path, b, sizeof(b)) : nullptr;
    if (!s) return "";
    if (strncmp(s, "file://", 7) == 0) s += 7;
    return oh2_libc_wrapper_translate_path(s, out, sizeof(out)) < 0 ? s : out;
}
/* Accepts an NSURL or a string. */
std::string url_path(void *url) {
    if (!url) return "";
    static const char *path_sel = oh2_objc_intern_selector("path");
    if (oh2_objc_responds(url, path_sel)) url = ((void *(*)(void *, const char *))oh2_objc_msgSend)(url, path_sel);
    return real_path(url);
}

/* 4-point Hermite; t in [0, 1) between b and c. */
float hermite(float a, float b, float c, float d, float t) {
    float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

/* ---------------------------------------------------------------- sound effect voices */

struct Voice {
    Samples data;               /* playing now */
    Samples next;               /* starts when data ends (a loop ends at its loop point) */
    bool loop = false, next_loop = false, playing = false;
    double pos = 0, source_rate = 22050, played = 0;
    float rate = 1, volume = 1, applied = 1;
};

/* ---------------------------------------------------------------- streamed music */

class Music {
public:
    explicit Music(const std::string &path) {
        fd_ = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st;
        if (fd_ < 0 || fstat(fd_, &st) != 0) { LOGE("cannot open %s", path.c_str()); return; }
        extractor_ = AMediaExtractor_new();
        if (AMediaExtractor_setDataSourceFd(extractor_, fd_, 0, st.st_size) != AMEDIA_OK) { LOGE("unreadable %s", path.c_str()); return; }
        AMediaFormat *f = AMediaExtractor_getTrackFormat(extractor_, 0);
        const char *mime = nullptr;
        int32_t rate = 0;
        int64_t us = 0;
        AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime);
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels_);
        AMediaFormat_getInt64(f, AMEDIAFORMAT_KEY_DURATION, &us);
        rate_ = rate;
        duration_ = (double)us * 1e-6;
        AMediaExtractor_selectTrack(extractor_, 0);
        ok_ = mime && rate > 0 && channels_ >= 1 && channels_ <= 2 && open_decoder();
        AMediaFormat_delete(f);
        if (!ok_) { LOGE("no decoder for %s", path.c_str()); return; }
        ring_.resize((size_t)rate * 2);   /* one second, stereo */
    }
    ~Music() {
        {
            std::lock_guard<std::mutex> lk(m_);
            quit_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        close_decoder();
        if (extractor_) AMediaExtractor_delete(extractor_);
        if (fd_ >= 0) close(fd_);
    }
    bool ok() const { return ok_; }
    double duration() const { return duration_; }
    void play() {
        std::lock_guard<std::mutex> lk(m_);
        if (!ok_ || (ended_ && head_ == tail_)) return;
        playing_ = true;
        if (!thread_.joinable()) thread_ = std::thread([this] { decode(); });
    }
    void pause() { std::lock_guard<std::mutex> lk(m_); playing_ = false; }
    bool playing() { std::lock_guard<std::mutex> lk(m_); return playing_; }
    void set_loops(int64_t n) { std::lock_guard<std::mutex> lk(m_); loops_ = n; }
    void set_volume(float v) { std::lock_guard<std::mutex> lk(m_); volume_ = v; }
    float volume() { std::lock_guard<std::mutex> lk(m_); return volume_; }
    double time() {
        std::lock_guard<std::mutex> lk(m_);
        double t = base_ + played_ / rate_;
        return duration_ > 0 ? fmod(t, duration_) : t;
    }
    void seek(double t) {
        std::lock_guard<std::mutex> lk(m_);
        if (!ok_ || (t == base_ && played_ == 0 && seek_ < 0)) return;
        base_ = std::max(0.0, t);
        played_ = 0;
        seek_ = base_;
        head_ = tail_ = 0;
        frac_ = 0;
        ended_ = false;
        cv_.notify_all();
    }
    /* Audio callback. */
    void mix(float *out, int frames, double out_rate) {
        std::lock_guard<std::mutex> lk(m_);
        if (!playing_) return;
        double step = rate_ / out_rate;
        size_t cap = ring_.size() / 2;
        float ramp = (volume_ - applied_) / (float)frames;
        for (int i = 0; i < frames; ++i) {
            if (tail_ - head_ < 4) {
                if (ended_) { playing_ = false; head_ = tail_; }
                break;
            }
            applied_ += ramp;
            for (size_t ch = 0; ch < 2; ++ch) {
                auto at = [&](uint64_t k) { return ring_[((head_ + k) % cap) * 2 + ch]; };
                out[i * 2 + (int)ch] += applied_ * hermite(at(0), at(1), at(2), at(3), (float)frac_);
            }
            frac_ += step;
            uint64_t adv = (uint64_t)frac_;
            adv = std::min(adv, tail_ - head_);
            head_ += adv;
            frac_ -= (double)adv;
            played_ += step;
        }
        applied_ = volume_;
        if (tail_ - head_ < cap / 2) cv_.notify_one();
    }

private:
    bool open_decoder() {
        close_decoder();
        AMediaFormat *f = AMediaExtractor_getTrackFormat(extractor_, 0);
        const char *mime = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime)) codec_ = AMediaCodec_createDecoderByType(mime);
        bool ok = codec_ && AMediaCodec_configure(codec_, f, nullptr, nullptr, 0) == AMEDIA_OK &&
                  AMediaCodec_start(codec_) == AMEDIA_OK;
        AMediaFormat_delete(f);
        if (!ok) close_decoder();
        return ok;
    }
    void close_decoder() {
        if (!codec_) return;
        AMediaCodec_stop(codec_);
        AMediaCodec_delete(codec_);
        codec_ = nullptr;
    }
    /* Android's media service can restart at any time, and every decoder dies with it. */
    void replace_decoder() {
        LOGE("the music decoder died, starting another one");
        while (!open_decoder()) {
            std::unique_lock<std::mutex> lk(m_);
            if (cv_.wait_for(lk, std::chrono::milliseconds(500), [&] { return quit_; })) return;
        }
        double t = time();
        std::lock_guard<std::mutex> lk(m_);
        if (seek_ >= 0) return;
        base_ = seek_ = t;
        played_ = frac_ = 0;
        head_ = tail_ = 0;
    }
    void decode() {
        bool input_done = false;
        while (true) {
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return quit_ || seek_ >= 0 || !ended_; });
                if (quit_) return;
                if (seek_ >= 0) {
                    AMediaExtractor_seekTo(extractor_, (int64_t)(seek_ * 1e6), AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                    AMediaCodec_flush(codec_);
                    seek_ = -1;
                    input_done = false;
                }
            }
            if (!input_done) {
                ssize_t in = AMediaCodec_dequeueInputBuffer(codec_, 0);
                if (in >= 0) {
                    size_t cap = 0;
                    uint8_t *b = AMediaCodec_getInputBuffer(codec_, (size_t)in, &cap);
                    ssize_t n = AMediaExtractor_readSampleData(extractor_, b, cap);
                    int64_t us = std::max<int64_t>(0, AMediaExtractor_getSampleTime(extractor_));
                    input_done = n < 0;
                    AMediaCodec_queueInputBuffer(codec_, (size_t)in, 0, (size_t)std::max<ssize_t>(n, 0), (uint64_t)us,
                                                 input_done ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0);
                    if (!input_done) AMediaExtractor_advance(extractor_);
                }
            }
            AMediaCodecBufferInfo info{};
            ssize_t o = AMediaCodec_dequeueOutputBuffer(codec_, &info, 10000);
            if (o == AMEDIACODEC_INFO_TRY_AGAIN_LATER || o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED ||
                o == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (o < 0) { replace_decoder(); continue; }
            size_t cap = 0;
            uint8_t *b = AMediaCodec_getOutputBuffer(codec_, (size_t)o, &cap);
            if (!b) { replace_decoder(); continue; }   /* some errors look like a buffer number */
            if (info.size > 0) push((const int16_t *)(b + info.offset), (size_t)info.size / 2 / (size_t)channels_);
            AMediaCodec_releaseOutputBuffer(codec_, (size_t)o, false);
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                std::lock_guard<std::mutex> lk(m_);
                if (seek_ >= 0) continue;
                if (loops_ == 0) { ended_ = true; continue; }
                if (loops_ > 0) --loops_;
                AMediaExtractor_seekTo(extractor_, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                AMediaCodec_flush(codec_);
                input_done = false;
            }
        }
    }
    void push(const int16_t *s, size_t frames) {
        std::unique_lock<std::mutex> lk(m_);
        uint64_t cap = ring_.size() / 2;
        while (frames > 0) {
            cv_.wait(lk, [&] { return quit_ || seek_ >= 0 || tail_ - head_ < cap; });
            if (quit_ || seek_ >= 0) return;
            for (; frames > 0 && tail_ - head_ < cap; --frames, s += channels_, ++tail_) {
                float *d = &ring_[(tail_ % cap) * 2];
                d[0] = (float)s[0] / 32768.0f;
                d[1] = (float)s[channels_ - 1] / 32768.0f;
            }
        }
    }

    int fd_ = -1;
    AMediaExtractor *extractor_ = nullptr;
    AMediaCodec *codec_ = nullptr;
    int32_t channels_ = 0;
    double rate_ = 44100, duration_ = 0;
    bool ok_ = false;

    std::mutex m_;
    std::condition_variable cv_;
    std::thread thread_;
    std::vector<float> ring_;
    uint64_t head_ = 0, tail_ = 0;
    double frac_ = 0, played_ = 0, base_ = 0, seek_ = -1;
    int64_t loops_ = 0;
    float volume_ = 1, applied_ = 0;
    bool playing_ = false, ended_ = false, quit_ = false;
};

/* ---------------------------------------------------------------- output */

std::mutex g_mix_mutex;                         /* voices and the music list */
std::vector<std::shared_ptr<Voice>> g_voices;
std::vector<std::shared_ptr<Music>> g_music;

std::mutex g_stream_mutex;
AAudioStream *g_stream = nullptr;
bool g_active = false;

void mix_voice(Voice &v, float *out, int frames, double out_rate) {
    if (!v.playing || !v.data) return;
    double step = v.source_rate * v.rate / out_rate;
    float ramp = (v.volume - v.applied) / (float)frames;
    for (int i = 0; i < frames; ++i) {
        const std::vector<float> &d = *v.data;
        int64_t n = (int64_t)d.size();
        if (v.pos >= (double)n) {
            if (v.loop && !v.next) {
                v.pos = fmod(v.pos, (double)n);
            } else if (v.next) {
                v.pos = 0;
                v.data.swap(v.next);
                v.next.reset();
                v.loop = v.next_loop;
                --i;
                continue;
            } else {
                break;   /* data stays referenced, so nothing is freed here */
            }
        }
        int64_t p = (int64_t)v.pos;
        auto at = [&](int64_t k) {
            if (v.loop) return d[(size_t)((k % n + n) % n)];
            return k < 0 || k >= n ? 0.0f : d[(size_t)k];
        };
        v.applied += ramp;
        float s = v.applied * hermite(at(p - 1), at(p), at(p + 1), at(p + 2), (float)(v.pos - (double)p));
        out[i * 2] += s;
        out[i * 2 + 1] += s;
        v.pos += step;
        v.played += step;
    }
    v.applied = v.volume;
}

aaudio_data_callback_result_t on_audio(AAudioStream *stream, void *, void *data, int32_t frames) {
    float *out = (float *)data;
    double rate = AAudioStream_getSampleRate(stream);
    memset(out, 0, sizeof(float) * 2 * (size_t)frames);
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    for (auto &v : g_voices) mix_voice(*v, out, frames, rate);
    for (auto &m : g_music) m->mix(out, frames, rate);
    for (int i = 0; i < frames * 2; ++i) out[i] = std::min(1.0f, std::max(-1.0f, out[i]));
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void open_stream();
void close_stream() {
    if (!g_stream) return;
    AAudioStream_requestStop(g_stream);
    AAudioStream_close(g_stream);
    g_stream = nullptr;
}
/* Headphones plugged in or out: the stream is dead, reopen it off the callback thread. */
void on_audio_error(AAudioStream *stream, void *, aaudio_result_t error) {
    LOGI("audio device changed: %s", AAudio_convertResultToText(error));
    std::thread([stream] {
        {
            std::lock_guard<std::mutex> lk(g_stream_mutex);
            if (g_stream != stream) return;
            close_stream();
        }
        /* The new device may need a moment. */
        for (int attempt = 0; attempt < 20; ++attempt) {
            {
                std::lock_guard<std::mutex> lk(g_stream_mutex);
                if (!g_active || g_stream) return;
                open_stream();
                if (g_stream) return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }).detach();
}
void open_stream() {
    AAudioStreamBuilder *b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(b, on_audio, nullptr);
    AAudioStreamBuilder_setErrorCallback(b, on_audio_error, nullptr);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &g_stream);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) { LOGE("cannot open audio: %s", AAudio_convertResultToText(r)); g_stream = nullptr; return; }
    AAudioStream_setBufferSizeInFrames(g_stream, AAudioStream_getFramesPerBurst(g_stream) * 2);
    r = AAudioStream_requestStart(g_stream);
    LOGI("audio at %d Hz, burst %d: %s", AAudioStream_getSampleRate(g_stream), AAudioStream_getFramesPerBurst(g_stream),
         AAudio_convertResultToText(r));
    if (r != AAUDIO_OK) close_stream();
}

/* ---------------------------------------------------------------- CAF files */

uint64_t be(const uint8_t *p, int n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }

void decode_ima4(const uint8_t *in, size_t packets, std::vector<float> &out) {
    static const int16_t steps[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
        118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
        1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static const int8_t moves[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    int pred = 0, idx = 0;
    out.reserve(packets * 64);
    for (size_t k = 0; k < packets; ++k, in += 34) {
        /* The header only stores the top 9 bits; keep the running value while it agrees. */
        int head = (int16_t)(in[0] << 8 | in[1]);
        int head_pred = head & ~0x7F, head_idx = std::min(head & 0x7F, 88);
        if (k == 0 || head_idx != idx || abs(head_pred - pred) > 0x7F) pred = head_pred;
        idx = head_idx;
        for (int i = 0; i < 64; ++i) {
            int nib = i & 1 ? in[2 + i / 2] >> 4 : in[2 + i / 2] & 15;
            int step = steps[idx], diff = step >> 3;
            if (nib & 1) diff += step >> 2;
            if (nib & 2) diff += step >> 1;
            if (nib & 4) diff += step;
            pred = std::min(32767, std::max(-32768, nib & 8 ? pred - diff : pred + diff));
            idx = std::min(88, std::max(0, idx + moves[nib & 7]));
            out.push_back((float)pred / 32768.0f);
        }
    }
}

bool load_caf(const std::string &path, std::vector<float> &out, double &rate) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 8 || memcmp(d.data(), "caff", 4) != 0) return false;
    uint32_t format = 0, flags = 0, channels = 0, bits = 0;
    int64_t valid = -1, priming = 0;
    const uint8_t *audio = nullptr;
    size_t audio_size = 0;
    for (size_t p = 8; p + 12 <= d.size();) {
        const uint8_t *c = &d[p], *body = c + 12;
        int64_t declared = (int64_t)be(c + 4, 8);
        size_t left = d.size() - p - 12;
        size_t size = declared < 0 ? left : std::min((size_t)declared, left);
        if (memcmp(c, "desc", 4) == 0 && size >= 32) {
            uint64_t bits64 = be(body, 8);
            memcpy(&rate, &bits64, 8);
            format = (uint32_t)be(body + 8, 4);
            flags = (uint32_t)be(body + 12, 4);
            channels = (uint32_t)be(body + 24, 4);
            bits = (uint32_t)be(body + 28, 4);
        } else if (memcmp(c, "pakt", 4) == 0 && size >= 24) {
            valid = (int64_t)be(body + 8, 8);
            priming = (int32_t)be(body + 16, 4);
        } else if (memcmp(c, "data", 4) == 0 && size > 4) {
            audio = body + 4;
            audio_size = size - 4;
        }
        p += 12 + size;
    }
    if (!audio || channels != 1) return false;
    if (format == 0x6C70636D && bits == 16) {           /* 'lpcm' */
        bool little = flags & 2;
        out.reserve(audio_size / 2);
        for (size_t i = 0; i + 1 < audio_size; i += 2) {
            int16_t s = (int16_t)(little ? audio[i] | audio[i + 1] << 8 : audio[i] << 8 | audio[i + 1]);
            out.push_back((float)s / 32768.0f);
        }
    } else if (format == 0x696D6134) {                  /* 'ima4' */
        decode_ima4(audio, audio_size / 34, out);
        if (priming > 0 && (size_t)priming < out.size()) out.erase(out.begin(), out.begin() + (long)priming);
        if (valid > 0 && (size_t)valid < out.size()) out.resize((size_t)valid);
    } else {
        return false;
    }
    return !out.empty();
}

/* ---------------------------------------------------------------- Objective-C objects */

struct Format { void *isa; double rate; uint32_t channels; };
struct File { void *isa; void *format; Samples *data; };
struct Buffer { void *isa; void *format; Samples *data; uint32_t capacity, length; };
struct Node { void *isa; std::shared_ptr<Voice> *voice; void *format; };
struct Player { void *isa; std::shared_ptr<Music> *music; };
struct Engine { void *isa; bool running; void *mixer; };

void *new_format(double rate, uint32_t channels) {
    Format *f = (Format *)oh2_objc_alloc_instance(oh2_objc_get_class("AVAudioFormat"), sizeof(Format));
    f->rate = rate;
    f->channels = channels;
    return f;
}
void *format_init(void *self, const char *, double rate, uint32_t channels) {
    ((Format *)self)->rate = rate;
    ((Format *)self)->channels = channels;
    return self;
}
double format_rate(void *self, const char *) { return ((Format *)self)->rate; }
uint32_t format_channels(void *self, const char *) { return ((Format *)self)->channels; }
uint8_t format_equal(void *self, const char *, void *other) {
    if (!other) return 0;
    return ((Format *)self)->rate == ((Format *)other)->rate && ((Format *)self)->channels == ((Format *)other)->channels;
}

void file_dealloc(void *o) { oh2_objc_release_object(((File *)o)->format); delete ((File *)o)->data; }
void *file_init(void *self, const char *, void *url, uint64_t, uint8_t, void **error) {
    if (error) *error = nullptr;
    File *f = (File *)self;
    auto data = std::make_shared<std::vector<float>>();
    double rate = 0;
    std::string path = url_path(url);
    if (!load_caf(path, *data, rate)) {
        LOGE("cannot read sound %s", path.c_str());
        oh2_objc_release_object(self);
        return nullptr;
    }
    f->data = new Samples(data);
    f->format = new_format(rate, 1);
    oh2_objc_set_dealloc(f, &file_dealloc);
    return self;
}
void *file_format(void *self, const char *) { return ((File *)self)->format; }
int64_t file_length(void *self, const char *) { return (int64_t)(*((File *)self)->data)->size(); }
uint8_t file_read(void *self, const char *, void *buffer, void **error) {
    if (error) *error = nullptr;
    Buffer *b = (Buffer *)buffer;
    if (!self || !b) return 0;
    *b->data = *((File *)self)->data;   /* decoded samples are immutable, so share them */
    b->length = (uint32_t)(*b->data)->size();
    return 1;
}

void buffer_dealloc(void *o) { oh2_objc_release_object(((Buffer *)o)->format); delete ((Buffer *)o)->data; }
void *buffer_init(void *self, const char *, void *format, uint32_t capacity) {
    Buffer *b = (Buffer *)self;
    b->format = retain(format);
    b->data = new Samples();
    b->capacity = capacity;
    oh2_objc_set_dealloc(b, &buffer_dealloc);
    return self;
}
void *buffer_format(void *self, const char *) { return ((Buffer *)self)->format; }
uint32_t buffer_length(void *self, const char *) { return ((Buffer *)self)->length; }

Voice &voice(void *node) { return **((Node *)node)->voice; }
void node_dealloc(void *o) {
    Node *n = (Node *)o;
    {
        std::lock_guard<std::mutex> lk(g_mix_mutex);
        g_voices.erase(std::remove(g_voices.begin(), g_voices.end(), *n->voice), g_voices.end());
    }
    oh2_objc_release_object(n->format);
    delete n->voice;
}
void *node_init(void *self, const char *) {
    Node *n = (Node *)self;
    n->voice = new std::shared_ptr<Voice>(std::make_shared<Voice>());
    n->format = new_format(22050, 1);
    oh2_objc_set_dealloc(n, &node_dealloc);
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    g_voices.push_back(*n->voice);
    return self;
}
enum { SCHEDULE_LOOPS = 1, SCHEDULE_INTERRUPTS = 2 };
void node_schedule(void *self, const char *, void *buffer, void *, uint64_t options, void *) {
    Buffer *b = (Buffer *)buffer;
    if (!self || !b || !*b->data || (*b->data)->empty()) return;
    Samples incoming = *b->data, old_data, old_next;   /* freed after unlocking */
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    Voice &v = voice(self);
    bool busy = v.data && (v.loop || v.pos < (double)v.data->size());
    if (busy && !(options & SCHEDULE_INTERRUPTS)) {
        old_next.swap(v.next);
        v.next = incoming;
        v.next_loop = options & SCHEDULE_LOOPS;
        return;
    }
    old_data.swap(v.data);
    old_next.swap(v.next);
    v.data = incoming;
    v.loop = options & SCHEDULE_LOOPS;
    v.pos = 0;
    v.source_rate = ((Format *)b->format)->rate;
}
void node_play(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); voice(self).playing = true; }
void node_pause(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); voice(self).playing = false; }
void node_stop(void *self, const char *) {
    Samples a, b;
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    Voice &v = voice(self);
    a.swap(v.data);
    b.swap(v.next);
    v.playing = false;
    v.pos = v.played = 0;
}
uint8_t node_playing(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); return voice(self).playing; }
void node_set_volume(void *self, const char *, float x) { std::lock_guard<std::mutex> lk(g_mix_mutex); voice(self).volume = x; }
float node_volume(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); return voice(self).volume; }
void node_set_rate(void *self, const char *, float x) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    voice(self).rate = std::min(2.0f, std::max(0.5f, x));   /* AVAudio3DMixing's documented range */
}
float node_rate(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); return voice(self).rate; }
void *node_format(void *self, const char *, uint64_t) { return ((Node *)self)->format; }
/* The node stands in for its own AVAudioTime. */
void *node_time(void *self, const char *) { return self; }
void *node_time_for(void *self, const char *, void *) { return self; }
int64_t node_sample_time(void *self, const char *) { std::lock_guard<std::mutex> lk(g_mix_mutex); return (int64_t)voice(self).played; }
double node_sample_rate(void *self, const char *) { return ((Format *)((Node *)self)->format)->rate; }

void *engine_mixer(void *self, const char *) {
    Engine *e = (Engine *)self;
    if (!e->mixer) {
        e->mixer = oh2_objc_alloc_instance(oh2_objc_get_class("AVAudioEnvironmentNode"), 64);
        oh2_objc_mark_immortal(e->mixer);
    }
    return e->mixer;
}
uint8_t engine_start(void *self, const char *, void **error) {
    if (error) *error = nullptr;
    ((Engine *)self)->running = true;
    return 1;
}
void engine_stop(void *self, const char *) { ((Engine *)self)->running = false; }
uint8_t engine_running(void *self, const char *) { return ((Engine *)self)->running; }
void noop(void *, const char *, void *, void *, void *) {}
uint64_t one(void *, const char *) { return 1; }

Music &music(void *p) { return **((Player *)p)->music; }
void player_dealloc(void *o) {
    std::shared_ptr<Music> *m = ((Player *)o)->music;
    {
        std::lock_guard<std::mutex> lk(g_mix_mutex);
        g_music.erase(std::remove(g_music.begin(), g_music.end(), *m), g_music.end());
    }
    delete m;
}
void *player_init(void *self, const char *, void *url, void **error) {
    if (error) *error = nullptr;
    auto m = std::make_shared<Music>(url_path(url));
    if (!m->ok()) { oh2_objc_release_object(self); return nullptr; }
    ((Player *)self)->music = new std::shared_ptr<Music>(m);
    oh2_objc_set_dealloc(self, &player_dealloc);
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    g_music.push_back(m);
    return self;
}
uint8_t player_play(void *s, const char *) { music(s).play(); return 1; }
uint8_t player_prepare(void *, const char *) { return 1; }
void player_pause(void *s, const char *) { music(s).pause(); }
uint8_t player_playing(void *s, const char *) { return music(s).playing(); }
void player_set_loops(void *s, const char *, int64_t n) { music(s).set_loops(n); }
void player_set_volume(void *s, const char *, float v) { music(s).set_volume(v); }
float player_volume(void *s, const char *) { return music(s).volume(); }
void player_set_time(void *s, const char *, double t) { music(s).seek(t); }
double player_time(void *s, const char *) { return music(s).time(); }
double player_duration(void *s, const char *) { return music(s).duration(); }

void *session_shared(void *cls, const char *) {
    static void *s = nullptr;
    if (!s) { s = oh2_objc_alloc_instance(cls, 64); oh2_objc_mark_immortal(s); }
    return s;
}
uint8_t session_set_active(void *, const char *, uint8_t, void **error) { if (error) *error = nullptr; return 1; }
uint8_t session_set_category(void *, const char *, void *, void **error) { if (error) *error = nullptr; return 1; }
uint8_t session_other_audio(void *, const char *) { return (uint8_t)tw_java_other_audio_playing(); }

} // namespace

extern "C" void tw_audio_set_active(int active) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_active = active;
    if (!active) close_stream();
    else if (!g_stream) open_stream();
}

extern "C" void tw_audio_init_bridges(void) {
    auto cls = [](const char *c, const char *s, auto f) { oh2_objc_register_class_method(c, s, (void *)f); };
    auto ins = [](const char *c, const char *s, auto f) { oh2_objc_register_instance_method(c, s, (void *)f); };

    ins("AVAudioFormat", "initStandardFormatWithSampleRate:channels:", format_init);
    ins("AVAudioFormat", "sampleRate", format_rate);
    ins("AVAudioFormat", "channelCount", format_channels);
    ins("AVAudioFormat", "isEqual:", format_equal);
    ins("AVAudioFile", "initForReading:commonFormat:interleaved:error:", file_init);
    ins("AVAudioFile", "processingFormat", file_format);
    ins("AVAudioFile", "length", file_length);
    ins("AVAudioFile", "readIntoBuffer:error:", file_read);
    ins("AVAudioPCMBuffer", "initWithPCMFormat:frameCapacity:", buffer_init);
    ins("AVAudioPCMBuffer", "format", buffer_format);
    ins("AVAudioPCMBuffer", "frameLength", buffer_length);

    ins("AVAudioPlayerNode", "init", node_init);
    ins("AVAudioPlayerNode", "scheduleBuffer:atTime:options:completionHandler:", node_schedule);
    ins("AVAudioPlayerNode", "play", node_play);
    ins("AVAudioPlayerNode", "pause", node_pause);
    ins("AVAudioPlayerNode", "stop", node_stop);
    ins("AVAudioPlayerNode", "isPlaying", node_playing);
    ins("AVAudioPlayerNode", "setVolume:", node_set_volume);
    ins("AVAudioPlayerNode", "volume", node_volume);
    ins("AVAudioPlayerNode", "setRate:", node_set_rate);
    ins("AVAudioPlayerNode", "rate", node_rate);
    ins("AVAudioPlayerNode", "outputFormatForBus:", node_format);
    ins("AVAudioPlayerNode", "numberOfOutputs", one);
    ins("AVAudioPlayerNode", "lastRenderTime", node_time);
    ins("AVAudioPlayerNode", "playerTimeForNodeTime:", node_time_for);
    ins("AVAudioPlayerNode", "sampleTime", node_sample_time);
    ins("AVAudioPlayerNode", "sampleRate", node_sample_rate);
    ins("AVAudioPlayerNode", "setRenderingAlgorithm:", noop);
    ins("AVAudioPlayerNode", "setSourceMode:", noop);

    ins("AVAudioEngine", "mainMixerNode", engine_mixer);
    ins("AVAudioEngine", "attachNode:", noop);
    ins("AVAudioEngine", "connect:to:format:", noop);
    ins("AVAudioEngine", "disconnectNodeOutput:", noop);
    ins("AVAudioEngine", "prepare", noop);
    ins("AVAudioEngine", "startAndReturnError:", engine_start);
    ins("AVAudioEngine", "pause", engine_stop);
    ins("AVAudioEngine", "stop", engine_stop);
    ins("AVAudioEngine", "isRunning", engine_running);

    ins("AVAudioPlayer", "initWithContentsOfURL:error:", player_init);
    ins("AVAudioPlayer", "prepareToPlay", player_prepare);
    ins("AVAudioPlayer", "play", player_play);
    ins("AVAudioPlayer", "pause", player_pause);
    ins("AVAudioPlayer", "stop", player_pause);
    ins("AVAudioPlayer", "isPlaying", player_playing);
    ins("AVAudioPlayer", "setNumberOfLoops:", player_set_loops);
    ins("AVAudioPlayer", "setVolume:", player_set_volume);
    ins("AVAudioPlayer", "volume", player_volume);
    ins("AVAudioPlayer", "setCurrentTime:", player_set_time);
    ins("AVAudioPlayer", "currentTime", player_time);
    ins("AVAudioPlayer", "duration", player_duration);

    cls("AVAudioSession", "sharedInstance", session_shared);
    ins("AVAudioSession", "setActive:error:", session_set_active);
    ins("AVAudioSession", "setCategory:error:", session_set_category);
    ins("AVAudioSession", "isOtherAudioPlaying", session_other_audio);
}
