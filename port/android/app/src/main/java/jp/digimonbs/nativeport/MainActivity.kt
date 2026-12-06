package jp.digimonbs.nativeport

import android.app.NativeActivity
import android.os.Bundle
import android.util.Log
import android.view.ViewGroup
import android.widget.FrameLayout

/**
 * Hosts the native game (NativeActivity loop in C++) and layers a virtual
 * keypad on top. Button bits are pushed into native code via JNI and merged
 * into the HAL input poll each frame.
 */
class MainActivity : NativeActivity() {

    external fun nativeSetButtons(bits: Int)

    private var overlay: DpadOverlay? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        overlay = DpadOverlay(this) { bits -> nativeSetButtons(bits) }
        val decor = window.decorView
        Log.i("dbs", "decor=${decor.javaClass.name}")
        (decor as? ViewGroup)?.addView(
            overlay,
            FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
        )
    }

    companion object {
        init {
            System.loadLibrary("game")
        }
    }
}
