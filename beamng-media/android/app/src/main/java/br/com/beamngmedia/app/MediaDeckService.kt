package br.com.beamngmedia.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Intent
import android.media.AudioManager
import android.media.browse.MediaBrowser
import android.media.session.MediaSession
import android.media.session.PlaybackState
import android.os.Build
import android.os.IBinder
import android.service.media.MediaBrowserService
import kotlin.concurrent.thread

/**
 * Serviço de mídia exposto ao Android Auto.
 *
 * O Android Auto (app real do Google) procura serviços que respondem a
 * `android.media.browse.MediaBrowserService` e lista seus filhos como faixas
 * tocáveis no head unit do carro — ou no Desktop Head Unit do Google rodando
 * no PC. O mesmo serviço mantém a notificação de reprodução e o polling do
 * bridge (comandos vindos do mod do BeamNG chegam por aqui).
 */
class MediaDeckService : MediaBrowserService() {

    companion object {
        const val ACTION_PLAY = "br.com.beamngmedia.app.PLAY"
        const val ACTION_PAUSE = "br.com.beamngmedia.app.PAUSE"
        const val ACTION_NEXT = "br.com.beamngmedia.app.NEXT"
        const val ACTION_PREV = "br.com.beamngmedia.app.PREV"
        const val CHANNEL_ID = "mediadeck_playback"
        const val NOTIF_ID = 42

        @Volatile
        var running = false
            private set

        fun setRunning(v: Boolean) { running = v }
    }

    private lateinit var session: MediaSession
    private var poller: Thread? = null
    @Volatile private var lastCommandId = 0L
    @Volatile private var stopPoller = false

    override fun onCreate() {
        super.onCreate()
        setRunning(true)

        session = MediaSession(this, "MediaDeck")
        setSessionToken(session.sessionToken)
        session.setFlags(
            MediaSession.FLAG_HANDLES_MEDIA_BUTTONS or
                MediaSession.FLAG_HANDLES_TRANSPORT_CONTROLS
        )
        session.setPlaybackState(currentPlaybackState())
        session.setMetadata(currentMetadata())

        session.setSessionCallback(object : MediaSession.Callback() {
            override fun onPlay() = PlayerEngine.play(this@MediaDeckService)
            override fun onPause() = PlayerEngine.pause()
            override fun onStop() = PlayerEngine.stop()
            override fun onSkipToNext() = PlayerEngine.next(this@MediaDeckService)
            override fun onSkipToPrevious() = PlayerEngine.previous(this@MediaDeckService)
            override fun onSeekTo(pos: Long) = PlayerEngine.seek(pos)
            override fun onPlayFromMediaId(mediaId: String, extras: android.os.Bundle?) =
                PlayerEngine.select(this@MediaDeckService, mediaId)
            override fun onSetVolumeTo(volume: Int, extras: android.os.Bundle?) =
                PlayerEngine.setVolume(volume)
        })

        PlayerEngine.load(applicationContext)
        PlayerEngine.listeners.add(::onPlayerChanged)
        startForeground(NOTIF_ID, buildNotification())
        startPolling()
    }

    private fun onPlayerChanged(state: PlayerState) {
        session.setPlaybackState(currentPlaybackState())
        session.setMetadata(currentMetadata())
        val nm = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        nm.notify(NOTIF_ID, buildNotification())
    }

    private fun currentPlaybackState(): PlaybackState {
        val s = PlayerEngine.state
        val actions = PlaybackState.ACTION_PLAY or PlaybackState.ACTION_PAUSE or
            PlaybackState.ACTION_PLAY_PAUSE or PlaybackState.ACTION_SKIP_TO_NEXT or
            PlaybackState.ACTION_SKIP_TO_PREVIOUS or PlaybackState.ACTION_SEEK_TO or
            PlaybackState.ACTION_STOP
        val state = if (s.playing) PlaybackState.STATE_PLAYING else PlaybackState.STATE_PAUSED
        return PlaybackState.Builder()
            .setActions(actions)
            .setState(state, s.positionMs, if (s.playing) 1f else 0f)
            .build()
    }

    private fun currentMetadata(): android.media.MediaMetadata {
        val s = PlayerEngine.state
        return android.media.MediaMetadata.Builder()
            .putString(android.media.MediaMetadata.METADATA_KEY_TITLE, s.title)
            .putString(android.media.MediaMetadata.METADATA_KEY_ARTIST, s.artist)
            .putLong(android.media.MediaMetadata.METADATA_KEY_DURATION, s.durationMs)
            .build()
    }

