package com.example.gabbakickparty

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.MutableState

enum class PitchMode {
    SEMITONE,
    FINE
}

class MainActivity : ComponentActivity() {

    external fun nativeLoadWav(wavBytes: ByteArray): Boolean
    external fun nativePlay()
    external fun nativeSetPitch(semitones: Float)

    private val audioLoadedState: MutableState<Boolean> =
        mutableStateOf(false)

    private val selectedFileNameState: MutableState<String> =
        mutableStateOf("konnyakick.wav")

    private val audioStatusState: MutableState<String> =
        mutableStateOf("Loading...")

    companion object {
        init {
            System.loadLibrary("native-lib")
        }
    }

    private fun loadWavFromUri(uri: Uri) {
        try {
            val wavBytes = contentResolver
                .openInputStream(uri)
                ?.use { input ->
                    input.readBytes()
                }

            if (wavBytes == null) {
                audioStatusState.value =
                    "ファイルを開けませんでした"

                return
            }

            val loaded = nativeLoadWav(wavBytes)

            if (loaded) {
                audioLoadedState.value = true
                selectedFileNameState.value =
                    getDisplayName(uri) ?: "Selected WAV"

                audioStatusState.value = "Oboe audio ready"
            } else {
                audioStatusState.value =
                    "非対応のWAVです（PCM 16-bitのみ）"
            }
        } catch (exception: Exception) {
            audioStatusState.value =
                "読み込み失敗: " +
                        (exception.message ?: "Unknown error")
        }
    }

    private fun getDisplayName(uri: Uri): String? {
        return contentResolver.query(
            uri,
            arrayOf(OpenableColumns.DISPLAY_NAME),
            null,
            null,
            null
        )?.use { cursor ->
            val nameColumn =
                cursor.getColumnIndex(
                    OpenableColumns.DISPLAY_NAME
                )

            if (
                nameColumn >= 0 &&
                cursor.moveToFirst()
            ) {
                cursor.getString(nameColumn)
            } else {
                null
            }
        }
    }

    private val wavPicker =
        registerForActivityResult(
            ActivityResultContracts.OpenDocument()
        ) { uri ->
            if (uri != null) {
                loadWavFromUri(uri)
            }
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val wavBytes = resources
            .openRawResource(R.raw.konnyakick)
            .use { input ->
                input.readBytes()
            }

        audioLoadedState.value =
            nativeLoadWav(wavBytes)

        audioStatusState.value =
            if (audioLoadedState.value) {
                "Oboe audio ready"
            } else {
                "内蔵WAVの読み込みに失敗しました"
            }

        setContent {
            val audioLoaded = audioLoadedState.value
            val selectedFileName = selectedFileNameState.value
            val audioStatus = audioStatusState.value

            var pitchMode by remember {
                mutableStateOf(PitchMode.SEMITONE)
            }

            // 整数半音
            var coarseSemitones by remember {
                mutableFloatStateOf(0f)
            }

            // 微調整: -100～+100 cent
            var fineCents by remember {
                mutableFloatStateOf(0f)
            }

            var pitchRange by remember {
                mutableFloatStateOf(12f)
            }

            fun totalPitch(): Float {
                val coarse =
                    coarseSemitones.roundToInt().toFloat()

                return when (pitchMode) {
                    PitchMode.SEMITONE ->
                        coarse

                    PitchMode.FINE ->
                        coarse + fineCents / 100f
                }
            }

            fun sendPitch() {
                nativeSetPitch(totalPitch())
            }

            val displayedCoarse =
                coarseSemitones.roundToInt()

            val displayedCents =
                fineCents.roundToInt()

            val displayedTotal =
                totalPitch()

            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(24.dp),
                horizontalAlignment =
                    Alignment.CenterHorizontally,
                verticalArrangement =
                    Arrangement.Center
            ) {
                Text(text = audioStatus)

                Spacer(Modifier.height(4.dp))

                Text(
                    text = "Sound: $selectedFileName"
                )

                Spacer(Modifier.height(12.dp))

                Spacer(Modifier.height(12.dp))

                Button(
                    onClick = {
                        wavPicker.launch(
                            arrayOf(
                                "audio/wav",
                                "audio/x-wav",
                                "audio/*"
                            )
                        )
                    }
                ) {
                    Text("Select WAV")
                }

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        sendPitch()
                        nativePlay()
                    },
                    enabled = audioLoaded,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(220.dp)
                ) {
                    Text("GABBA KICK!!!")
                }

