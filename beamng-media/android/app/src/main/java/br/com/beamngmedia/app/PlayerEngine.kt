package br.com.beamngmedia.app

import android.content.ContentUris
import android.content.Context
import android.media.MediaPlayer
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import java.io.File
import java.io.RandomAccessFile
import kotlin.math.sin

data class Track(
    val id: String,
    val title: String,
    val artist: String,
    val durationMs: Long,
    val uri: Uri
)

data class PlayerState(
    val playing: Boolean = false,
    val trackId: String? = null,
    val title: String = "",
    val artist: String = "",
    val positionMs: Long = 0,
    val durationMs: Long = 0,
    val volume: Int = 80
)

/**
 * Motor de reprodução compartilhado: toca as faixas do dispositivo (MediaStore)
 * ou, quando o emulador não tem músicas, faixas demo geradas localmente.
 * A Activity e o MediaDeckService (Android Auto) observam os mesmos eventos.
 */
object PlayerEngine {
    var tracks: List<Track> = emptyList()
        private set
    val state: PlayerState get() = _state
    private var _state = PlayerState()

    val listeners = mutableListOf<(PlayerState) -> Unit>()

    private var player: MediaPlayer? = null
    private var currentIndex = -1
    private val handler = Handler(Looper.getMainLooper())

    private val ticker = object : Runnable {
        override fun run() {
            if (_state.playing) {
                val p = player
                val pos = p?.currentPosition?.toLong() ?: 0L
                _state = _state.copy(positionMs = pos)
                emit()
            }
            handler.postDelayed(this, 500)
        }
    }

    fun load(context: Context) {
        tracks = TrackRepository.load(context)
        if (tracks.isNotEmpty() && currentIndex < 0) {
            prepare(context, 0, autoplay = false)
        }
        emit()
        handler.removeCallbacks(ticker)
        handler.post(ticker)
    }

    private fun emit() {
        val snapshot = _state
        listeners.toList().forEach { it(snapshot) }
    }

    private fun prepare(context: Context, index: Int, autoplay: Boolean) {
        if (tracks.isEmpty()) return
        val i = ((index % tracks.size) + tracks.size) % tracks.size
        val track = tracks[i]
        currentIndex = i
        player?.release()
        val mp = MediaPlayer()
        try {
            mp.setDataSource(context, track.uri)
            mp.prepare()
            mp.setVolume(_state.volume / 100f, _state.volume / 100f)
            mp.setOnCompletionListener { next(context) }
            player = mp
        } catch (e: Exception) {
            // Faixa indisponível: tenta a próxima na próxima chamada.
            return
        }
        _state = _state.copy(
            trackId = track.id,
            title = track.title,
            artist = track.artist,
            positionMs = 0,
            durationMs = mp.duration.toLong().coerceAtLeast(0),
            playing = autoplay
        )
        if (autoplay) mp.start()
        emit()
    }

    fun play(context: Context) {
        if (tracks.isEmpty()) return
        if (player == null) prepare(context, currentIndex.coerceAtLeast(0), autoplay = true)
        else {
            player?.start()
            _state = _state.copy(playing = true)
            emit()
        }
    }

    fun pause() {
        player?.pause()
        _state = _state.copy(playing = false)
        emit()
    }

    fun toggle(context: Context) {
        if (_state.playing) pause() else play(context)
    }

    fun stop() {
        player?.pause()
        player?.seekTo(0)
        _state = _state.copy(playing = false, positionMs = 0)
        emit()
    }

    fun next(context: Context) {
        if (tracks.isEmpty()) return
        prepare(context, currentIndex + 1, autoplay = true)
    }

    fun previous(context: Context) {
        if (tracks.isEmpty()) return
        val p = player
        if (p != null && p.currentPosition > 3000) {
            p.seekTo(0)
            _state = _state.copy(positionMs = 0)
            emit()
        } else {
            prepare(context, currentIndex - 1, autoplay = true)
        }
    }

    fun select(context: Context, trackId: String) {
        val i = tracks.indexOfFirst { it.id == trackId }
        if (i >= 0) prepare(context, i, autoplay = true)
    }

    fun seek(positionMs: Long) {
        val p = player ?: return
        p.seekTo(positionMs.toInt().coerceIn(0, p.duration))
        _state = _state.copy(positionMs = p.currentPosition.toLong())
        emit()
    }

    fun setVolume(volume: Int) {
        val v = volume.coerceIn(0, 100)
        player?.setVolume(v / 100f, v / 100f)
        _state = _state.copy(volume = v)
        emit()
    }

    fun release() {
        handler.removeCallbacks(ticker)
        player?.release()
        player = null
        listeners.clear()
    }
}