    private fun buildNotification(): Notification {
        if (Build.VERSION.SDK_INT >= 26) {
            val nm = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
            if (nm.getNotificationChannel(CHANNEL_ID) == null) {
                nm.createNotificationChannel(
                    NotificationChannel(
                        CHANNEL_ID,
                        getString(R.string.notification_channel),
                        NotificationManager.IMPORTANCE_LOW
                    )
                )
            }
        }
        val s = PlayerEngine.state
        val open = PendingIntent.getActivity(
            this, 0,
            Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        fun actionIntent(action: String, req: Int): PendingIntent =
            PendingIntent.getService(
                this, req,
                Intent(this, MediaDeckService::class.java).setAction(action),
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
            )

        val builder = if (Build.VERSION.SDK_INT >= 26) {
            Notification.Builder(this, CHANNEL_ID)
        } else {
            @Suppress("DEPRECATION") Notification.Builder(this)
        }
        return builder
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setContentTitle(s.title.ifEmpty { getString(R.string.notification_title) })
            .setContentText(s.artist)
            .setContentIntent(open)
            .setOngoing(s.playing)
            .addAction(
                Notification.Action.Builder(
                    android.R.drawable.ic_media_play,
                    getString(R.string.btn_prev),
                    actionIntent(ACTION_PREV, 1)
                ).build()
            )
            .addAction(
                Notification.Action.Builder(
                    android.R.drawable.ic_media_play,
                    if (s.playing) getString(R.string.btn_pause) else getString(R.string.btn_play),
                    actionIntent(if (s.playing) ACTION_PAUSE else ACTION_PLAY, 2)
                ).build()
            )
            .addAction(
                Notification.Action.Builder(
                    android.R.drawable.ic_media_play,
                    getString(R.string.btn_next),
                    actionIntent(ACTION_NEXT, 3)
                ).build()
            )
            .build()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_PLAY -> PlayerEngine.play(this)
            ACTION_PAUSE -> PlayerEngine.pause()
            ACTION_NEXT -> PlayerEngine.next(this)
            ACTION_PREV -> PlayerEngine.previous(this)
        }
        return START_STICKY
    }

    // ---- polling do bridge: comandos do mod BeamNG chegam por aqui ----
    private fun startPolling() {
        poller = thread(name = "mediadeck-bridge") {
            var lastReport = 0L
            while (!stopPoller) {
                try {
                    val commands = BridgeClient.getCommands(lastCommandId)
                    commands.forEach { cmd ->
                        lastCommandId = cmd.optLong("id", lastCommandId)
                        runOnUiThread {
                            when (cmd.optString("action")) {
                                "play" -> PlayerEngine.play(this)
                                "pause" -> PlayerEngine.pause()
                                "toggle" -> PlayerEngine.toggle(this)
                                "stop" -> PlayerEngine.stop()
                                "next" -> PlayerEngine.next(this)
                                "previous" -> PlayerEngine.previous(this)
                                "seek" -> PlayerEngine.seek(
                                    cmd.optJSONObject("args")?.optLong("positionMs") ?: 0
                                )
                                "select" -> cmd.optJSONObject("args")?.optString("trackId")
                                    ?.let { PlayerEngine.select(this, it) }
                                "volume" -> PlayerEngine.setVolume(
                                    cmd.optJSONObject("args")?.optInt("volume") ?: 80
                                )
                            }
                        }
                    }
                    val now = System.currentTimeMillis()
                    if (now - lastReport > 1200) {
                        lastReport = now
                        BridgeClient.postEvent(
                            BridgeClient.devicePayload().put("type", "device")
                        )
                        BridgeClient.postEvent(
                            JSONObjectWrapper.player(BridgeClient.playerPayload(PlayerEngine.state))
                        )
                    }
                } catch (e: Exception) {
                    // bridge offline — segue tentando
                }
                try { Thread.sleep(500) } catch (e: InterruptedException) { break }
            }
        }
    }

    /** Envolvimento para manter o payload com o campo `type` obrigatório. */
    private object JSONObjectWrapper {
        fun player(payload: org.json.JSONObject): org.json.JSONObject {
            payload.put("type", "player")
            return payload
        }
    }

    override fun onGetRoot(
        clientId: String,
        callingPackage: String,
        rootHints: android.os.Bundle?
    ): BrowserRoot {
        // Aberto a qualquer cliente: o Android Auto roda no mesmo aparelho
        // (emulador) ou se conecta via DHU/USB com o mesmo pacote do sistema.
        return BrowserRoot("root", null)
    }

    override fun onLoadChildren(
        parentId: String,
        result: Result<MutableList<MediaBrowser.MediaItem>>
    ) {
        val items = PlayerEngine.tracks.map { t ->
            val desc = android.media.MediaDescription.Builder()
                .setMediaId(t.id)
                .setTitle(t.title)
                .setSubtitle(t.artist)
                .build()
            MediaBrowser.MediaItem(
                desc,
                MediaBrowser.MediaItem.FLAG_PLAYABLE or MediaBrowser.MediaItem.FLAG_BROWSABLE
            )
        }.toMutableList()
        result.sendResult(items)
    }

    private fun runOnUiThread(block: () -> Unit) {
        android.os.Handler(mainLooper).post { block() }
    }

    override fun onDestroy() {
        stopPoller = true
        poller?.interrupt()
        PlayerEngine.listeners.remove(::onPlayerChanged)
        session.release()
        setRunning(false)
        super.onDestroy()
    }
}
