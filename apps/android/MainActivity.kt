// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.app.AlertDialog
import android.content.Intent
import android.os.Bundle
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.ProgressBar
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Host activity: Vulkan GS surface + touch controls overlay + in-game menu.
 *
 * Boot flow (everything the user needs to SEE is on screen):
 *   1. the status overlay appears immediately (project install / disc merge
 *      progress with a progress bar - first launch merges the split disc
 *      parts back into filesDir/disc/game.iso, verifying each part)
 *   2. once the disc is ready the runtime boots: the EE executes the
 *      recompiled blocks on its native thread, the fallback interpreter
 *      handles the rest, the GS surface renders through the 1x-4x upscaler
 *      with MSAA AA
 *   3. the overlay collapses into a one-line HUD (volume, native/fallback
 *      block split) so failures are never an invisible black screen
 */
class MainActivity : AppCompatActivity() {
    private var menuVisible = false
    private lateinit var btnMenu_: Button
    private lateinit var btnSettings_: Button
    private lateinit var btnStats_: Button
    private lateinit var statusText_: TextView
    private lateinit var statusDetail_: TextView
    private lateinit var statusSpin_: ProgressBar
    private lateinit var hud_: TextView

    private val renderRun_ = AtomicBoolean(false)
    private var renderThread_: Thread? = null
    @Volatile private var hudBase_: String = ""
    private var frames_ = 0L
    private var fps_ = 0.0

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_main)
        title = getString(R.string.app_name)

        statusText_ = findViewById(R.id.status_text)
        statusDetail_ = findViewById(R.id.status_detail)
        statusSpin_ = findViewById(R.id.status_spin)
        hud_ = findViewById(R.id.hud)

        val pad = findViewById<TouchControlsView>(R.id.touch_pad)
        pad.onInput = { bits, lx, ly, rx, ry ->
            try { HybridBridge.nativeInput(bits, lx, ly, rx, ry) }
            catch (t: Throwable) { nativeFail(t) }
        }

        btnMenu_ = findViewById(R.id.btnMenu)
        btnSettings_ = findViewById(R.id.btnSettings)
        btnStats_ = findViewById(R.id.btnStats)
        btnMenu_.setOnClickListener { toggleMenu() }
        btnSettings_.setOnClickListener {
            startActivity(Intent(this, SettingsActivity::class.java))
        }
        btnStats_.setOnClickListener { showStats() }

        val gs = findViewById<SurfaceView>(R.id.gs_surface)
        gs.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                try { HybridBridge.nativeSetSurface(holder.surface) }
                catch (t: Throwable) { nativeFail(t) }
                startRender(gs)
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int,
                                        width: Int, height: Int) {}

            override fun surfaceDestroyed(holder: SurfaceHolder) {
                stopRender()
                try { HybridBridge.nativeSurfaceDestroyed() }
                catch (t: Throwable) { /* process is dying anyway */ }
            }
        })

        // install + boot on a worker thread: a 1+ GiB disc merge must never
        // block (nor ANR) the UI thread; progress is posted to the overlay
        Thread { installAndBoot() }.start()
    }

    // ---------------------------------------------------------- install ----
    private fun installAndBoot() {
        post(getString(R.string.status_installing), "", 0.02)
        val project = try {
            ProjectInstaller.install(this) { stage, frac ->
                post(stage, "", frac.coerceIn(0.0, 1.0))
            }
        } catch (e: Exception) {
            post(getString(R.string.status_failed, e.message ?: "?"), "", 0.0)
            return
        }
        if (project == null) {
            post(getString(R.string.status_noproject), "", 0.0)
            return
        }
        if (project.volumeId.isNotEmpty())
            runOnUiThread { title = "${getString(R.string.app_name)} - ${project.volumeId}" }

        // disc goes in BEFORE boot: the fallback core needs it for CDVD,
        // IOP modules and streamed assets
        var discOk = true
        project.discPath?.let { path ->
            try {
                if (!HybridBridge.nativeInstallDisc(path)) {
                    discOk = false
                    post(getString(R.string.status_discfail, path), "", 0.0)
                }
            } catch (e: Exception) {
                discOk = false
                post(getString(R.string.status_discfail, e.message ?: path), "", 0.0)
            }
        }

        // renderer settings from the shared prefs
        val prefs = getSharedPreferences("pn_render", MODE_PRIVATE)
        runOnUiThread {
            try {
                HybridBridge.applySettings(
                    prefs.getInt(SettingsActivity.KEY_SCALE, 2),
                    prefs.getInt(SettingsActivity.KEY_MSAA, 1))
            } catch (t: Throwable) { nativeFail(t) }
        }

        // boot the hybrid runtime (dispatcher + fallback core)
        try { HybridBridge.nativeInit() }
        catch (e: Exception) {
            post(getString(R.string.status_bootfail, e.message ?: "?"), "", 0.0)
            return
        }
        val hudLine = getString(R.string.hud_fmt,
            project.nativeBlocks, project.fallbackBlocks,
            project.nativeInstrPct / 100.0) +
            (if (project.volumeId.isNotEmpty()) "  '" + project.volumeId + "'" else "") +
            (if (!discOk) "\n" + getString(R.string.hud_nodisc) else "") +
            // surface the installer's note (e.g. WHERE to push a disc that
            // was too large for APK assets, or why the disc is missing)
            (if (project.discPath == null && project.bootNote.isNotEmpty())
                "\n" + project.bootNote else "")
        hudBase_ = hudLine
        post(getString(R.string.status_running), hudLine, 1.0)
    }

    // ----------------------------------------------------------- render ----
    private fun startRender(gs: SurfaceView) {
        if (renderRun_.getAndSet(true)) return
        renderThread_ = Thread {
            val t0 = System.currentTimeMillis()
            while (renderRun_.get()) {
                if (gs.holder.surface.isValid) {
                    try { HybridBridge.nativeRenderFrame() }
                    catch (t: Throwable) { nativeFail(t); break }
                    frames_++
                    val now = System.currentTimeMillis()
                    if (now - t0 >= 1000) {
                        fps_ = frames_ * 1000.0 / (now - t0)
                        frames_ = 0
                        val base = hudBase_
                        if (!isFinishing && base.isNotEmpty())
                            runOnUiThread {
                                if (renderRun_.get())
                                    hud_.text = base + String.format("  %.1f fps", fps_)
                            }
                    }
                }
                try { Thread.sleep(15) } catch (e: InterruptedException) { break }
            }
        }
        renderThread_.start()
    }

    private fun stopRender() {
        renderRun_.set(false)
        try { renderThread_?.join(3000) } catch (e: InterruptedException) {}
        renderThread_ = null
    }

    // ----------------------------------------------------------- status ----
    private fun post(main: String, detail: String, frac: Double) {
        if (isFinishing) return
        runOnUiThread {
            statusText_.text = main
            statusDetail_.text = detail
            statusSpin_.progress = (frac * 100.0).toInt()
            val show = frac > 0.0 && frac < 1.0
            statusSpin_.visibility = if (show) View.VISIBLE else View.INVISIBLE
        }
    }

    private fun nativeFail(t: Throwable) {
        post(getString(R.string.status_native, t.message ?: t.toString()), "", 0.0)
    }

    // ------------------------------------------------------------- menu ----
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
        val s = try { HybridBridge.nativeStats() }
                catch (t: Throwable) { nativeFail(t); return }
        AlertDialog.Builder(this)
            .setTitle(R.string.stats_title)
            .setMessage(getString(R.string.stats_fmt,
                                  s[0], s[1], s[2], s[3],
                                  String.format("%08x", s[4])))
            .setPositiveButton(android.R.string.ok, null)
            .show()
    }

    override fun onResume() {
        super.onResume()
        val prefs = getSharedPreferences("pn_render", MODE_PRIVATE)
        try {
            HybridBridge.applySettings(
                prefs.getInt(SettingsActivity.KEY_SCALE, 2),
                prefs.getInt(SettingsActivity.KEY_MSAA, 1))
        } catch (t: Throwable) { /* native lib may not be up yet */ }
    }

    override fun onDestroy() {
        stopRender()
        super.onDestroy()
    }
}
