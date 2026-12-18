package br.com.beamngmedia.app

import android.Manifest
import android.content.ComponentName
import android.content.Intent
import android.content.pm.PackageManager
import android.media.browse.MediaBrowser
import android.os.Build
import android.os.Bundle
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.ListView
import android.widget.SeekBar
import android.widget.TextView
import android.app.Activity
import android.os.Handler
import android.os.Looper
import kotlin.concurrent.thread

/**
 * Tela do "celular emulado": espelho do que o mod do BeamNG mostra no canto
 * da tela do carro. Aqui o usuário controla a mídia e dispara a conexão com
 * o Android Auto real (Desktop Head Unit) e com o próprio emulador.
 */
class MainActivity : Activity() {

    private lateinit var statusText: TextView
    private lateinit var deviceText: TextView
    private lateinit var aaText: TextView
    private lateinit var trackTitle: TextView
    private lateinit var trackArtist: TextView
    private lateinit var seekBar: SeekBar
    private lateinit var posText: TextView
    private lateinit var durText: TextView
    private lateinit var btnPlay: Button
    private lateinit var volBar: SeekBar
    private lateinit var volText: TextView
    private lateinit var trackList: ListView

    private lateinit var adapter: ArrayAdapter<String>
    private val mainHandler = Handler(Looper.getMainLooper())
    private var seeking = false
    private var browser: MediaBrowser? = null

    private val stateListener: (PlayerState) -> Unit = { s ->
        mainHandler.post { renderPlayer(s) }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        statusText = findViewById(R.id.statusText)
        deviceText = findViewById(R.id.deviceText)
        aaText = findViewById(R.id.aaText)
        trackTitle = findViewById(R.id.trackTitle)
        trackArtist = findViewById(R.id.trackArtist)
        seekBar = findViewById(R.id.seekBar)
        posText = findViewById(R.id.posText)
        durText = findViewById(R.id.durText)
        btnPlay = findViewById(R.id.btnPlay)
        volBar = findViewById(R.id.volBar)
        volText = findViewById(R.id.volText)
        trackList = findViewById(R.id.trackList)

        adapter = ArrayAdapter(this, android.R.layout.simple_list_item_1, mutableListOf())
        trackList.adapter = adapter

        PlayerEngine.load(applicationContext)
        PlayerEngine.listeners.add(stateListener)
        renderPlayer(PlayerEngine.state)
        renderTracks()

        // Inicia o serviço de mídia: notificação + canal do Android Auto.
        val svc = Intent(this, MediaDeckService::class.java)
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc) else startService(svc)

        bindAuto()

        findViewById<Button>(R.id.btnPlay).setOnClickListener {
            PlayerEngine.toggle(this)
        }
        findViewById<Button>(R.id.btnNext).setOnClickListener { PlayerEngine.next(this) }
        findViewById<Button>(R.id.btnPrev).setOnClickListener { PlayerEngine.previous(this) }

        seekBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                if (fromUser) posText.text = fmt(p.toLong())
            }
            override fun onStartTrackingTouch(sb: SeekBar?) { seeking = true }
            override fun onStopTrackingTouch(sb: SeekBar?) {
                seeking = false
                PlayerEngine.seek((sb?.progress ?: 0).toLong())
            }
        })

        volBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                if (fromUser) volText.text = "$p%"
            }
            override fun onStartTrackingTouch(sb: SeekBar?) {}
            override fun onStopTrackingTouch(sb: SeekBar?) {
                PlayerEngine.setVolume(sb?.progress ?: 80)
            }
        })

        trackList.setOnItemClickListener { _, _, position, _ ->
            PlayerEngine.tracks.getOrNull(position)?.let {
                PlayerEngine.select(this, it.id)
            }
        }

        findViewById<Button>(R.id.btnEmulator).setOnClickListener {
            statusText.text = "Solicitando emulador ao bridge…"
            thread {
                val conn = java.net.URL("${BridgeClient.BASE}/api/emulator/start")
                    .openConnection() as java.net.HttpURLConnection
                conn.requestMethod = "POST"
                conn.doOutput = true
                conn.connectTimeout = 3000
                conn.outputStream.use { it.write("{}".toByteArray()) }
                val code = conn.responseCode
                mainHandler.post {
                    statusText.text = if (code in 200..299)
                        "Emulador: iniciando (Android 13, 4 GB)…"
                    else "Bridge: porta 8377 indisponível"
                }
            }
        }

        findViewById<Button>(R.id.btnAndroidAuto).setOnClickListener {
            aaText.text = "Android Auto: abrindo no aparelho e iniciando DHU…"
            thread {
                try {
                    val conn = java.net.URL("${BridgeClient.BASE}/api/android-auto/start")
                        .openConnection() as java.net.HttpURLConnection
                    conn.requestMethod = "POST"
                    conn.doOutput = true
                    conn.connectTimeout = 4000
                    conn.outputStream.use { it.write("{}".toByteArray()) }
                    val code = conn.responseCode
                    mainHandler.post {
                        aaText.text = if (code in 200..299)
                            "Android Auto: DHU no PC + app aberto neste aparelho (USB/Wi-Fi)"
                        else "Android Auto: bridge offline (rode node server.js)"
                    }
                } catch (e: Exception) {
                    mainHandler.post { aaText.text = "Android Auto: bridge offline" }
                }
            }
        }

        requestAudioPermission()
        startBridgeStatusLoop()
    }

    /** Liga o MediaBrowser ao próprio serviço — é o mesmo caminho que o Android Auto usa. */
    private fun bindAuto() {
        browser = MediaBrowser(
            this,
            ComponentName(this, MediaDeckService::class.java),
            object : MediaBrowser.ConnectionCallback() {
                override fun onConnected() {
                    browser?.subscribe("root", object : MediaBrowser.SubscriptionCallback() {
                        override fun onChildrenLoaded(
                            parentId: String,
                            children: MutableList<android.media.browse.MediaBrowser.MediaItem>
                        ) {
                            renderTracks()
                        }
                    })
                }
                override fun onConnectionFailed() {}
            },
            null
        )
    }

    private fun requestAudioPermission() {
        val perm = if (Build.VERSION.SDK_INT >= 33) Manifest.permission.READ_MEDIA_AUDIO
        else Manifest.permission.READ_EXTERNAL_STORAGE
        if (checkSelfPermission(perm) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(perm), 1)
        }
    }

    private fun startBridgeStatusLoop() {
        thread(name = "mediadeck-status") {
            while (!isFinishing) {
                val st = BridgeClient.getState()
                mainHandler.post {
                    if (st == null) {
                        statusText.text = "Bridge: offline — inicie beamng-media/bridge/server.js"
                    } else {
                        val dev = st.optJSONObject("device") ?: org.json.JSONObject()
                        val aa = st.optJSONObject("androidAuto") ?: org.json.JSONObject()
                        statusText.text = "Bridge: online v${st.optJSONObject("bridge")?.optString("version") ?: ""} · porta 8377"
                        deviceText.text = "Dispositivo: ${dev.optString("name", "—")}"
                        aaText.text = "Android Auto: " + if (aa.optBoolean("dhuRunning"))
                            "ativo (DHU)" else aa.optString("status", "aguardando")
                    }
                }
                try { Thread.sleep(2000) } catch (e: InterruptedException) { break }
            }
        }
    }

    private fun renderPlayer(s: PlayerState) {
        trackTitle.text = s.title.ifEmpty { "—" }
        trackArtist.text = s.artist.ifEmpty { "—" }
        btnPlay.text = if (s.playing) getString(R.string.btn_pause) else getString(R.string.btn_play)
        if (!seeking) {
            seekBar.max = s.durationMs.toInt().coerceAtLeast(0)
            seekBar.progress = s.positionMs.toInt().coerceAtLeast(0)
        }
        posText.text = fmt(s.positionMs)
        durText.text = fmt(s.durationMs)
        volBar.progress = s.volume
        volText.text = "${s.volume}%"
        renderTracks()
    }

    private fun renderTracks() {
        adapter.clear()
        adapter.addAll(PlayerEngine.tracks.map { "${it.title} — ${it.artist}" })
        adapter.notifyDataSetChanged()
        val idx = PlayerEngine.tracks.indexOfFirst { it.id == PlayerEngine.state.trackId }
        if (idx >= 0) trackList.setSelection(idx)
    }

    private fun fmt(ms: Long): String {
        val total = (ms / 1000).toInt()
        return "${total / 60}:${(total % 60).toString().padStart(2, '0')}"
    }

    override fun onStart() {
        super.onStart()
        if (!PlayerEngine.listeners.contains(stateListener)) {
            PlayerEngine.listeners.add(stateListener)
        }
    }

    override fun onStop() {
        PlayerEngine.listeners.remove(stateListener)
        super.onStop()
    }

    override fun onDestroy() {
        browser?.disconnect()
        browser = null
        super.onDestroy()
    }
}
