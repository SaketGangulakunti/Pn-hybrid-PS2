// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.content.SharedPreferences
import android.os.Bundle
import android.widget.ArrayAdapter
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity

/**
 * Render settings: internal-resolution upscaler (1x-4x) and MSAA
 * antialiasing (off / 2x / 4x), persisted in the shared "pn_render"
 * preferences (the same store MainActivity reads at boot/resume).
 */
class SettingsActivity : AppCompatActivity() {
    private lateinit var prefs: SharedPreferences

    companion object {
        const val KEY_SCALE = "render_scale"
        const val KEY_MSAA = "render_msaa"
        const val SCALE_MAX = 4
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        prefs = getSharedPreferences("pn_render", MODE_PRIVATE)
        setTitle(R.string.settings_title)

        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        val pad = (resources.displayMetrics.density * 16).toInt()
        root.setPadding(pad, pad, pad, pad)
        root.setBackgroundColor(0xFF101418.toInt())

        fun label(res: Int): TextView = TextView(this).apply {
            text = getString(res)
            setTextColor(0xFFE8E8E8.toInt())
            textSize = 16f
        }

        // ---- upscaler slider (1x..4x) ----
        root.addView(label(R.string.scale_label))
        val scaleValue = TextView(this).apply {
            setTextColor(0xFF31C48D.toInt())
            textSize = 18f
        }
        val slider = SeekBar(this)
        slider.max = SCALE_MAX - 1
        slider.progress = prefs.getInt(KEY_SCALE, 2) - 1
        scaleValue.text = getString(R.string.scale_fmt, slider.progress + 1)
        slider.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                scaleValue.text = getString(R.string.scale_fmt, p + 1)
                prefs.edit().putInt(KEY_SCALE, p + 1).apply()
                try {
                    HybridBridge.applySettings(p + 1, prefs.getInt(KEY_MSAA, 1))
                } catch (t: Throwable) { /* runtime not up yet */ }
            }
            override fun onStartTrackingTouch(s: SeekBar?) {}
            override fun onStopTrackingTouch(s: SeekBar?) {}
        })
        root.addView(slider)
        root.addView(scaleValue)

        val msaaLabel = label(R.string.msaa_label).apply {
            setPadding(0, pad, 0, 0)
        }
        root.addView(msaaLabel)

        // ---- MSAA spinner (off / 2x / 4x) ----
        val spinner = Spinner(this)
        val options = listOf(getString(R.string.msaa_off),
                             getString(R.string.msaa_2x),
                             getString(R.string.msaa_4x))
        spinner.adapter = ArrayAdapter(this,
            android.R.layout.simple_spinner_item, options).apply {
            setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item)
        }
        spinner.setSelection(when (prefs.getInt(KEY_MSAA, 1)) {
            2 -> 1; 4 -> 2; else -> 0 })
        spinner.onItemSelectedListener = SpinnerSel(prefs)
        root.addView(spinner)

        setContentView(root)
    }

    private class SpinnerSel(private val p: SharedPreferences) :
        android.widget.AdapterView.OnItemSelectedListener {
        override fun onItemSelected(parent: android.widget.AdapterView<*>,
                                    view: android.view.View?, pos: Int, id: Long) {
            val msaa = when (pos) { 1 -> 2; 2 -> 4; else -> 1 }
            if (p.getInt(KEY_MSAA, 1) == msaa) return   // initial layout pass
            p.edit().putInt(KEY_MSAA, msaa).apply()
            try {
                HybridBridge.applySettings(p.getInt(KEY_SCALE, 2), msaa)
            } catch (t: Throwable) { /* runtime not up yet */ }
        }
        override fun onNothingSelected(parent: android.widget.AdapterView<*>) {}
    }
}
