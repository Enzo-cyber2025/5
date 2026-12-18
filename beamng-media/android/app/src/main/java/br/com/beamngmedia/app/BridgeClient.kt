package br.com.beamngmedia.app

import java.io.BufferedReader
import java.io.InputStreamReader
import java.io.OutputStreamWriter
import java.net.HttpURLConnection
import java.net.URL
import org.json.JSONArray
import org.json.JSONObject

/**
 * Cliente REST do bridge (software de apoio no PC).
 * O túnel `adb reverse tcp:8377 tcp:8377` faz 127.0.0.1 neste aparelho
 * apontar para o bridge rodando no host — o mesmo endereço que o mod do
 * BeamNG usa, garantindo que os dois lados falem com o mesmo servidor.
 */
object BridgeClient {
    const val BASE = "http://127.0.0.1:8377"
    private const val CONNECT_TIMEOUT_MS = 1500
    private const val READ_TIMEOUT_MS = 2500

    fun getState(): JSONObject? = request("GET", "/api/state", null)

    fun getCommands(afterId: Long): List<JSONObject> {
        val obj = request("GET", "/api/commands?after=$afterId", null) ?: return emptyList()
        val arr = obj.optJSONArray("commands") ?: JSONArray()
        return (0 until arr.length()).map { arr.getJSONObject(it) }
    }

    fun postEvent(payload: JSONObject): Boolean =
        request("POST", "/api/events", payload) != null

    fun postCommand(action: String, args: JSONObject = JSONObject()): JSONObject? {
        val body = JSONObject().put("action", action).put("args", args)
        return request("POST", "/api/command", body)
    }

    private fun request(method: String, path: String, body: JSONObject?): JSONObject? {
        return try {
            val conn = URL(BASE + path).openConnection() as HttpURLConnection
            conn.requestMethod = method
            conn.connectTimeout = CONNECT_TIMEOUT_MS
            conn.readTimeout = READ_TIMEOUT_MS
            if (body != null) {
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json")
                OutputStreamWriter(conn.outputStream, Charsets.UTF_8).use { it.write(body.toString()) }
            }
            val code = conn.responseCode
            if (code !in 200..299) { conn.disconnect(); return null }
            val text = conn.inputStream.bufferedReader(Charsets.UTF_8).use(BufferedReader::readText)
            conn.disconnect()
            JSONObject(text)
        } catch (e: Exception) {
            null
        }
    }

    fun devicePayload(): JSONObject =
        JSONObject()
            .put("connected", true)
            .put("serial", "emulator-media")
            .put("model", android.os.Build.MODEL)
            .put("apiLevel", android.os.Build.VERSION.SDK_INT)
            .put("name", "Emulador ${android.os.Build.MODEL} (Android ${android.os.Build.VERSION.SDK_INT}, 4 GB)")

    fun playerPayload(state: PlayerState): JSONObject =
        JSONObject()
            .put("playing", state.playing)
            .put("title", state.title)
            .put("artist", state.artist)
            .put("trackId", state.trackId ?: JSONObject.NULL)
            .put("positionMs", state.positionMs)
            .put("durationMs", state.durationMs)
            .put("volume", state.volume)

    fun tracksPayload(tracks: List<Track>): JSONObject {
        val arr = JSONArray()
        tracks.forEach { t ->
            arr.put(
                JSONObject()
                    .put("id", t.id)
                    .put("title", t.title)
                    .put("artist", t.artist)
                    .put("durationMs", t.durationMs)
            )
        }
        return JSONObject().put("type", "tracks").put("tracks", arr)
    }
}
