#include <jni.h>
#include <oboe/Oboe.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

/*
 * 一度読み込んだ音源を表す不変データ。
 *
 * 作成後は内容を書き換えないため、
 * Oboeの音声スレッドから安全に参照できる。
 */
struct AudioBuffer {
    std::vector<float> samples;

    int32_t channelCount = 0;
    int32_t sampleRate = 0;

    size_t frameCount = 0;
};

class KickEngine final
        : public oboe::AudioStreamDataCallback {

public:
    /*
     * WAVを別のAudioBufferへ展開してから、
     * 完成したバッファを一括で交換する。
     */
    bool loadWav(
            const uint8_t *data,
            size_t size
    ) {
        if (data == nullptr || size < 44) {
            return false;
        }

        /*
         * UIスレッドからloadWav()とplay()が
         * 同時に呼ばれた場合に備える。
         *
         * 音声コールバックではこのmutexを使わない。
         */
        std::lock_guard<std::mutex> lock(
                controlMutex
        );

        auto newBuffer =
                decodeWav(data, size);

        if (!newBuffer) {
            return false;
        }

        /*
         * 音声ストリームは初回だけ開く。
         *
         * 音源を変更するたびにストリームを
         * 閉じ直さないことで、切替時の不安定さを防ぐ。
         */
        if (!ensureStreamOpen()) {
            return false;
        }

        /*
         * 再生を止めてから新しいバッファへ交換。
         *
         * audioBufferはshared_ptrなので、
         * コールバックが古いバッファを参照中でも、
         * そのコールバックが終わるまで古いデータは残る。
         */
        playing.store(
                false,
                std::memory_order_release
        );

        playbackPosition.store(
                0.0,
                std::memory_order_release
        );

        std::atomic_store_explicit(
                &audioBuffer,
                std::shared_ptr<const AudioBuffer>(
                        std::move(newBuffer)
                ),
                std::memory_order_release
        );

        return true;
    }

    /*
     * 現在の音源を先頭から鳴らす。
     *
     * 前の音は重ねず、中断して再スタートする。
     */
    void play() {
        std::lock_guard<std::mutex> lock(
                controlMutex
        );

        const auto buffer =
                std::atomic_load_explicit(
                        &audioBuffer,
                        std::memory_order_acquire
                );

        if (!buffer || buffer->frameCount < 2) {
            return;
        }

        /*
         * 一度falseにすることで、
         * 再生中でも明示的に再トリガーする。
         */
        playing.store(
                false,
                std::memory_order_release
        );

        playbackPosition.store(
                0.0,
                std::memory_order_release
        );

        playing.store(
                true,
                std::memory_order_release
        );
    }

    /*
     * 半音単位のピッチを設定する。
     *
     * UIは現在±36だが、
     * ネイティブ側では異常値対策として±60に制限する。
     */
    void setPitch(float semitones) {
        const float safeValue =
                std::max(
                        -60.0f,
                        std::min(
                                semitones,
                                60.0f
                        )
                );

        pitchSemitones.store(
                safeValue,
                std::memory_order_release
        );
    }

    /*
     * Oboeから呼ばれるリアルタイム音声コールバック。
     *
     * ここでは次の操作を避ける。
     *
     * - mutexの取得
     * - ファイル読み込み
     * - vectorの書き換え
     * - ストリームの開閉
     */
    oboe::DataCallbackResult onAudioReady(
            oboe::AudioStream *audioStream,
            void *audioData,
            int32_t numFrames
    ) override {
        auto *output =
                static_cast<float *>(audioData);

        constexpr int32_t outputChannels = 2;

        /*
         * 最初に出力全体を無音で初期化する。
         */
        std::fill(
                output,
                output +
                numFrames * outputChannels,
                0.0f
        );

        if (!playing.load(
                std::memory_order_acquire
        )) {
            return oboe::DataCallbackResult::Continue;
        }

        /*
         * このコールバック中に使う音源を確保する。
         *
         * 別スレッドから音源が変更されても、
         * このshared_ptrが古い音源を安全に保持する。
         */
        const auto buffer =
                std::atomic_load_explicit(
                        &audioBuffer,
                        std::memory_order_acquire
                );

        if (
                !buffer ||
                buffer->samples.empty() ||
                buffer->frameCount < 2 ||
                buffer->sampleRate <= 0
                ) {
            playing.store(
                    false,
                    std::memory_order_release
            );

            return oboe::DataCallbackResult::Continue;
        }

        const int32_t actualOutputSampleRate =
                audioStream != nullptr
                ? audioStream->getSampleRate()
                : outputSampleRate.load(
                        std::memory_order_acquire
                );

        if (actualOutputSampleRate <= 0) {
            return oboe::DataCallbackResult::Continue;
        }

        double position =
                playbackPosition.load(
                        std::memory_order_acquire
                );

        const double currentPitch =
                static_cast<double>(
                        pitchSemitones.load(
                                std::memory_order_acquire
                        )
                );

        /*
         * 半音数を再生倍率へ変換する。
         *
         * -36半音 = 0.125倍
         *   0半音 = 1倍
         * +36半音 = 8倍
         */
        const double pitchRate =
                std::pow(
                        2.0,
                        currentPitch / 12.0
                );

        /*
         * WAVと出力デバイスのサンプルレート差も補正する。
         */
        const double increment =
                pitchRate *
                static_cast<double>(
                        buffer->sampleRate
                ) /
                static_cast<double>(
                        actualOutputSampleRate
                );

        for (
                int32_t outputFrame = 0;
                outputFrame < numFrames;
                ++outputFrame
                ) {
            if (
                    position >=
                    static_cast<double>(
                            buffer->frameCount - 1
                    )
                    ) {
                playing.store(
                        false,
                        std::memory_order_release
                );

                break;
            }

            const size_t frameA =
                    static_cast<size_t>(position);

            const size_t frameB =
                    std::min(
                            frameA + 1,
                            buffer->frameCount - 1
                    );

            const float fraction =
                    static_cast<float>(
                            position -
                            static_cast<double>(
                                    frameA
                            )
                    );

            float leftA;
            float rightA;
            float leftB;
            float rightB;

            if (buffer->channelCount == 1) {
                /*
                 * モノラルは左右へ同じ値を出す。
                 */
                leftA =
                        buffer->samples[frameA];

                rightA = leftA;

                leftB =
                        buffer->samples[frameB];

                rightB = leftB;
            } else {
                /*
                 * ステレオはLRをそのまま使う。
                 */
                leftA =
                        buffer->samples[
                                frameA * 2
                        ];

                rightA =
                        buffer->samples[
                                frameA * 2 + 1
                        ];

                leftB =
                        buffer->samples[
                                frameB * 2
                        ];

                rightB =
                        buffer->samples[
                                frameB * 2 + 1
                        ];
            }

            /*
             * 小数位置を線形補間する。
             */
            output[outputFrame * 2] =
                    leftA +
                    (leftB - leftA) *
                    fraction;

            output[outputFrame * 2 + 1] =
                    rightA +
                    (rightB - rightA) *
                    fraction;

            position += increment;
        }

        playbackPosition.store(
                position,
                std::memory_order_release
        );

        return oboe::DataCallbackResult::Continue;
    }

private:
    /*
     * WAVを解析して、新しいAudioBufferを作る。
     *
     * 現時点では以下のみ対応。
     *
     * - RIFF/WAVE
     * - Linear PCM
     * - 16-bit
     * - Mono / Stereo
     */
    static std::shared_ptr<AudioBuffer> decodeWav(
            const uint8_t *data,
            size_t size
    ) {
        if (
                std::memcmp(data, "RIFF", 4) != 0 ||
                std::memcmp(data + 8, "WAVE", 4) != 0
                ) {
            return nullptr;
        }

        uint16_t audioFormat = 0;
        uint16_t channelCount = 0;
        uint16_t bitsPerSample = 0;

        uint32_t sampleRate = 0;

        const uint8_t *pcmData = nullptr;
        uint32_t pcmByteCount = 0;

        size_t position = 12;

        while (position + 8 <= size) {
            const uint8_t *chunk =
                    data + position;

            const uint32_t chunkSize =
                    readUint32LittleEndian(
                            chunk + 4
                    );

            position += 8;

            if (
                    chunkSize >
                    size - position
                    ) {
                return nullptr;
            }

            if (
                    std::memcmp(
                            chunk,
                            "fmt ",
                            4
                    ) == 0
                    ) {
                if (chunkSize < 16) {
                    return nullptr;
                }

                const uint8_t *formatData =
                        data + position;

                audioFormat =
                        readUint16LittleEndian(
                                formatData
                        );

                channelCount =
                        readUint16LittleEndian(
                                formatData + 2
                        );

                sampleRate =
                        readUint32LittleEndian(
                                formatData + 4
                        );

                bitsPerSample =
                        readUint16LittleEndian(
                                formatData + 14
                        );
            } else if (
                    std::memcmp(
                            chunk,
                            "data",
                            4
                    ) == 0
                    ) {
                pcmData =
                        data + position;

                pcmByteCount =
                        chunkSize;
            }

            position += chunkSize;

            /*
             * RIFFチャンクは偶数境界に揃えられる。
             */
            if ((chunkSize & 1u) != 0u) {
                if (position >= size) {
                    break;
                }

                ++position;
            }
        }

        if (
                audioFormat != 1 ||
                bitsPerSample != 16 ||
                (
                        channelCount != 1 &&
                        channelCount != 2
                ) ||
                sampleRate == 0 ||
                pcmData == nullptr ||
                pcmByteCount < 4
                ) {
            return nullptr;
        }

        const size_t sampleCount =
                pcmByteCount /
                sizeof(int16_t);

        const size_t frameCount =
                sampleCount /
                channelCount;

        if (frameCount < 2) {
            return nullptr;
        }

        auto buffer =
                std::make_shared<AudioBuffer>();

        buffer->samples.resize(
                frameCount * channelCount
        );

        buffer->channelCount =
                static_cast<int32_t>(
                        channelCount
                );

        buffer->sampleRate =
                static_cast<int32_t>(
                        sampleRate
                );

        buffer->frameCount =
                frameCount;

        for (
                size_t index = 0;
                index < buffer->samples.size();
                ++index
                ) {
            const size_t byteIndex =
                    index * 2;

            const uint16_t rawSample =
                    readUint16LittleEndian(
                            pcmData + byteIndex
                    );

            const int16_t signedSample =
                    static_cast<int16_t>(
                            rawSample
                    );

            buffer->samples[index] =
                    static_cast<float>(
                            signedSample
                    ) /
                    32768.0f;
        }

        return buffer;
    }

    /*
     * Oboeストリームを必要な場合だけ開く。
     *
     * controlMutexを保持した状態で呼ぶ。
     */
    bool ensureStreamOpen() {
        if (stream) {
            const oboe::StreamState state =
                    stream->getState();

            if (
                    state != oboe::StreamState::Closed &&
                    state != oboe::StreamState::Disconnected
                    ) {
                return true;
            }

            stream->close();
            stream.reset();
        }

        oboe::AudioStreamBuilder builder;

        builder.setDirection(
                oboe::Direction::Output
        );

        builder.setPerformanceMode(
                oboe::PerformanceMode::LowLatency
        );

        builder.setSharingMode(
                oboe::SharingMode::Exclusive
        );

        builder.setFormat(
                oboe::AudioFormat::Float
        );

        builder.setChannelCount(
                oboe::ChannelCount::Stereo
        );

        builder.setUsage(
                oboe::Usage::Game
        );

        builder.setContentType(
                oboe::ContentType::Music
        );

        builder.setDataCallback(this);

        oboe::Result result =
                builder.openStream(stream);

        /*
         * Exclusiveが使えない端末では
         * Sharedへ切り替えて再試行する。
         */
        if (
                result != oboe::Result::OK ||
                !stream
                ) {
            stream.reset();

            builder.setSharingMode(
                    oboe::SharingMode::Shared
            );

            result =
                    builder.openStream(stream);
        }

        if (
                result != oboe::Result::OK ||
                !stream
                ) {
            stream.reset();
            return false;
        }

        outputSampleRate.store(
                stream->getSampleRate(),
                std::memory_order_release
        );

        const oboe::Result startResult =
                stream->requestStart();

        if (startResult != oboe::Result::OK) {
            stream->close();
            stream.reset();

            return false;
        }

        return true;
    }

    static uint16_t readUint16LittleEndian(
            const uint8_t *data
    ) {
        return
                static_cast<uint16_t>(data[0]) |
                (
                        static_cast<uint16_t>(data[1])
                                << 8
                );
    }

    static uint32_t readUint32LittleEndian(
            const uint8_t *data
    ) {
        return
                static_cast<uint32_t>(data[0]) |
                (
                        static_cast<uint32_t>(data[1])
                                << 8
                ) |
                (
                        static_cast<uint32_t>(data[2])
                                << 16
                ) |
                (
                        static_cast<uint32_t>(data[3])
                                << 24
                );
    }

    /*
     * UI/JNI側の操作だけで使用する。
     * Oboeの音声コールバックでは使用しない。
     */
    std::mutex controlMutex;

    std::shared_ptr<oboe::AudioStream> stream;

    /*
     * C++17まではatomic<shared_ptr>ではなく、
     * atomic_load / atomic_storeの自由関数を使用する。
     */
    std::shared_ptr<const AudioBuffer> audioBuffer;

    std::atomic<bool> playing{false};

    std::atomic<float> pitchSemitones{
            0.0f
    };

    std::atomic<double> playbackPosition{
            0.0
    };

    std::atomic<int32_t> outputSampleRate{
            0
    };
};

/*
 * Activityの変化に関係なく、
 * アプリプロセス内で音声エンジンを保持する。
 */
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

    const jsize length =
            env->GetArrayLength(wavBytes);

    if (length <= 0) {
        return JNI_FALSE;
    }

    jbyte *bytes =
            env->GetByteArrayElements(
                    wavBytes,
                    nullptr
            );

    if (bytes == nullptr) {
        return JNI_FALSE;
    }

    const bool success =
            engine.loadWav(
                    reinterpret_cast<
                            const uint8_t *
                            >(bytes),
                    static_cast<size_t>(
                            length
                    )
            );

    env->ReleaseByteArrayElements(
            wavBytes,
            bytes,
            JNI_ABORT
    );

    return success
           ? JNI_TRUE
           : JNI_FALSE;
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