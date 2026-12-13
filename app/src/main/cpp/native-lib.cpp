#include <jni.h>
#include <oboe/Oboe.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <climits>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

struct AudioBuffer {
    std::vector<float> samples;
    int32_t channelCount = 0;
    int32_t sampleRate = 0;
    size_t frameCount = 0;
};

class KickEngine final : public oboe::AudioStreamDataCallback,
                         public oboe::AudioStreamErrorCallback {
public:
    bool loadWav(const uint8_t *data, size_t size) {
        if (!data || size < 44) return false;
        // Decode off the audio callback thread.
        auto next = decodeWav(data, size);
        if (!next) return false;
        std::lock_guard<std::mutex> lock(controlMutex);
        if (!ensureStreamOpen()) return false;
        retriggerRequested.store(false, std::memory_order_release);
        std::atomic_store_explicit(
                &audioBuffer,
                std::shared_ptr<const AudioBuffer>(std::move(next)),
                std::memory_order_release);
        return true;
    }

    void play() {
        const auto buffer = std::atomic_load_explicit(
                &audioBuffer, std::memory_order_acquire);
        if (buffer && buffer->frameCount >= 2) {
            retriggerRequested.store(true, std::memory_order_release);
        }
    }

    void setPitch(float semitones) {
        if (!std::isfinite(semitones)) return;
        pitchSemitones.store(std::clamp(semitones, -60.0f, 60.0f),
                             std::memory_order_release);
    }

    // Oboe calls this on a separate thread after closing a disconnected stream.
    // Never close or reopen a stream from onAudioReady().
    void onErrorAfterClose(oboe::AudioStream *closedStream,
                           oboe::Result error) override {
        __android_log_print(ANDROID_LOG_WARN, "GabbaKickParty",
                            "Audio stream closed: %s",
                            oboe::convertToText(error));

        std::lock_guard<std::mutex> lock(controlMutex);
        if (!stream || stream.get() != closedStream) return;

        // Keep the old wrapper alive until this callback has returned.
        // Oboe has already closed its underlying native stream.
        auto oldStream = std::move(stream);
        outputSampleRate.store(0, std::memory_order_release);
        resetPlaybackRequested.store(true, std::memory_order_release);
        retriggerRequested.store(false, std::memory_order_release);

        if (ensureStreamOpen()) {
            __android_log_print(ANDROID_LOG_INFO, "GabbaKickParty",
                                "Audio stream recovered");
        } else {
            __android_log_print(ANDROID_LOG_ERROR, "GabbaKickParty",
                                "Audio stream recovery failed");
        }
    }

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream *audioStream,
                                          void *audioData,
                                          int32_t numFrames) override {
        auto *output = static_cast<float *>(audioData);
        std::fill(output, output + static_cast<size_t>(numFrames) * 2, 0.0f);

        const auto buffer = std::atomic_load_explicit(
                &audioBuffer, std::memory_order_acquire);
        // A new stream starts with a fresh voice, not the old playback tail.
        if (resetPlaybackRequested.exchange(false, std::memory_order_acq_rel)) {
            position = 0.0;
            oldPosition = 0.0;
            playing = false;
            fadeOutFramesRemaining = 0;
        }
        if (buffer.get() != currentBuffer) {
            currentBuffer = buffer.get();
            position = 0.0;
            oldPosition = 0.0;
            playing = false;
            fadeOutFramesRemaining = 0;
            retriggerRequested.store(false, std::memory_order_release);
        }
        if (!buffer || buffer->samples.empty() || buffer->frameCount < 2 ||
            buffer->sampleRate <= 0) {
            playing = false;
            return oboe::DataCallbackResult::Continue;
        }

        if (retriggerRequested.exchange(false, std::memory_order_acq_rel)) {
            if (playing) {
                oldPosition = position;
                fadeOutFramesRemaining = DECLICK_FRAME_COUNT;
            } else {
                fadeOutFramesRemaining = 0;
            }
            position = 0.0;
            playing = true;
        }
        if (!playing) return oboe::DataCallbackResult::Continue;

        const int32_t outputRate = audioStream ? audioStream->getSampleRate()
                                               : outputSampleRate.load(std::memory_order_acquire);
        if (outputRate <= 0) return oboe::DataCallbackResult::Continue;
        const auto pitch = static_cast<double>(
                pitchSemitones.load(std::memory_order_acquire));
        const double increment = std::pow(2.0, pitch / 12.0) *
                                 static_cast<double>(buffer->sampleRate) /
                                 static_cast<double>(outputRate);

        for (int32_t i = 0; i < numFrames; ++i) {
            float left = 0.0f;
            float right = 0.0f;
            if (position < static_cast<double>(buffer->frameCount - 1)) {
                readSample(*buffer, position, left, right);
                position += increment;
            } else {
                playing = false;
            }

            if (fadeOutFramesRemaining > 0) {
                if (oldPosition < static_cast<double>(buffer->frameCount - 1)) {
                    float oldLeft = 0.0f;
                    float oldRight = 0.0f;
                    readSample(*buffer, oldPosition, oldLeft, oldRight);
                    const float gain = static_cast<float>(fadeOutFramesRemaining) /
                                       static_cast<float>(DECLICK_FRAME_COUNT);
                    left += oldLeft * gain;
                    right += oldRight * gain;
                    oldPosition += increment;
                }
                --fadeOutFramesRemaining;
            }
            output[static_cast<size_t>(i) * 2] = left;
            output[static_cast<size_t>(i) * 2 + 1] = right;
            if (!playing && fadeOutFramesRemaining == 0) {
                position = 0.0;
                oldPosition = 0.0;
                break;
            }
        }
        return oboe::DataCallbackResult::Continue;
    }