/**
 * Fonte das faixas: músicas reais do dispositivo via MediaStore; se não houver
 * nenhuma (emulador de fábrica), gera faixas demo em WAV dentro do cache.
 */
object TrackRepository {

    fun load(context: Context): List<Track> {
        val fromStore = loadFromMediaStore(context)
        if (fromStore.isNotEmpty()) return fromStore
        return demoTracks(context)
    }

    private fun loadFromMediaStore(context: Context): List<Track> {
        val out = mutableListOf<Track>()
        val projection = arrayOf(
            MediaStore.Audio.Media._ID,
            MediaStore.Audio.Media.TITLE,
            MediaStore.Audio.Media.ARTIST,
            MediaStore.Audio.Media.DURATION
        )
        val selection = "${MediaStore.Audio.Media.IS_MUSIC} != 0"
        try {
            context.contentResolver.query(
                MediaStore.Audio.Media.EXTERNAL_CONTENT_URI,
                projection, selection, null,
                "${MediaStore.Audio.Media.TITLE} ASC"
            )?.use { c ->
                val idCol = c.getColumnIndexOrThrow(MediaStore.Audio.Media._ID)
                val titleCol = c.getColumnIndexOrThrow(MediaStore.Audio.Media.TITLE)
                val artistCol = c.getColumnIndexOrThrow(MediaStore.Audio.Media.ARTIST)
                val durCol = c.getColumnIndexOrThrow(MediaStore.Audio.Media.DURATION)
                while (c.moveToNext()) {
                    val id = c.getLong(idCol)
                    out += Track(
                        id = "ms-$id",
                        title = c.getString(titleCol) ?: "Faixa $id",
                        artist = c.getString(artistCol) ?: "Desconhecido",
                        durationMs = c.getLong(durCol).coerceAtLeast(0),
                        uri = ContentUris.withAppendedId(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, id)
                    )
                }
            }
        } catch (e: SecurityException) {
            // Sem permissão: cai nas faixas demo.
        }
        return out
    }

    private fun demoTracks(context: Context): List<Track> {
        val dir = File(context.cacheDir, "demo").apply { mkdirs() }
        val specs = listOf(
            Triple("demo-1", "Arranque", 440.0),
            Triple("demo-2", "Curva", 523.25),
            Triple("demo-3", "Reta", 659.25),
            Triple("demo-4", "Box", 587.33),
            Triple("demo-5", "Bandeirada", 494.0)
        )
        return specs.map { (id, title, freq) ->
            val file = File(dir, "$id.wav")
            if (!file.exists() || file.length() < 1000) writeToneWav(file, freq, seconds = 9)
            Track(
                id = id,
                title = title,
                artist = "MediaDeck Demo",
                durationMs = 9000,
                uri = Uri.fromFile(file)
            )
        }
    }

    /** Gera um WAV PCM 16-bit mono (22050 Hz) com um tom e envelope suave. */
    private fun writeToneWav(file: File, freq: Double, seconds: Int) {
        val rate = 22050
        val samples = rate * seconds
        val dataSize = samples * 2
        RandomAccessFile(file, "rw").use { raf ->
            raf.setLength(0)
            val header = ByteArray(44)
            fun str(off: Int, s: String) = s.forEachIndexed { i, c -> header[off + i] = c.toByte() }
            str(0, "RIFF"); str(8, "WAVE"); str(12, "fmt "); str(36, "data")
            fun le(off: Int, v: Int) {
                header[off] = (v and 0xFF).toByte()
                header[off + 1] = ((v shr 8) and 0xFF).toByte()
                header[off + 2] = ((v shr 16) and 0xFF).toByte()
                header[off + 3] = ((v shr 24) and 0xFF).toByte()
            }
            le(4, 36 + dataSize); le(16, 16); le(20, 1); le(22, 1)
            le(24, rate); le(28, rate * 2); le(32, 2); le(34, 16)
            le(40, dataSize)
            raf.write(header)
            val buf = ByteArray(4096)
            var i = 0
            while (i < samples) {
                var n = 0
                while (n < buf.size / 2 && i < samples) {
                    val t = i.toDouble() / rate
                    val env = (sin(Math.PI * t / 9.0) * 0.8 + 0.2).coerceIn(0.0, 1.0)
                    val sample = (sin(2.0 * Math.PI * freq * t) * env * 12000).toInt()
                    buf[n * 2] = (sample and 0xFF).toByte()
                    buf[n * 2 + 1] = ((sample shr 8) and 0xFF).toByte()
                    n++; i++
                }
                raf.write(buf, 0, n * 2)
            }
        }
    }
}
