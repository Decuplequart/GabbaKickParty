package com.example.gabbakickparty

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.input.pointer.changedToDown
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

enum class PitchMode {
    SEMITONE,
    FINE
}

/**
 * アプリ内の小型ボタンを四角いデザインに統一する。
 */
@Composable
private fun SquareButton(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    content: @Composable RowScope.() -> Unit
) {
    Button(
        onClick = onClick,
        modifier = modifier,
        enabled = enabled,
        shape = RectangleShape,
        content = content
    )
}

class MainActivity : ComponentActivity() {

    external fun nativeLoadWav(
        wavBytes: ByteArray
    ): Boolean

    external fun nativePlay()

    external fun nativeSetPitch(
        semitones: Float
    )

    private val audioLoadedState: MutableState<Boolean> =
        mutableStateOf(false)

    private val selectedFileNameState: MutableState<String> =
        mutableStateOf("konnyakick.wav")

    private val audioStatusState: MutableState<String> =
        mutableStateOf("Loading...")

    /*
     * OpenDocumentの結果受取処理。
     */
    private val wavPicker =
        registerForActivityResult(
            ActivityResultContracts.OpenDocument()
        ) { uri: Uri? ->
            if (uri != null) {
                loadWavFromUri(uri)
            }
        }

    companion object {
        private const val PREFS_NAME =
            "audio_settings"

        private const val KEY_AUDIO_URI =
            "selected_audio_uri"

        private const val KEY_AUDIO_NAME =
            "selected_audio_name"

        init {
            System.loadLibrary("native-lib")
        }
    }