private:
    static constexpr int32_t DECLICK_FRAME_COUNT = 64;
    static constexpr uint16_t PCM = 1;
    static constexpr uint16_t IEEE_FLOAT = 3;
    static constexpr uint16_t EXTENSIBLE = 0xFFFE;

    static uint16_t read16(const uint8_t *p) {
        return static_cast<uint16_t>(p[0]) |
               (static_cast<uint16_t>(p[1]) << 8);
    }
    static uint32_t read32(const uint8_t *p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
    static uint64_t read64(const uint8_t *p) {
        return static_cast<uint64_t>(read32(p)) |
               (static_cast<uint64_t>(read32(p + 4)) << 32);
    }

    // Only the standard PCM and IEEE float subformat GUIDs are supported.
    static bool isSupportedSubformat(const uint8_t *guid, uint16_t &format) {
        static constexpr uint8_t tail[12] = {
                0x00, 0x00, 0x10, 0x00, 0x80, 0x00,
                0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
        };
        if (std::memcmp(guid + 4, tail, sizeof(tail)) != 0) return false;
        const uint32_t code = read32(guid);
        if (code != PCM && code != IEEE_FLOAT) return false;
        format = static_cast<uint16_t>(code);
        return true;
    }

    static std::shared_ptr<AudioBuffer> decodeWav(const uint8_t *data,
                                                  size_t size) {
        if (!data || size < 44 || std::memcmp(data, "RIFF", 4) != 0 ||
            std::memcmp(data + 8, "WAVE", 4) != 0) return nullptr;

        // Do not read beyond the RIFF container even if trailing bytes exist.
        const uint32_t riffSize = read32(data + 4);
        if (riffSize < 4 || static_cast<uint64_t>(riffSize) + 8 > size)
            return nullptr;
        const size_t limit = static_cast<size_t>(riffSize) + 8;

        uint16_t format = 0;
        uint16_t channels = 0;
        uint16_t bits = 0;
        uint16_t validBits = 0;
        uint16_t blockAlign = 0;
        uint32_t sampleRate = 0;
        const uint8_t *pcmData = nullptr;
        size_t pcmSize = 0;
        bool hasFmt = false;
        bool hasData = false;

        size_t offset = 12;
        while (offset <= limit && limit - offset >= 8) {
            const uint8_t *header = data + offset;
            const uint32_t chunkSize = read32(header + 4);
            offset += 8;
            if (chunkSize > limit - offset) return nullptr;
            const uint8_t *chunk = data + offset;

            if (std::memcmp(header, "fmt ", 4) == 0 && !hasFmt) {
                if (chunkSize < 16) return nullptr;
                format = read16(chunk);
                channels = read16(chunk + 2);
                sampleRate = read32(chunk + 4);
                blockAlign = read16(chunk + 12);
                bits = read16(chunk + 14);
                validBits = bits;
                if (format == EXTENSIBLE) {
                    if (chunkSize < 40 || read16(chunk + 16) < 22)
                        return nullptr;
                    validBits = read16(chunk + 18);
                    if (!isSupportedSubformat(chunk + 24, format))
                        return nullptr;
                }
                hasFmt = true;
            } else if (std::memcmp(header, "data", 4) == 0 && !hasData) {
                pcmData = chunk;
                pcmSize = chunkSize;
                hasData = true;
            }
            offset += chunkSize;
            if (chunkSize & 1u) {
                if (offset == limit) return nullptr;
                ++offset;
            }
        }

        if (!hasFmt || !hasData || (channels != 1 && channels != 2) ||
            sampleRate == 0 || sampleRate > INT32_MAX) return nullptr;
        if (format == PCM) {
            if (bits != 8 && bits != 16 && bits != 24 && bits != 32)
                return nullptr;
        } else if (format == IEEE_FLOAT) {
            if (bits != 32 && bits != 64) return nullptr;
        } else {
            return nullptr;
        }
        if (validBits == 0 || validBits > bits) return nullptr;
        // Float WAV has no integer valid-bit padding.
        if (format == IEEE_FLOAT && validBits != bits) return nullptr;
        const size_t bytesPerSample = bits / 8;
        const size_t expectedAlign = static_cast<size_t>(channels) * bytesPerSample;
        if (blockAlign != expectedAlign || pcmSize % blockAlign != 0)
            return nullptr;
        const size_t frames = pcmSize / blockAlign;
        if (frames < 2 || frames > std::vector<float>().max_size() / channels)
            return nullptr;

        auto buffer = std::make_shared<AudioBuffer>();
        buffer->samples.resize(frames * channels);
        buffer->channelCount = channels;
        buffer->sampleRate = static_cast<int32_t>(sampleRate);
        buffer->frameCount = frames;

        for (size_t i = 0; i < buffer->samples.size(); ++i) {
            const uint8_t *p = pcmData + i * bytesPerSample;
            float value = 0.0f;
            if (format == IEEE_FLOAT) {
                if (bits == 32) {
                    const uint32_t raw = read32(p);
                    std::memcpy(&value, &raw, sizeof(value));
                } else {
                    const uint64_t raw = read64(p);
                    double decoded;
                    std::memcpy(&decoded, &raw, sizeof(decoded));
                    if (std::isfinite(decoded)) {
                        // Avoid float overflow on unusually large double samples.
                        decoded = std::clamp(decoded, -1.0, 1.0);
                        value = static_cast<float>(decoded);
                    }
                }
                if (!std::isfinite(value)) value = 0.0f;
                value = std::clamp(value, -1.0f, 1.0f);
            } else if (bits == 8) {
                // 8-bit PCM is unsigned, unlike 16/24/32-bit PCM.
                const uint32_t raw = p[0] >> (bits - validBits);
                const int64_t centered = static_cast<int64_t>(raw) -
                                         (int64_t{1} << (validBits - 1));
                value = static_cast<float>(static_cast<double>(centered) /
                                           static_cast<double>(int64_t{1} << (validBits - 1)));
            } else {
                uint32_t raw = 0;
                for (size_t byte = 0; byte < bytesPerSample; ++byte) {
                    raw |= static_cast<uint32_t>(p[byte]) << (byte * 8);
                }
                // Sign extend from the container width to 64 bits, then
                // discard least-significant padding bits for extensible PCM.
                const uint64_t signBit = uint64_t{1} << (bits - 1);
                const int64_t signedValue = static_cast<int64_t>(
                                                    (static_cast<uint64_t>(raw) ^ signBit)) -
                                            static_cast<int64_t>(signBit);
                const unsigned padding = bits - validBits;
                const int64_t divisor = int64_t{1} << (validBits - 1);
                const int64_t sample = signedValue / (int64_t{1} << padding);
                value = static_cast<float>(static_cast<double>(sample) /
                                           static_cast<double>(divisor));
            }
            buffer->samples[i] = value;
        }
        return buffer;
    }

    static void readSample(const AudioBuffer &buffer, double at,
                           float &left, float &right) {
        if (at < 0.0 || at >= static_cast<double>(buffer.frameCount - 1)) {
            left = right = 0.0f;
            return;
        }
        const auto a = static_cast<size_t>(at);
        const size_t b = std::min(a + 1, buffer.frameCount - 1);
        const auto fraction = static_cast<float>(at - static_cast<double>(a));
        if (buffer.channelCount == 1) {
            left = buffer.samples[a] + (buffer.samples[b] - buffer.samples[a]) * fraction;
            right = left;
        } else {
            left = buffer.samples[a * 2] +
                   (buffer.samples[b * 2] - buffer.samples[a * 2]) * fraction;
            right = buffer.samples[a * 2 + 1] +
                    (buffer.samples[b * 2 + 1] - buffer.samples[a * 2 + 1]) * fraction;
        }
    }

    bool ensureStreamOpen() {
        if (stream) {
            const auto state = stream->getState();
            if (state != oboe::StreamState::Closed &&
                state != oboe::StreamState::Disconnected) return true;
            stream->close();
            stream.reset();
        }
        oboe::AudioStreamBuilder builder;
        builder.setDirection(oboe::Direction::Output);
        builder.setPerformanceMode(oboe::PerformanceMode::LowLatency);
        builder.setSharingMode(oboe::SharingMode::Exclusive);
        builder.setFormat(oboe::AudioFormat::Float);
        builder.setChannelCount(oboe::ChannelCount::Stereo);
        builder.setUsage(oboe::Usage::Game);
        builder.setContentType(oboe::ContentType::Music);
        builder.setDataCallback(this);
        builder.setErrorCallback(this);

        oboe::Result result = builder.openStream(stream);
        if (result != oboe::Result::OK || !stream) {
            stream.reset();
            builder.setSharingMode(oboe::SharingMode::Shared);
            result = builder.openStream(stream);
        }
        if (result != oboe::Result::OK || !stream) {
            stream.reset();
            return false;
        }
        outputSampleRate.store(stream->getSampleRate(), std::memory_order_release);
        __android_log_print(ANDROID_LOG_INFO, "GabbaKickParty",
                            "Audio API: %d, Sample Rate: %d, Buffer Size: %d, "
                            "Frames Per Burst: %d, Sharing Mode: %d, Performance Mode: %d",
                            static_cast<int>(stream->getAudioApi()), stream->getSampleRate(),
                            stream->getBufferSizeInFrames(), stream->getFramesPerBurst(),
                            static_cast<int>(stream->getSharingMode()),
                            static_cast<int>(stream->getPerformanceMode()));
        if (stream->requestStart() != oboe::Result::OK) {
            stream->close();
            stream.reset();
            return false;
        }
        return true;
    }

    std::mutex controlMutex;
    std::shared_ptr<oboe::AudioStream> stream;
    std::shared_ptr<const AudioBuffer> audioBuffer;
    std::atomic<bool> retriggerRequested{false};
    std::atomic<bool> resetPlaybackRequested{false};
    std::atomic<float> pitchSemitones{0.0f};
    std::atomic<int32_t> outputSampleRate{0};
    // Audio callback thread only:
    const AudioBuffer *currentBuffer = nullptr;
    double position = 0.0;
    double oldPosition = 0.0;
    bool playing = false;
    int32_t fadeOutFramesRemaining = 0;
};

static KickEngine engine;

extern "C" JNIEXPORT jboolean JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeLoadWav(
        JNIEnv *env, jobject, jbyteArray wavBytes) {
    if (!wavBytes) return JNI_FALSE;
    const jsize length = env->GetArrayLength(wavBytes);
    if (length <= 0) return JNI_FALSE;
    jbyte *bytes = env->GetByteArrayElements(wavBytes, nullptr);
    if (!bytes) return JNI_FALSE;
    const bool success = engine.loadWav(
            reinterpret_cast<const uint8_t *>(bytes), static_cast<size_t>(length));
    env->ReleaseByteArrayElements(wavBytes, bytes, JNI_ABORT);
    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativePlay(JNIEnv *, jobject) {
    engine.play();
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeSetPitch(
        JNIEnv *, jobject, jfloat semitones) {
    engine.setPitch(semitones);
}
