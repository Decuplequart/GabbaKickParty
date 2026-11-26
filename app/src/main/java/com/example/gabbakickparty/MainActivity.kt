package com.example.gabbakickparty

import android.media.AudioAttributes
import android.media.SoundPool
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
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlin.math.pow
import kotlin.math.roundToInt

enum class PitchMode {
    SEMITONE,
    FINE
}

class MainActivity : ComponentActivity() {

    external fun nativeTest(): String

    companion object {
        init {
            System.loadLibrary("native-lib")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val nativeMessage = nativeTest()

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

            var currentStreamId by remember {
                mutableIntStateOf(0)
            }

            var loadedSoundCount by remember {
                mutableIntStateOf(0)
            }

            val soundPool = remember {
                val attributes = AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(
                        AudioAttributes.CONTENT_TYPE_SONIFICATION
                    )
                    .build()

                SoundPool.Builder()
                    .setMaxStreams(1)
                    .setAudioAttributes(attributes)
                    .build()
            }

            val soundMinus24 = remember(soundPool) {
                soundPool.load(
                    this@MainActivity,
                    R.raw.konnyakick,
                    1
                )
            }

            val soundOriginal = remember(soundPool) {
                soundPool.load(
                    this@MainActivity,
                    R.raw.konnyakick,
                    1
                )
            }

            val soundPlus24 = remember(soundPool) {
                soundPool.load(
                    this@MainActivity,
                    R.raw.konnyakick,
                    1
                )
            }

            val soundLoaded = loadedSoundCount >= 3

            DisposableEffect(soundPool) {
                soundPool.setOnLoadCompleteListener { _, _, status ->
                    if (status == 0) {
                        loadedSoundCount++
                    }
                }

                onDispose {
                    soundPool.release()
                }
            }

            fun normalizedPitch(): Float {
                return when (pitchMode) {
                    PitchMode.SEMITONE ->
                        pitchSemitones.roundToInt().toFloat()

                    PitchMode.FINE ->
                        pitchSemitones
                }
            }

            fun playKick() {
                if (!soundLoaded) return

                if (currentStreamId != 0) {
                    soundPool.stop(currentStreamId)
                }

                val targetPitch = normalizedPitch()

                val soundId: Int
                val basePitch: Float

                when {
                    targetPitch < -12f -> {
                        soundId = soundMinus24
                        basePitch = -24f
                    }

                    targetPitch > 12f -> {
                        soundId = soundPlus24
                        basePitch = 24f
                    }

                    else -> {
                        soundId = soundOriginal
                        basePitch = 0f
                    }
                }

                val relativePitch = targetPitch - basePitch

                val playbackRate =
                    2.0.pow(relativePitch / 12.0)
                        .toFloat()
                        .coerceIn(0.5f, 2.0f)

                currentStreamId = soundPool.play(
                    soundId,
                    1.0f,
                    1.0f,
                    1,
                    0,
                    playbackRate
                )
            }

            val displayedPitch = normalizedPitch()
            val displayedCents = (displayedPitch * 100f).roundToInt()

            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(24.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center
            ) {
                Text(text = nativeMessage)

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        playKick()
                    },
                    enabled = soundLoaded,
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
                    horizontalArrangement = Arrangement.SpaceEvenly
                ) {
                    Button(
                        onClick = {
                            pitchMode = PitchMode.SEMITONE
                            pitchSemitones =
                                pitchSemitones.roundToInt().toFloat()
                        }
                    ) {
                        Text("Semitone")
                    }

                    Button(
                        onClick = {
                            pitchMode = PitchMode.FINE
                        }
                    ) {
                        Text("Fine")
                    }
                }

                Spacer(Modifier.height(20.dp))

                Text(
                    text = when (pitchMode) {
                        PitchMode.SEMITONE ->
                            "Pitch: ${displayedPitch.roundToInt()} semitones"

                        PitchMode.FINE ->
                            "Pitch: %.2f semitones (%d cents)".format(
                                displayedPitch,
                                displayedCents
                            )
                    }
                )

                Slider(
                    value = pitchSemitones,
                    onValueChange = { newValue ->
                        pitchSemitones = when (pitchMode) {
                            PitchMode.SEMITONE ->
                                newValue.roundToInt().toFloat()

                            PitchMode.FINE ->
                                newValue
                        }
                    },
                    valueRange = -pitchRange..pitchRange,
                    steps = if (pitchMode == PitchMode.SEMITONE) {
                        (pitchRange * 2f - 1f)
                            .roundToInt()
                            .coerceAtLeast(0)
                    } else {
                        0
                    },
                    modifier = Modifier.fillMaxWidth()
                )

                Spacer(Modifier.height(16.dp))

                Text("Pitch range: ±${pitchRange.roundToInt()} semitones")

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceEvenly
                ) {
                    Button(
                        onClick = {
                            pitchRange = 12f
                            pitchSemitones =
                                pitchSemitones.coerceIn(-12f, 12f)
                        }
                    ) {
                        Text("±12")
                    }

                    Button(
                        onClick = {
                            pitchRange = 24f
                            pitchSemitones =
                                pitchSemitones.coerceIn(-24f, 24f)
                        }
                    ) {
                        Text("±24")
                    }

                    Button(
                        onClick = {
                            pitchRange = 36f
                            pitchSemitones =
                                pitchSemitones.coerceIn(-36f, 36f)
                        }
                    ) {
                        Text("±36")
                    }
                }

                Spacer(Modifier.height(16.dp))

                Button(
                    onClick = {
                        pitchSemitones = 0f
                    }
                ) {
                    Text("Reset pitch")
                }
            }
        }
    }
}