    override fun onCreate(
        savedInstanceState: Bundle?
    ) {
        super.onCreate(savedInstanceState)

        /*
         * 保存済み音源の復元を試す。
         * 復元できなければ内蔵音源を使う。
         */
        if (!restoreSelectedAudio()) {
            clearSelectedAudio()
            loadBuiltInAudio()
        }

        setContent {
            val audioLoaded =
                audioLoadedState.value

            val selectedFileName =
                selectedFileNameState.value

            val audioStatus =
                audioStatusState.value

            var pitchMode by remember {
                mutableStateOf(
                    PitchMode.SEMITONE
                )
            }

            /*
             * 整数単位の半音。
             */
            var coarseSemitones by remember {
                mutableFloatStateOf(0f)
            }

            /*
             * Fineモードの微調整。
             * -100～+100 cent。
             */
            var fineCents by remember {
                mutableFloatStateOf(0f)
            }

            /*
             * 半音スライダーの表示範囲。
             */
            var pitchRange by remember {
                mutableFloatStateOf(12f)
            }

            fun totalPitch(): Float {
                val coarse =
                    coarseSemitones
                        .roundToInt()
                        .toFloat()

                return when (pitchMode) {
                    PitchMode.SEMITONE -> {
                        coarse
                    }

                    PitchMode.FINE -> {
                        coarse + fineCents / 100f
                    }
                }
            }

            fun sendPitch() {
                nativeSetPitch(
                    totalPitch()
                )
            }

            fun setPitchRange(
                newRange: Float
            ) {
                pitchRange = newRange

                coarseSemitones =
                    coarseSemitones.coerceIn(
                        -newRange,
                        newRange
                    )

                sendPitch()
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
                    .safeDrawingPadding()
                    .padding(
                        horizontal = 20.dp,
                        vertical = 12.dp
                    ),
                horizontalAlignment =
                    Alignment.CenterHorizontally
            ) {
                /*
                 * 上部: 音源情報
                 */
                Text(
                    text = selectedFileName,
                    maxLines = 1
                )

                Text(
                    text = audioStatus
                )

                Spacer(
                    modifier =
                        Modifier.height(8.dp)
                )

                /*
                 * 音源選択
                 */
                Row(
                    modifier =
                        Modifier.fillMaxWidth(),
                    horizontalArrangement =
                        Arrangement.spacedBy(
                            12.dp,
                            Alignment.CenterHorizontally
                        )
                ) {
                    SquareButton(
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

                    SquareButton(
                        onClick = {
                            clearSelectedAudio()
                            loadBuiltInAudio()
                        }
                    ) {
                        Text("Use default")
                    }
                }

                Spacer(
                    modifier =
                        Modifier.height(12.dp)
                )

                /*
                 * 中央: マルチタッチ対応再生パッド
                 *
                 * 1本目の指を置いたまま、
                 * 2本目以降の指で再度鳴らせる。
                 */
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f)
                        .padding(vertical = 8.dp),
                    contentAlignment =
                        Alignment.Center
                ) {
                    Surface(
                        modifier = Modifier
                            .fillMaxSize()
                            .pointerInput(
                                audioLoaded,
                                pitchMode,
                                coarseSemitones,
                                fineCents
                            ) {
                                if (!audioLoaded) {
                                    return@pointerInput
                                }

                                awaitPointerEventScope {
                                    while (true) {
                                        val event =
                                            awaitPointerEvent()

                                        event.changes.forEach {
                                                change ->

                                            if (
                                                change
                                                    .changedToDown()
                                            ) {
                                                nativeSetPitch(
                                                    totalPitch()
                                                )

                                                nativePlay()

                                                change.consume()
                                            }
                                        }
                                    }
                                }
                            },
                        shape = RectangleShape,
                        color =
                            if (audioLoaded) {
                                MaterialTheme
                                    .colorScheme
                                    .primary
                            } else {
                                MaterialTheme
                                    .colorScheme
                                    .surfaceVariant
                            },
                        contentColor =
                            if (audioLoaded) {
                                MaterialTheme
                                    .colorScheme
                                    .onPrimary
                            } else {
                                MaterialTheme
                                    .colorScheme
                                    .onSurfaceVariant
                            }
                    ) {
                        Box(
                            modifier =
                                Modifier.fillMaxSize(),
                            contentAlignment =
                                Alignment.Center
                        ) {
                            Text(
                                text =
                                    if (audioLoaded) {
                                        "GABBA KICK!!!"
                                    } else {
                                        "AUDIO NOT READY"
                                    }
                            )
                        }
                    }
                }

                Spacer(
                    modifier =
                        Modifier.height(8.dp)
                )

                HorizontalDivider()

                Spacer(
                    modifier =
                        Modifier.height(10.dp)
                )

                /*
                 * ピッチモード
                 */
                Row(
                    modifier =
                        Modifier.fillMaxWidth(),
                    horizontalArrangement =
                        Arrangement.SpaceBetween,
                    verticalAlignment =
                        Alignment.CenterVertically
                ) {
                    Text("Pitch mode")

                    Row(
                        horizontalArrangement =
                            Arrangement.spacedBy(
                                8.dp
                            )
                    ) {
                        SquareButton(
                            onClick = {
                                pitchMode =
                                    PitchMode.SEMITONE

                                fineCents = 0f
                                sendPitch()
                            }
                        ) {
                            Text("Semitone")
                        }

                        SquareButton(
                            onClick = {
                                pitchMode =
                                    PitchMode.FINE

                                sendPitch()
                            }
                        ) {
                            Text("Fine")
                        }
                    }
                }

                Spacer(
                    modifier =
                        Modifier.height(8.dp)
                )

                /*
                 * 現在の音程表示
                 */
                if (
                    pitchMode ==
                    PitchMode.SEMITONE
                ) {
                    Text(
                        text =
                            "Pitch: " +
                                    "$displayedCoarse " +
                                    "semitones"
                    )
                } else {
                    Text(
                        text =
                            "Pitch: %.2f semitones " +
                                    "(%+d cents)"
                                        .format(
                                            displayedTotal,
                                            displayedCents
                                        )
                    )
                }

                /*
                 * 半音スライダー
                 */
                Slider(
                    value = coarseSemitones,
                    onValueChange = { value ->
                        coarseSemitones =
                            value
                                .roundToInt()
                                .toFloat()

                        sendPitch()
                    },
                    valueRange =
                        -pitchRange..pitchRange,
                    steps =
                        (pitchRange * 2f - 1f)
                            .roundToInt()
                            .coerceAtLeast(0),
                    modifier =
                        Modifier.fillMaxWidth()
                )

                /*
                 * Fineモードの追加UI
                 */
                if (
                    pitchMode ==
                    PitchMode.FINE
                ) {
                    Text(
                        text =
                            "Fine: " +
                                    "%+d cents".format(
                                        displayedCents
                                    )
                    )

                    Slider(
                        value = fineCents,
                        onValueChange = { value ->
                            fineCents =
                                value
                                    .roundToInt()
                                    .toFloat()

                            sendPitch()
                        },
                        valueRange = -100f..100f,
                        steps = 199,
                        modifier =
                            Modifier.fillMaxWidth()
                    )

                    Row(
                        modifier =
                            Modifier.fillMaxWidth(),
                        horizontalArrangement =
                            Arrangement.SpaceEvenly
                    ) {
                        SquareButton(
                            onClick = {
                                fineCents =
                                    (fineCents - 1f)
                                        .coerceAtLeast(
                                            -100f
                                        )

                                sendPitch()
                            }
                        ) {
                            Text("-1")
                        }

                        SquareButton(
                            onClick = {
                                fineCents = 0f
                                sendPitch()
                            }
                        ) {
                            Text("0 cent")
                        }

                        SquareButton(
                            onClick = {
                                fineCents =
                                    (fineCents + 1f)
                                        .coerceAtMost(
                                            100f
                                        )

                                sendPitch()
                            }
                        ) {
                            Text("+1")
                        }
                    }

                    Spacer(
                        modifier =
                            Modifier.height(6.dp)
                    )
                }

                /*
                 * 範囲選択とリセット
                 */
                Row(
                    modifier =
                        Modifier.fillMaxWidth(),
                    horizontalArrangement =
                        Arrangement.spacedBy(
                            6.dp,
                            Alignment.CenterHorizontally
                        ),
                    verticalAlignment =
                        Alignment.CenterVertically
                ) {
                    SquareButton(
                        onClick = {
                            setPitchRange(12f)
                        }
                    ) {
                        Text("±12")
                    }

                    SquareButton(
                        onClick = {
                            setPitchRange(24f)
                        }
                    ) {
                        Text("±24")
                    }

                    SquareButton(
                        onClick = {
                            setPitchRange(36f)
                        }
                    ) {
                        Text("±36")
                    }

                    SquareButton(
                        onClick = {
                            coarseSemitones = 0f
                            fineCents = 0f
                            sendPitch()
                        }
                    ) {
                        Text("Reset")
                    }
                }

                Spacer(
                    modifier =
                        Modifier.height(4.dp)
                )

                Text(
                    text =
                        "Range: ±" +
                                "${pitchRange.roundToInt()} " +
                                "semitones"
                )
            }
        }
    }

    /**
     * アプリ内蔵のkonnyakick.wavを読み込む。
     */
    private fun loadBuiltInAudio() {
        try {
            val wavBytes =
                resources
                    .openRawResource(
                        R.raw.konnyakick
                    )
                    .use { input ->
                        input.readBytes()
                    }

            val loaded =
                nativeLoadWav(wavBytes)

            audioLoadedState.value =
                loaded

            selectedFileNameState.value =
                "konnyakick.wav"

            audioStatusState.value =
                if (loaded) {
                    "Oboe audio ready"
                } else {
                    "内蔵WAVは非対応形式です"
                }
        } catch (exception: Exception) {
            audioLoadedState.value = false

            selectedFileNameState.value =
                "konnyakick.wav"

            audioStatusState.value =
                "内蔵WAV読込失敗: " +
                        (
                                exception.message
                                    ?: "Unknown error"
                                )
        }
    }

    /**
     * ファイル選択画面で選ばれたWAVを読み込む。
     */
    private fun loadWavFromUri(
        uri: Uri
    ) {
        try {
            /*
             * 再起動後も読み取れるように
             * Uriの権限を保持する。
             */
            try {
                contentResolver
                    .takePersistableUriPermission(
                        uri,
                        Intent
                            .FLAG_GRANT_READ_URI_PERMISSION
                    )
            } catch (_: SecurityException) {
                /*
                 * 永続権限非対応でも、
                 * 現在の読込処理は続行する。
                 */
            }

            val wavBytes =
                contentResolver
                    .openInputStream(uri)
                    ?.use { input ->
                        input.readBytes()
                    }

            if (wavBytes == null) {
                audioStatusState.value =
                    "ファイルを開けませんでした"

                return
            }

            val loaded =
                nativeLoadWav(wavBytes)

            if (!loaded) {
                audioStatusState.value =
                    "非対応のWAVです " +
                            "（PCM 16-bitのみ）"

                return
            }

            val fileName =
                getDisplayName(uri)
                    ?: "Selected WAV"

            audioLoadedState.value = true

            selectedFileNameState.value =
                fileName

            audioStatusState.value =
                "Oboe audio ready"

            saveSelectedAudio(
                uri = uri,
                fileName = fileName
            )
        } catch (exception: Exception) {
            audioStatusState.value =
                "読み込み失敗: " +
                        (
                                exception.message
                                    ?: "Unknown error"
                                )
        }
    }

    /**
     * 前回選択した音源を復元する。
     */
    private fun restoreSelectedAudio(): Boolean {
        val preferences =
            getSharedPreferences(
                PREFS_NAME,
                MODE_PRIVATE
            )

        val uriText =
            preferences.getString(
                KEY_AUDIO_URI,
                null
            ) ?: return false

        val savedName =
            preferences.getString(
                KEY_AUDIO_NAME,
                null
            )

        return try {
            val uri =
                Uri.parse(uriText)

            val wavBytes =
                contentResolver
                    .openInputStream(uri)
                    ?.use { input ->
                        input.readBytes()
                    }
                    ?: return false

            val loaded =
                nativeLoadWav(wavBytes)

            if (!loaded) {
                return false
            }

            audioLoadedState.value = true

            selectedFileNameState.value =
                savedName
                    ?: getDisplayName(uri)
                            ?: "Selected WAV"

            audioStatusState.value =
                "Oboe audio ready"

            true
        } catch (_: Exception) {
            false
        }
    }

    /**
     * 選択した音源情報を保存する。
     */
    private fun saveSelectedAudio(
        uri: Uri,
        fileName: String
    ) {
        getSharedPreferences(
            PREFS_NAME,
            MODE_PRIVATE
        )
            .edit()
            .putString(
                KEY_AUDIO_URI,
                uri.toString()
            )
            .putString(
                KEY_AUDIO_NAME,
                fileName
            )
            .apply()
    }

    /**
     * 保存済み音源情報を削除する。
     */
    private fun clearSelectedAudio() {
        getSharedPreferences(
            PREFS_NAME,
            MODE_PRIVATE
        )
            .edit()
            .remove(KEY_AUDIO_URI)
            .remove(KEY_AUDIO_NAME)
            .apply()
    }

    /**
     * content Uriからファイル名を取得する。
     */
    private fun getDisplayName(
        uri: Uri
    ): String? {
        return contentResolver
            .query(
                uri,
                arrayOf(
                    OpenableColumns.DISPLAY_NAME
                ),
                null,
                null,
                null
            )
            ?.use { cursor ->
                val nameColumn =
                    cursor.getColumnIndex(
                        OpenableColumns.DISPLAY_NAME
                    )

                if (
                    nameColumn >= 0 &&
                    cursor.moveToFirst()
                ) {
                    cursor.getString(
                        nameColumn
                    )
                } else {
                    null
                }
            }
    }
}