// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.content.Context
import java.io.File

/**
 * Installs a recompiled project into the app's private storage.
 *
 * The pipeline produces a project directory (assets of the APK):
 *   manifest.json        - coverage + block metadata (compat data shown in-app)
 *   disc/game.iso        - the normalized disc image when the project was
 *                          recompiled from an ISO (retained for the fallback
 *                          core: assets streaming, IOP modules, CDVD)
 *   disc/disc.json       - disc metadata (volume id, boot chain, layout)
 *   pn_image.bin         - embedded initial RAM image (already compiled into
 *                          the native lib via .incbin; kept here for reference)
 *
 * The recompiled blocks themselves are compiled INTO the native library at
 * APK build time (generated/pn_blocks.s), which is why APKs are per-project
 * artifacts. This class validates the project manifest, copies the disc out
 * of the read-only APK assets (once, keyed by the disc metadata) and
 * surfaces the project's compatibility metadata to the UI.
 */
object ProjectInstaller {
    data class ProjectInfo(
        val name: String,
        val sha256: String,
        val nativeBlocks: Int,
        val fallbackBlocks: Int,
        val nativeInstrPct: Double,
        /** absolute path of the installed disc image, null when the project
         *  was built from a bare ELF (no disc to retain) */
        val discPath: String?,
        /** ISO9660 volume id of the retained disc ("" when unknown) */
        val volumeId: String
    )

    fun install(ctx: Context, projectDir: File): ProjectInfo? {
        val manifest = File(projectDir, "manifest.json")
        if (!manifest.exists()) return null
        val json = manifest.readText()
        // minimal JSON field extraction (no external parser dependency)
        fun field(key: String): String =
            Regex("\\\"$key\"\\s*:\\s*\\\"?([^\\\",}]*)\\\"?").find(json)
                ?.groupValues?.get(1) ?: ""

        val (discPath, volumeId) = installDiscAsset(ctx)

        val info = ProjectInfo(
            name = field("name").ifEmpty { projectDir.name },
            sha256 = field("sha256"),
            nativeBlocks = field("blocks_native").ifEmpty { "0" }.toInt(),
            fallbackBlocks = field("blocks_fallback").ifEmpty { "0" }.toInt(),
            nativeInstrPct = field("native_instr_pct").ifEmpty { "0" }.toDoubleOrNull() ?: 0.0,
            discPath = discPath,
            volumeId = volumeId
        )
        // keep a copy in files dir for the stats view
        val dst = File(ctx.filesDir, "project")
        dst.mkdirs()
        manifest.copyTo(File(dst, "manifest.json"), overwrite = true)
        return info
    }

    /**
     * Copies assets/disc/game.iso into filesDir/disc/game.iso (once per
     * disc revision - the marker stores the disc.json metadata text, so an
     * APK update with a different disc re-copies). Returns (path, volume id).
     */
    private fun installDiscAsset(ctx: Context): Pair<String?, String> {
        val meta = try {
            ctx.assets.open("disc/disc.json").bufferedReader().use { it.readText() }
        } catch (e: Exception) {
            return Pair(null, "")
        }
        val volumeId = Regex("\\\"volume_id\"\\s*:\\s*\\\"([^\\\"]*)")
            .find(meta)?.groupValues?.get(1) ?: ""
        val dstDir = File(ctx.filesDir, "disc")
        val dst = File(dstDir, "game.iso")
        val marker = File(dstDir, "marker.txt")
        try {
            if (!dst.exists() || !marker.exists() ||
                marker.readText() != meta) {
                dstDir.mkdirs()
                ctx.assets.open("disc/game.iso").use { input ->
                    dst.outputStream().use { input.copyTo(it) }
                }
                marker.writeText(meta)
            }
        } catch (e: Exception) {
            return Pair(null, volumeId)
        }
        return Pair(dst.absolutePath, volumeId)
    }
}
