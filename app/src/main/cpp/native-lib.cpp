#include <jni.h>
#include <oboe/Oboe.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

class KickEngine : public oboe::AudioStreamDataCallback {
public:
    bool loadWav(const uint8_t *data, size_t size) {
        if (size < 44) {
            return false;
        }

        if (std::memcmp(data, "RIFF", 4) != 0 ||
            std::memcmp(data + 8, "WAVE", 4) != 0) {
            return false;
        }

        uint16_t audioFormat = 0;
        uint16_t channelCount = 0;
        uint16_t bitsPerSample = 0;
        uint32_t wavSampleRate = 0;

        const uint8_t *pcmData = nullptr;
        uint32_t pcmByteCount = 0;

        size_t position = 12;

        while (position + 8 <= size) {
            const uint8_t *chunk = data + position;

            uint32_t chunkSize =
                    static_cast<uint32_t>(chunk[4]) |
                    (static_cast<uint32_t>(chunk[5]) << 8) |
                    (static_cast<uint32_t>(chunk[6]) << 16) |
                    (static_cast<uint32_t>(chunk[7]) << 24);

            position += 8;

            if (position + chunkSize > size) {
                return false;
            }

            if (std::memcmp(chunk, "fmt ", 4) == 0 &&
                chunkSize >= 16) {

                const uint8_t *fmt = data + position;

                audioFormat =
                        static_cast<uint16_t>(fmt[0]) |
                        (static_cast<uint16_t>(fmt[1]) << 8);

                channelCount =
                        static_cast<uint16_t>(fmt[2]) |
                        (static_cast<uint16_t>(fmt[3]) << 8);

                wavSampleRate =
                        static_cast<uint32_t>(fmt[4]) |
                        (static_cast<uint32_t>(fmt[5]) << 8) |
                        (static_cast<uint32_t>(fmt[6]) << 16) |
                        (static_cast<uint32_t>(fmt[7]) << 24);

                bitsPerSample =
                        static_cast<uint16_t>(fmt[14]) |
                        (static_cast<uint16_t>(fmt[15]) << 8);
            }

            if (std::memcmp(chunk, "data", 4) == 0) {
                pcmData = data + position;
                pcmByteCount = chunkSize;
            }

            position += chunkSize;

            // RIFFチャンクは偶数バイト境界
            if ((chunkSize & 1u) != 0) {
                position++;
            }
        }

        // 今回はPCM 16bitのみ対応
        if (audioFormat != 1 ||
            bitsPerSample != 16 ||
            (channelCount != 1 && channelCount != 2) ||
            wavSampleRate == 0 ||
            pcmData == nullptr ||
            pcmByteCount < 2) {
            return false;
        }

        const size_t sampleCount = pcmByteCount / 2;

        samples.clear();
        samples.resize(sampleCount);

        for (size_t i = 0; i < sampleCount; i++) {
            const size_t byteIndex = i * 2;

            int16_t sample =
                    static_cast<int16_t>(
                            static_cast<uint16_t>(pcmData[byteIndex]) |
                            (static_cast<uint16_t>(
                                    pcmData[byteIndex + 1]
                            ) << 8)
                    );

            samples[i] =
                    static_cast<float>(sample) / 32768.0f;
        }

        sourceChannels = channelCount;
        sourceSampleRate = wavSampleRate;
        sourceFrameCount = sampleCount / channelCount;

        playbackPosition.store(0.0);
        playing.store(false);
        loaded.store(true);

        return openStream();
    }

    bool openStream() {
        if (stream) {
            stream->stop();
            stream->close();
            stream.reset();
        }

        oboe::AudioStreamBuilder builder;

        builder.setDirection(oboe::Direction::Output);
        builder.setPerformanceMode(
                oboe::PerformanceMode::LowLatency
        );
        builder.setSharingMode(oboe::SharingMode::Exclusive);
        builder.setFormat(oboe::AudioFormat::Float);
        builder.setChannelCount(oboe::ChannelCount::Stereo);
        builder.setUsage(oboe::Usage::Game);
        builder.setContentType(oboe::ContentType::Music);
        builder.setDataCallback(this);

        oboe::Result result = builder.openStream(stream);

        // Exclusive非対応端末ではSharedで再試行
        if (result != oboe::Result::OK) {
            builder.setSharingMode(oboe::SharingMode::Shared);
            result = builder.openStream(stream);
        }

        if (result != oboe::Result::OK || !stream) {
            stream.reset();
            return false;
        }

        outputSampleRate = stream->getSampleRate();

        return stream->requestStart() == oboe::Result::OK;
    }

