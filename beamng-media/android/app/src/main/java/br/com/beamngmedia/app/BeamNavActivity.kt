package br.com.beamngmedia.app

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.os.Bundle
import android.view.View

/**
 * Modo standalone do "Waze do BeamNG" — o mesmo mapa/velocidade do Android
 * Auto, rodando direto no celular (sem precisar do head unit).
 */
class BeamNavActivity : Activity() {

    private lateinit var mapView: BeamMapView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        mapView = BeamMapView(this)
        setContentView(mapView)
        VehicleClient.addListener(mapView.listener)
        VehicleClient.start()
    }

    override fun onDestroy() {
        VehicleClient.removeListener(mapView.listener)
        VehicleClient.stop()
        super.onDestroy()
    }
}

class BeamMapView(context: Context) : View(context) {

    private var state = VehicleState()

    val listener: (VehicleState) -> Unit = { v ->
        state = v
        postInvalidate()
    }

    override fun onDraw(canvas: Canvas) {
        BeamNavRenderer.draw(canvas, width.toFloat(), height.toFloat(), state)
    }
}
