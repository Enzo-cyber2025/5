package br.com.beamngmedia.app

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import kotlin.math.cos
import kotlin.math.sin

/**
 * Renderizador do "Waze do BeamNG": mapa top-down com o trajeto real do
 * veículo no mundo do BeamNG (breadcrumb enviado pelo mod), o carro no centro
 * e o HUD de velocidade — a mesma velocidade que é informada ao Android Auto.
 */
object BeamNavRenderer {

    private const val BG = "#0D1117"
    private const val GRID = "#161B22"
    private const val GRID_LINE = "#1B2430"
    private const val TRAIL = "#1F6FEB"
    private const val CAR = "#F0F6FC"
    private const val SPEED = "#58A6FF"
    private const val MUTED = "#8B949E"
    private const val ACCENT = "#A371F7"

    /** Escala do mapa em pixels por metro do mundo do BeamNG. */
    private const val SCALE = 0.11f

    fun draw(canvas: Canvas, w: Float, h: Float, v: VehicleState) {
        if (w <= 0f || h <= 0f) return
        canvas.drawColor(Color.parseColor(BG))

        val cx = w / 2f
        val cy = h / 2f

        // Grade sutil de "ruas" (o terreno real do BeamNG vem no trajeto).
        val grid = Paint().apply {
            color = Color.parseColor(GRID_LINE)
            strokeWidth = 2f
            isAntiAlias = true
        }
        val step = 110f
        var gx = cx % step
        while (gx < w) {
            canvas.drawLine(gx, 0f, gx, h, grid)
            gx += step
        }
        var gy = cy % step
        while (gy < h) {
            canvas.drawLine(0f, gy, w, gy, grid)
            gy += step
        }

        // Trajeto percorrido no BeamNG — a "estrada" do mapa.
        if (v.trail.size >= 2) {
            val glow = Paint().apply {
                color = Color.parseColor(TRAIL)
                strokeWidth = 22f
                strokeCap = Paint.Cap.ROUND
                strokeJoin = Paint.Join.ROUND
                isAntiAlias = true
                alpha = 90
            }
            val road = Paint().apply {
                color = Color.parseColor(TRAIL)
                strokeWidth = 13f
                strokeCap = Paint.Cap.ROUND
                strokeJoin = Paint.Join.ROUND
                isAntiAlias = true
            }
            val path = Path()
            v.trail.forEachIndexed { i, p ->
                val px = cx + (p.first - v.x) * SCALE
                val py = cy - (p.second - v.y) * SCALE
                if (i == 0) path.moveTo(px, py) else path.lineTo(px, py)
            }
            canvas.drawPath(path, glow)
            canvas.drawPath(path, road)
        }

        // Bússola / escala
        val scalePaint = Paint().apply {
            color = Color.parseColor(MUTED)
            textSize = h * 0.038f
            isAntiAlias = true
        }
        canvas.drawText("100 m", w - 110f, h - 28f, scalePaint)
        val barPaint = Paint().apply {
            color = Color.parseColor(MUTED)
            strokeWidth = 3f
        }
        canvas.drawLine(w - 110f, h - 44f, w - 30f, h - 44f, barPaint)

        // Carro no centro, rotacionado pelo heading do BeamNG.
        canvas.save()
        canvas.rotate(v.heading, cx, cy)
        val carPaint = Paint().apply {
            color = Color.parseColor(CAR)
            isAntiAlias = true
        }
        val carPath = Path().apply {
            moveTo(cx, cy - 24f)
            lineTo(cx + 16f, cy + 17f)
           .lineTo(cx, cy + 8f)
            lineTo(cx - 16f, cy + 17f)
            close()
        }
        canvas.drawPath(carPath, carPaint)
        val halo = Paint().apply {
            color = Color.parseColor(ACCENT)
            style = Paint.Style.STROKE
            strokeWidth = 4f
            isAntiAlias = true
        }
        canvas.drawCircle(cx, cy, 30f, halo)
        canvas.restore()

        // HUD de velocidade — a velocidade informada ao Android Auto.
        val speedText = "%.0f".format(v.speedKmh.toDouble())
        val speedPaint = Paint().apply {
            color = Color.parseColor(SPEED)
            textSize = h * 0.15f
            isAntiAlias = true
            isFakeBoldText = true
            textAlign = Paint.Align.LEFT
        }
        val unitPaint = Paint().apply {
            color = Color.parseColor(MUTED)
            textSize = h * 0.05f
            isAntiAlias = true
        }
        canvas.drawText(speedText, 26f, h - 40f, speedPaint)
        val speedW = speedPaint.measureText(speedText)
        canvas.drawText("km/h", 34f + speedW, h - 40f, unitPaint)

        // Nome do mapa do BeamNG.
        val mapPaint = Paint().apply {
            color = Color.parseColor(MUTED)
            textSize = h * 0.048f
            isAntiAlias = true
        }
        canvas.drawText("BeamNG · ${v.mapName}", 26f, 46f, mapPaint)

        // Indicador de conexão com o jogo.
        val dotPaint = Paint().apply {
            color = if (v.updatedAt > 0 &&
                System.currentTimeMillis() - v.updatedAt < 4000
            ) Color.parseColor("#3FB950") else Color.parseColor("#6E7681")
            isAntiAlias = true
        }
        canvas.drawCircle(w - 34f, 36f, 9f, dotPaint)
    }
}