    void play() {
        if (!loaded.load()) {
            return;
        }

        // 前の音を中断し、必ず先頭から再開
        playing.store(false);
        playbackPosition.store(0.0);
        playing.store(true);
    }

    void setPitch(float semitones) {
        pitchSemitones.store(
                std::clamp(semitones, -60.0f, 60.0f)
        );
    }

    oboe::DataCallbackResult onAudioReady(
            oboe::AudioStream *,
            void *audioData,
            int32_t frameCount
    ) override {
        auto *output = static_cast<float *>(audioData);

        std::fill(
                output,
                output + frameCount * 2,
                0.0f
        );

        if (!playing.load() ||
            !loaded.load() ||
            samples.empty() ||
            outputSampleRate <= 0) {
            return oboe::DataCallbackResult::Continue;
        }

        double position = playbackPosition.load();

        const double pitchRate = std::pow(
                2.0,
                static_cast<double>(pitchSemitones.load()) / 12.0
        );

        // 入力と出力のサンプルレート差も補正
        const double increment =
                pitchRate *
                static_cast<double>(sourceSampleRate) /
                static_cast<double>(outputSampleRate);

        for (int32_t outputFrame = 0;
             outputFrame < frameCount;
             outputFrame++) {

            if (position >=
                static_cast<double>(sourceFrameCount - 1)) {
                playing.store(false);
                break;
            }

            const size_t frameA =
                    static_cast<size_t>(position);

            const size_t frameB =
                    std::min(
                            frameA + 1,
                            sourceFrameCount - 1
                    );

            const float fraction =
                    static_cast<float>(
                            position - static_cast<double>(frameA)
                    );

            float leftA;
            float rightA;
            float leftB;
            float rightB;

            if (sourceChannels == 1) {
                leftA = samples[frameA];
                rightA = leftA;

                leftB = samples[frameB];
                rightB = leftB;
            } else {
                leftA = samples[frameA * 2];
                rightA = samples[frameA * 2 + 1];

                leftB = samples[frameB * 2];
                rightB = samples[frameB * 2 + 1];
            }

            // 線形補間
            output[outputFrame * 2] =
                    leftA + (leftB - leftA) * fraction;

            output[outputFrame * 2 + 1] =
                    rightA + (rightB - rightA) * fraction;

            position += increment;
        }

        playbackPosition.store(position);

        return oboe::DataCallbackResult::Continue;
    }

private:
    std::shared_ptr<oboe::AudioStream> stream;

    std::vector<float> samples;

    int32_t sourceChannels = 0;
    int32_t sourceSampleRate = 0;
    int32_t outputSampleRate = 0;

    size_t sourceFrameCount = 0;

    std::atomic<bool> loaded{false};
    std::atomic<bool> playing{false};

    std::atomic<float> pitchSemitones{0.0f};
    std::atomic<double> playbackPosition{0.0};
};

static KickEngine engine;

extern "C"
JNIEXPORT jboolean JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeLoadWav(
        JNIEnv *env,
        jobject,
        jbyteArray wavBytes
) {
    if (wavBytes == nullptr) {
        return JNI_FALSE;
    }

    const jsize length = env->GetArrayLength(wavBytes);

    if (length <= 0) {
        return JNI_FALSE;
    }

    jbyte *bytes = env->GetByteArrayElements(
            wavBytes,
            nullptr
    );

    if (bytes == nullptr) {
        return JNI_FALSE;
    }

    const bool success = engine.loadWav(
            reinterpret_cast<uint8_t *>(bytes),
            static_cast<size_t>(length)
    );

    env->ReleaseByteArrayElements(
            wavBytes,
            bytes,
            JNI_ABORT
    );

    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C"
JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativePlay(
        JNIEnv *,
        jobject
) {
    engine.play();
}

extern "C"
JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeSetPitch(
        JNIEnv *,
        jobject,
        jfloat semitones
) {
    engine.setPitch(semitones);
}