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

enum class PitchMode {
    SEMITONE,
    FINE
}

class MainActivity : ComponentActivity() {

    external fun nativeLoadWav(wavBytes: ByteArray): Boolean
    external fun nativePlay()
    external fun nativeSetPitch(semitones: Float)

    companion object {
        init {
            System.loadLibrary("native-lib")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val wavBytes = resources
            .openRawResource(R.raw.konnyakick)
            .use { input ->
                input.readBytes()
            }

        val audioLoaded = nativeLoadWav(wavBytes)

        setContent {
            var pitchMode by remember {
                mutableStateOf(PitchMode.SEMITONE)
            }

            var pitchSemitones by remember {
                mutableFloatStateOf(0f)
            }

            var pitchRange by remember {
                mutableFloatStateOf(12f)
            }

            fun effectivePitch(): Float {
                return when (pitchMode) {
                    PitchMode.SEMITONE ->
                        pitchSemitones
                            .roundToInt()
                            .toFloat()

                    PitchMode.FINE ->
                        pitchSemitones
                }
            }

            fun updatePitch(newPitch: Float) {
                pitchSemitones = when (pitchMode) {
                    PitchMode.SEMITONE ->
                        newPitch
                            .roundToInt()
                            .toFloat()

                    PitchMode.FINE ->
                        newPitch
                }

                nativeSetPitch(effectivePitch())
            }

            val displayedPitch = effectivePitch()
            val displayedCents =
                (displayedPitch * 100f).roundToInt()

            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(24.dp),
                horizontalAlignment =
                    Alignment.CenterHorizontally,
                verticalArrangement =
                    Arrangement.Center
            ) {
                Text(
                    text = if (audioLoaded) {
                        "Oboe audio ready"
                    } else {
                        "WAV load failed"
                    }
                )

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        nativeSetPitch(effectivePitch())
                        nativePlay()
                    },
                    enabled = audioLoaded,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(220.dp)
                ) {
                    Text("TAP")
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
                            updatePitch(pitchSemitones)
                        }
                    ) {
                        Text("Semitone")
                    }

                    Button(
                        onClick = {
                            pitchMode = PitchMode.FINE
                            nativeSetPitch(pitchSemitones)
                        }
                    ) {
                        Text("Fine")
                    }
                }

                Spacer(Modifier.height(20.dp))

                Text(
                    text = when (pitchMode) {
                        PitchMode.SEMITONE ->
                            "Pitch: " +
                                    "${displayedPitch.roundToInt()} " +
                                    "semitones"

                        PitchMode.FINE ->
                            "Pitch: %.2f semitones (%d cents)"
                                .format(
                                    displayedPitch,
                                    displayedCents
                                )
                    }
                )

                Slider(
                    value = pitchSemitones,
                    onValueChange = { value ->
                        updatePitch(value)
                    },
                    valueRange = -pitchRange..pitchRange,
                    steps = if (
                        pitchMode == PitchMode.SEMITONE
                    ) {
                        (pitchRange * 2f - 1f)
                            .roundToInt()
                            .coerceAtLeast(0)
                    } else {
                        0
                    },
                    modifier = Modifier.fillMaxWidth()
                )

                Spacer(Modifier.height(16.dp))

                Text(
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
                            updatePitch(
                                pitchSemitones.coerceIn(
                                    -12f,
                                    12f
                                )
                            )
                        }
                    ) {
                        Text("±12")
                    }

                    Button(
                        onClick = {
                            pitchRange = 24f
                            updatePitch(
                                pitchSemitones.coerceIn(
                                    -24f,
                                    24f
                                )
                            )
                        }
                    ) {
                        Text("±24")
                    }

                    Button(
                        onClick = {
                            pitchRange = 36f
                            updatePitch(
                                pitchSemitones.coerceIn(
                                    -36f,
                                    36f
                                )
                            )
                        }
                    ) {
                        Text("±36")
                    }
                }

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        updatePitch(0f)
                    }
                ) {
                    Text("Reset pitch")
                }
            }
        }
    }
}