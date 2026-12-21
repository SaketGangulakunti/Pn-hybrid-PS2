// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.os.Bundle
import android.preference.PreferenceManager
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import androidx.appcompat.app.AppCompatActivity
import android.widget.Button

/**
 * Host activity: Vulkan GS surface + touch controls overlay + in-game menu.
 *
 * The native runtime embeds the recompiled EE blocks and the fallback core;
 * the GS surface renders through the 1x-4x upscaler with MSAA AA.
 */
class MainActivity : AppCompatActivity() {
    private var menuVisible = false
    private lateinit var btnMenu_: Button
    private lateinit var btnSettings_: Button
    private lateinit var btnStats_: Button

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_main)
        title = getString(R.string.app_name)

        val prefs = PreferenceManager.getDefaultSharedPreferences(this)
        val scale = prefs.getInt(SettingsActivity.KEY_SCALE, 2)
        val msaa = prefs.getInt(SettingsActivity.KEY_MSAA, 1)

        // install the packaged project (manifest + disc) and boot the runtime
        val project = ProjectInstaller.install(this, File(filesDir, "project"))
        HybridBridge.nativeInit()
        project?.discPath?.let {
            if (!HybridBridge.nativeInstallDisc(it)) {
                android.util.Log.w("pnhybrid", "disc install failed: $it")
            }
        }
        HybridBridge.applySettings(scale, msaa)
        if (project != null && project.volumeId.isNotEmpty()) {
            title = "${getString(R.string.app_name)} - ${project.volumeId}"
        }

        val gs = findViewById<SurfaceView>(R.id.gs_surface)
        gs.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                HybridBridge.nativeSetSurface(holder.surface)
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int,
                                        width: Int, height: Int) {}

            override fun surfaceDestroyed(holder: SurfaceHolder) {
                HybridBridge.nativeSurfaceDestroyed()
            }
        })

        // render loop on the UI thread (template; move to a render thread
        // when integrating the Play! GS adapter for full-speed output)
        val renderTick = object : Runnable {
            override fun run() {
                if (gs.holder.surface.isValid) HybridBridge.nativeRenderFrame()
                if (gs.isAttachedToWindow) gs.postDelayed(this, 16)
            }
        }
        gs.post(renderTick)

        val pad = findViewById<TouchControlsView>(R.id.touch_pad)
        pad.onInput = { bits, lx, ly, rx, ry ->
            HybridBridge.nativeInput(bits, lx, ly, rx, ry)
        }

        btnMenu_ = findViewById(R.id.btnMenu)
        btnSettings_ = findViewById(R.id.btnSettings)
        btnStats_ = findViewById(R.id.btnStats)
        btnMenu_.setOnClickListener { toggleMenu() }
        btnSettings_.setOnClickListener {
            startActivity(android.content.Intent(this, SettingsActivity::class.java))
        }
        btnStats_.setOnClickListener { showStats() }
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        // immersive full-screen for gamepad space
        if (hasFocus) {
            window.decorView.systemUiVisibility =
                (View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        or View.SYSTEM_UI_FLAG_FULLSCREEN
                        or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION)
        }
    }

    private fun toggleMenu() {
        menuVisible = !menuVisible
        val visibility = if (menuVisible) View.VISIBLE else View.GONE
        btnSettings_.visibility = visibility
        btnStats_.visibility = visibility
    }

    private fun showStats() {
        val s = HybridBridge.nativeStats()
        android.app.AlertDialog.Builder(this)
            .setTitle(R.string.stats_title)
            .setMessage(getString(R.string.stats_fmt,
                                  s[0], s[1], s[3], String.format("%08x", s[4])))
            .setPositiveButton(android.R.string.ok, null)
            .show()
    }

    override fun onResume() {
        super.onResume()
        val prefs = PreferenceManager.getDefaultSharedPreferences(this)
        HybridBridge.applySettings(
            prefs.getInt(SettingsActivity.KEY_SCALE, 2),
            prefs.getInt(SettingsActivity.KEY_MSAA, 1))
    }
}
