package br.com.beamngmedia.app

import android.content.Intent
import android.graphics.Rect
import androidx.car.app.CarAppService
import androidx.car.app.CarContext
import androidx.car.app.Session
import androidx.car.app.Screen
import androidx.car.app.AppManager
import androidx.car.app.SurfaceCallback
import androidx.car.app.SurfaceContainer
import androidx.car.app.model.Action
import androidx.car.app.model.ActionStrip
import androidx.car.app.model.Template
import androidx.car.app.navigation.model.NavigationTemplate

/**
 * App de navegação do Android Auto — o "Waze do BeamNG".
 *
 * Publica um CarAppService na categoria NAVIGATION; o Android Auto (app real
 * do Google, no celular ou no emulador) o lista como app de navegação e
 * reserva a superfície do mapa, que desenhamos com:
 *   • o trajeto real do veículo no mundo do BeamNG (breadcrumb do mod),
 *   • o carro rotacionado pelo heading,
 *   • o HUD de VELOCIDADE — a mesma que o mod informa via bridge.
 */
class BeamNavCarAppService : CarAppService() {
    override fun onCreateSession(): Session = BeamNavSession()
}

class BeamNavSession : Session() {
    override fun onCreateScreen(intent: Intent): Screen = BeamNavScreen(carContext)
}

class BeamNavScreen(carContext: CarContext) : Screen(carContext) {

    private val appManager = carContext.getCarService(AppManager::class.java)
    private var lastContainer: SurfaceContainer? = null
    @Volatile private var lastDraw = 0L

    private val vehicleListener: (VehicleState) -> Unit = { redraw(throttleMs = 400) }

    init {
        VehicleClient.addListener(vehicleListener)
        VehicleClient.start()
        appManager.setSurfaceCallback(object : SurfaceCallback {
            override fun onSurfaceAvailable(surfaceContainer: SurfaceContainer) {
                lastContainer = surfaceContainer
                redraw(force = true)
            }
            override fun onVisibleAreaChanged(visibleArea: Rect) {
                redraw(force = true)
            }
            override fun onStableAreaChanged(stableArea: Rect) {
                redraw(force = true)
            }
            override fun onSurfaceDestroyed(surfaceContainer: SurfaceContainer) {
                if (lastContainer === surfaceContainer) lastContainer = null
            }
        })
    }

    private fun redraw(force: Boolean = false, throttleMs: Long = 0) {
        val now = System.currentTimeMillis()
        if (!force && now - lastDraw < throttleMs) return
        lastDraw = now
        val container = lastContainer ?: return
        val surface = container.surface ?: return
        val w = container.width.toFloat()
        val h = container.height.toFloat()
        if (w <= 0f || h <= 0f) return
        try {
            val canvas = surface.lockCanvas(null) ?: return
            BeamNavRenderer.draw(canvas, w, h, VehicleClient.state)
            surface.unlockCanvasAndPost(canvas)
        } catch (e: Exception) {
            // superfície ocupada/destruída — tenta na próxima atualização
        }
    }

    override fun onGetTemplate(): Template =
        NavigationTemplate.Builder()
            .setActionStrip(
                ActionStrip.Builder()
                    .addAction(Action.APP_ICON)
                    .build()
            )
            .build()
}
