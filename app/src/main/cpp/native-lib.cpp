#include <jni.h>
#include <oboe/Oboe.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

/*
 * デコード完了後は書き換えない音源バッファ。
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
     * WAVを新しいバッファへデコードし、
     * 完成後に現在の音源と交換する。
     */
    bool loadWav(
            const uint8_t *data,
            size_t size
    ) {
        if (data == nullptr || size < 44) {
            return false;
        }

        /*
         * WAV読込やストリーム生成は
         * リアルタイム音声スレッドでは行わない。
         */
        std::lock_guard<std::mutex> lock(
                controlMutex
        );

        auto newBuffer = decodeWav(
                data,
                size
        );

        if (!newBuffer) {
            return false;
        }

        if (!ensureStreamOpen()) {
            return false;
        }

        /*
         * 新しい音源に切り替える。
         *
         * 再生状態の初期化は
         * 音声コールバック側で行う。
         */
        retriggerRequested.store(
                false,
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
     * 再生要求。
     *
     * UIスレッドから再生位置を直接変更せず、
     * 音声コールバックへ要求だけを送る。
     */
    void play() {
        const auto buffer =
                std::atomic_load_explicit(
                        &audioBuffer,
                        std::memory_order_acquire
                );

        if (!buffer || buffer->frameCount < 2) {
            return;
        }

        retriggerRequested.store(
                true,
                std::memory_order_release
        );
    }

    /*
     * ピッチを半音単位で設定する。
     */
    void setPitch(float semitones) {

        if (!std::isfinite(semitones)) {
            return;
        }

        const float safeValue =
                std::clamp(
                        semitones,
                        -60.0f,
                        60.0f
                );

        pitchSemitones.store(
                safeValue,
                std::memory_order_release
        );
    }

    /*
     * Oboeのリアルタイム音声コールバック。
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
         * 出力を無音で初期化する。
         */
        std::fill(
                output,
                output + numFrames * outputChannels,
                0.0f
        );

        /*
         * このコールバック中に使用する音源を保持する。
         */
        const auto buffer =
                std::atomic_load_explicit(
                        &audioBuffer,
                        std::memory_order_acquire
                );

        /*
         * 音源が変更された場合、
         * 再生状態を初期化する。
         */
        if (buffer.get() != currentBuffer) {

            currentBuffer = buffer.get();

            position = 0.0;
            oldPosition = 0.0;

            playing = false;

            fadeOutFramesRemaining = 0;

            retriggerRequested.store(
                    false,
                    std::memory_order_release
            );
        }

        if (
                !buffer ||
                buffer->samples.empty() ||
                buffer->frameCount < 2 ||
                buffer->sampleRate <= 0
                ) {
            playing = false;

            return oboe::DataCallbackResult::Continue;
        }

        /*
         * 再トリガー要求を処理する。
         */
        if (
                retriggerRequested.exchange(
                        false,
                        std::memory_order_acq_rel
                )
                ) {

            if (playing) {

                /*
                 * 現在再生中の音を
                 * 古い音として保持する。
                 */
                oldPosition = position;

                /*
                 * 古い音のフェードアウト開始。
                 */
                fadeOutFramesRemaining =
                        DECLICK_FRAME_COUNT;

            } else {

                /*
                 * 停止中なら古い音は存在しない。
                 */
                fadeOutFramesRemaining = 0;
            }

            /*
             * 新しい音を即座に先頭から再生する。
             *
             * フェードインは行わない。
             */
            position = 0.0;
            playing = true;
        }

        /*
         * 停止中なら無音を返す。
         */
        if (!playing) {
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

        const auto currentPitch =
                static_cast<double>(
                        pitchSemitones.load(
                                std::memory_order_acquire
                        )
                );

        /*
         * 半音数から再生倍率を求める。
         */
        const double pitchRate =
                std::pow(
                        2.0,
                        currentPitch / 12.0
                );

        /*
         * 入力音源と出力端末の
         * サンプルレート差を補正する。
         */
        const double increment =
                pitchRate *
                static_cast<double>(
                        buffer->sampleRate
                ) /
                static_cast<double>(
                        actualOutputSampleRate
                );

        /*
         * 出力フレームを順番に生成する。
         */
        for (
                int32_t outputFrame = 0;
                outputFrame < numFrames;
                ++outputFrame
                ) {

            float leftSample = 0.0f;
            float rightSample = 0.0f;

            /*
             * 新しい音を読み出す。
             */
            if (
                    position <
                    static_cast<double>(
                            buffer->frameCount - 1
                    )
                    ) {

                readSample(
                        *buffer,
                        position,
                        leftSample,
                        rightSample
                );

                position += increment;

            } else {

                /*
                 * 新しい音が終わった場合、
                 * 古い音のフェードだけ残す。
                 */
                playing = false;
            }

            /*
             * 古い音のフェードアウト。
             */
            if (fadeOutFramesRemaining > 0) {

                float oldLeft = 0.0f;
                float oldRight = 0.0f;

                if (
                        oldPosition <
                        static_cast<double>(
                                buffer->frameCount - 1
                        )
                        ) {

                    readSample(
                            *buffer,
                            oldPosition,
                            oldLeft,
                            oldRight
                    );

                    /*
                     * 古い音を徐々に小さくする。
                     */
                    const float fadeGain =
                            static_cast<float>(
                                    fadeOutFramesRemaining
                            ) /
                            static_cast<float>(
                                    DECLICK_FRAME_COUNT
                            );

                    leftSample += oldLeft * fadeGain;
                    rightSample += oldRight * fadeGain;

                    oldPosition += increment;
                }

                --fadeOutFramesRemaining;
            }

            /*
             * 出力。
             *
             * 新しい音にはフェードインを適用しない。
             */
            output[outputFrame * 2] =
                    leftSample;

            output[outputFrame * 2 + 1] =
                    rightSample;

            /*
             * 両方の音が終了したら停止。
             */
            if (
                    !playing &&
                    fadeOutFramesRemaining == 0
                    ) {
                position = 0.0;
                oldPosition = 0.0;
                break;
            }
        }

        return oboe::DataCallbackResult::Continue;
    }

private:

    /*
     * デクリック用フェード長。
     *
     * 48 kHzの場合:
     * 32フレーム 約0.67 ms
     * 64フレーム 約1.33 ms
     * 128フレーム 約2.67 ms
     */
    static constexpr int32_t DECLICK_FRAME_COUNT = 64;

    /*
     * 指定位置からステレオサンプルを読み出す。
     *
     * モノラル・ステレオ両対応。
     * 線形補間を使用する。
     */
    static void readSample(
            const AudioBuffer &buffer,
            double position,
            float &left,
            float &right
    ) {

        if (
                position < 0.0 ||
                position >=
                static_cast<double>(
                        buffer.frameCount - 1
                )
                ) {
            left = 0.0f;
            right = 0.0f;
            return;
        }

        const auto frameA =
                static_cast<size_t>(position);

        const size_t frameB =
                std::min(
                        frameA + 1,
                        buffer.frameCount - 1
                );

        const auto fraction =
                static_cast<float>(
                        position -
                        static_cast<double>(frameA)
                );

        float leftA;
        float rightA;
        float leftB;
        float rightB;

        if (buffer.channelCount == 1) {

            leftA = buffer.samples[frameA];
            rightA = leftA;

            leftB = buffer.samples[frameB];
            rightB = leftB;

        } else {

            leftA = buffer.samples[frameA * 2];
            rightA = buffer.samples[frameA * 2 + 1];

            leftB = buffer.samples[frameB * 2];
            rightB = buffer.samples[frameB * 2 + 1];
        }

        left =
                leftA +
                (leftB - leftA) * fraction;

        right =
                rightA +
                (rightB - rightA) * fraction;
    }

    /*
     * WAVをAudioBufferへデコードする。
     *
     * 対応形式:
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
                data == nullptr ||
                size < 44 ||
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

            if (chunkSize > size - position) {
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

                pcmData = data + position;
                pcmByteCount = chunkSize;
            }

            position += chunkSize;

            /*
             * RIFFチャンクは偶数バイト境界。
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
                pcmByteCount / sizeof(int16_t);

        const size_t frameCount =
                sampleCount / channelCount;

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

        buffer->frameCount = frameCount;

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

            const auto signedSample =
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
         * Exclusiveが使えない場合は
         * Sharedで再試行する。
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

        __android_log_print(
                ANDROID_LOG_INFO,
                "GabbaKickParty",
                "Audio API: %d, Sample Rate: %d, Buffer Size: %d, "
                "Frames Per Burst: %d, Sharing Mode: %d, Performance Mode: %d",
                static_cast<int>(stream->getAudioApi()),
                stream->getSampleRate(),
                stream->getBufferSizeInFrames(),
                stream->getFramesPerBurst(),
                static_cast<int>(stream->getSharingMode()),
                static_cast<int>(stream->getPerformanceMode())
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

    /*
     * リトルエンディアンの16-bit整数を読む。
     */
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

    /*
     * リトルエンディアンの32-bit整数を読む。
     */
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
     * WAV読込とストリーム生成だけで使用する。
     * 音声コールバックではロックしない。
     */
    std::mutex controlMutex;

    std::shared_ptr<oboe::AudioStream> stream;

    /*
     * 完成済みの不変音源データ。
     */
    std::shared_ptr<const AudioBuffer> audioBuffer;

    /*
     * UIスレッドから音声スレッドへの
     * 再トリガー要求。
     */
    std::atomic<bool> retriggerRequested{
            false
    };

    std::atomic<float> pitchSemitones{
            0.0f
    };

    std::atomic<int32_t> outputSampleRate{
            0
    };

    /*
     * 以下は音声コールバックだけが操作する。
     */

    // 現在の音源を識別する。
    const AudioBuffer *currentBuffer = nullptr;

    // 新しい音の再生位置。
    double position = 0.0;

    // 古い音の再生位置。
    double oldPosition = 0.0;

    // 新しい音が再生中かどうか。
    bool playing = false;

    // 古い音のフェードアウト残りフレーム。
    int32_t fadeOutFramesRemaining = 0;
};

/*
 * アプリプロセス内でエンジンを保持する。
 */
static KickEngine engine;

/*
 * WAV読み込み。
 */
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
                    reinterpret_cast<const uint8_t *>(bytes),
                    static_cast<size_t>(length)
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

/*
 * 再生・再トリガー。
 */
extern "C"
JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativePlay(
        JNIEnv *,
        jobject
) {
    engine.play();
}

/*
 * ピッチ変更。
 */
extern "C"
JNIEXPORT void JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeSetPitch(
        JNIEnv *,
        jobject,
        jfloat semitones
) {
    engine.setPitch(semitones);
}