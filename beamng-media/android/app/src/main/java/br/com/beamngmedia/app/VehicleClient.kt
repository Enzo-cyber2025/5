package br.com.beamngmedia.app

import java.net.HttpURLConnection
import java.net.URL
import org.json.JSONArray
import org.json.JSONObject

/** Estado do veículo no BeamNG — informado ao Android Auto (velocidade!). */
data class VehicleState(
    val speedKmh: Float = 0f,
    val x: Float = 0f,
    val y: Float = 0f,
    val z: Float = 0f,
    val heading: Float = 0f,
    val mapName: String = "BeamNG",
    val trail: List<Pair<Float, Float>> = emptyList(),
    val updatedAt: Long = 0
)

/**
 * Cliente do endpoint /api/vehicle do bridge: velocidade, posição e trajeto
 * vêm do mod do BeamNG (streams + engineLua) e alimentam o mapa do app de
 * navegação — no Android Auto e no modo standalone.
 */
object VehicleClient {
    var state: VehicleState = VehicleState()
        private set

    private val listeners = mutableListOf<(VehicleState) -> Unit>()
    @Volatile private var running = false
    private var thread: Thread? = null

    fun addListener(listener: (VehicleState) -> Unit) {
        synchronized(listeners) { listeners.add(listener) }
    }

    fun removeListener(listener: (VehicleState) -> Unit) {
        synchronized(listeners) { listeners.remove(listener) }
    }

    fun start(intervalMs: Long = 500) {
        if (running) return
        running = true
        thread = Thread {
            while (running) {
                fetch()
                try { Thread.sleep(intervalMs) } catch (e: InterruptedException) { break }
            }
        }.apply { isDaemon = true; name = "beamng-vehicle"; start() }
    }

    fun stop() {
        running = false
        thread?.interrupt()
        thread = null
    }

    private fun fetch() {
        try {
            val conn = URL("${BridgeClient.BASE}/api/vehicle").openConnection() as HttpURLConnection
            conn.connectTimeout = 1200
            conn.readTimeout = 1500
            val text = conn.inputStream.bufferedReader(Charsets.UTF_8).use { it.readText() }
            conn.disconnect()
            val o = JSONObject(text)
            val trail = mutableListOf<Pair<Float, Float>>()
            val arr: JSONArray? = o.optJSONArray("trail")
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val p = arr.getJSONArray(i)
                    if (p.length() >= 2) {
                        trail.add(p.getDouble(0).toFloat() to p.getDouble(1).toFloat())
                    }
                }
            }
            state = VehicleState(
                speedKmh = o.optDouble("speedKmh", 0.0).toFloat(),
                x = o.optDouble("x", 0.0).toFloat(),
                y = o.optDouble("y", 0.0).toFloat(),
                z = o.optDouble("z", 0.0).toFloat(),
                heading = o.optDouble("heading", 0.0).toFloat(),
                mapName = o.optString("mapName", "BeamNG").ifEmpty { "BeamNG" },
                trail = trail,
                updatedAt = o.optLong("updatedAt", 0)
            )
            val snapshot = state
            val current = synchronized(listeners) { listeners.toList() }
            current.forEach { it(snapshot) }
        } catch (e: Exception) {
            // bridge offline — mantém o último estado
        }
    }
}