                Spacer(Modifier.height(24.dp))

                Text("Pitch mode")

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement =
                        Arrangement.SpaceEvenly
                ) {
                    Button(
                        onClick = {
                            pitchMode = PitchMode.SEMITONE

                            // Semitoneモードでは微調整を無効化
                            fineCents = 0f

                            sendPitch()
                        }
                    ) {
                        Text("Semitone")
                    }

                    Button(
                        onClick = {
                            pitchMode = PitchMode.FINE
                            sendPitch()
                        }
                    ) {
                        Text("Fine")
                    }
                }

                Spacer(Modifier.height(20.dp))

                if (pitchMode == PitchMode.SEMITONE) {
                    Text(
                        text =
                            "Pitch: $displayedCoarse semitones"
                    )
                } else {
                    Text(
                        text =
                            "Semitone: $displayedCoarse"
                    )

                    Text(
                        text =
                            "Fine: " +
                                    "%+d cents".format(displayedCents)
                    )

                    Text(
                        text =
                            "Total: %.2f semitones"
                                .format(displayedTotal)
                    )
                }

                Spacer(Modifier.height(8.dp))

                // メインの半音スライダー
                Slider(
                    value = coarseSemitones,
                    onValueChange = { value ->
                        coarseSemitones =
                            value.roundToInt().toFloat()

                        sendPitch()
                    },
                    valueRange = -pitchRange..pitchRange,
                    steps = (pitchRange * 2f - 1f)
                        .roundToInt()
                        .coerceAtLeast(0),
                    modifier = Modifier.fillMaxWidth()
                )

                Text("Semitone")

                // Fineモードだけ微調整スライダーを表示
                if (pitchMode == PitchMode.FINE) {
                    Spacer(Modifier.height(12.dp))

                    Slider(
                        value = fineCents,
                        onValueChange = { value ->
                            fineCents =
                                value.roundToInt().toFloat()

                            sendPitch()
                        },
                        valueRange = -100f..100f,

                        // -100～+100を1 cent刻みにする
                        steps = 199,

                        modifier = Modifier.fillMaxWidth()
                    )

                    Text(
                        text =
                            "Fine: " +
                                    "%+d cents".format(displayedCents)
                    )

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement =
                            Arrangement.SpaceEvenly
                    ) {
                        Button(
                            onClick = {
                                fineCents =
                                    (fineCents - 1f)
                                        .coerceAtLeast(-100f)

                                sendPitch()
                            }
                        ) {
                            Text("-1 cent")
                        }

                        Button(
                            onClick = {
                                fineCents = 0f
                                sendPitch()
                            }
                        ) {
                            Text("0 cent")
                        }

                        Button(
                            onClick = {
                                fineCents =
                                    (fineCents + 1f)
                                        .coerceAtMost(100f)

                                sendPitch()
                            }
                        ) {
                            Text("+1 cent")
                        }
                    }
                }

                Spacer(Modifier.height(16.dp))

                Text(
                    text =
                        "Pitch range: " +
                                "±${pitchRange.roundToInt()} semitones"
                )

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement =
                        Arrangement.SpaceEvenly
                ) {
                    Button(
                        onClick = {
                            pitchRange = 12f
                            coarseSemitones =
                                coarseSemitones.coerceIn(
                                    -12f,
                                    12f
                                )

                            sendPitch()
                        }
                    ) {
                        Text("±12")
                    }

                    Button(
                        onClick = {
                            pitchRange = 24f
                            coarseSemitones =
                                coarseSemitones.coerceIn(
                                    -24f,
                                    24f
                                )

                            sendPitch()
                        }
                    ) {
                        Text("±24")
                    }

                    Button(
                        onClick = {
                            pitchRange = 36f
                            coarseSemitones =
                                coarseSemitones.coerceIn(
                                    -36f,
                                    36f
                                )

                            sendPitch()
                        }
                    ) {
                        Text("±36")
                    }
                }

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        coarseSemitones = 0f
                        fineCents = 0f

                        sendPitch()
                    }
                ) {
                    Text("Reset pitch")
                }
            }
        }
    }
}