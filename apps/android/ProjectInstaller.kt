// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.content.Context
import java.io.File
import java.security.MessageDigest

/**
 * Installs a recompiled project into the app's private storage.
 *
 * The pipeline produces a project directory (assets of the APK):
 *   manifest.json        - coverage + block metadata (compat data shown in-app)
 *   disc/disc.json       - disc metadata + embedding mode:
 *                           embedded:false  disc was too large for APK assets;
 *                                            runtime expects a pushed copy at
 *                                            getExternalFilesDir()/disc/game.iso
 *                           embedded:true + split:false
 *                                            assets/disc/game.iso is the whole
 *                                            image (discs up to 1 GiB)
 *                           embedded:true + split:true
 *                                            assets/disc/parts/pNNN.bin are
 *                                            fixed-size chunks of the image
 *                                            (retail-size discs). FIRST LAUNCH
 *                                            merges them back into
 *                                            filesDir/disc/game.iso, verifying
 *                                            every part's SHA-256, then boots.
 *   disc/game.iso        - whole image (single-file mode)
 *   disc/parts/pNNN.bin  - image chunks (split mode)
 *   pn_image.bin         - embedded initial RAM image (already compiled into
 *                          the native lib via .incbin; kept for reference)
 *
 * The recompiled blocks themselves are compiled INTO the native library at
 * APK build time (generated/pn_blocks.s), which is why APKs are per-project
 * artifacts. This class reads the manifest + disc metadata straight from the
 * APK assets, materializes the disc image once (keyed by the disc.json text,
 * so an APK update carrying a different disc re-installs), and surfaces the
 * project's compatibility metadata to the UI.
 */
object ProjectInstaller {
    data class ProjectInfo(
        val name: String,
        val sha256: String,
        val nativeBlocks: Int,
        val fallbackBlocks: Int,
        val nativeInstrPct: Double,
        /** absolute path of the installed disc image, null when the project
         *  was built from a bare ELF (no disc to retain) or no usable disc */
        val discPath: String?,
        /** ISO9660 volume id of the retained disc ("" when unknown) */
        val volumeId: String,
        /** human-readable install state shown in the UI (never null) */
        val bootNote: String
    )

    /** stage label + 0..1 progress, called from the install thread */
    fun interface Progress {
        fun update(stage: String, frac: Double)
    }

    private const val BUF = 1 shl 16

    fun install(ctx: Context, onProgress: Progress? = null): ProjectInfo? {
        val assets = ctx.assets
        val json = try {
            assets.open("manifest.json").bufferedReader().use { it.readText() }
        } catch (e: Exception) {
            return null
        }
        fun field(key: String): String =
            Regex("\\\"$key\"\\s*:\\s*\\\"?([^\\\",}\\n]*)")
                .find(json)?.groupValues?.get(1) ?: ""

        // keep a copy in files dir for reference/inspection
        val dst = File(ctx.filesDir, "project")
        dst.mkdirs()
        File(dst, "manifest.json").writeText(json)

        val disc = installDisc(ctx, onProgress)
        return ProjectInfo(
            name = field("name").ifEmpty { "project" },
            sha256 = field("sha256"),
            nativeBlocks = field("blocks_native").ifEmpty { "0" }.toIntOrNull() ?: 0,
            fallbackBlocks = field("blocks_fallback").ifEmpty { "0" }.toIntOrNull() ?: 0,
            nativeInstrPct = field("native_instr_pct").ifEmpty { "0" }.toDoubleOrNull() ?: 0.0,
            discPath = disc.first,
            volumeId = disc.second,
            bootNote = disc.third
        )
    }

    /**
     * Materializes the project's disc image according to assets/disc/disc.json.
     * Returns (installed path or null, volume id, user-facing note).
     */
    private fun installDisc(ctx: Context, onProgress: Progress?):
        Triple<String?, String, String> {
        val meta = try {
            ctx.assets.open("disc/disc.json").bufferedReader().use { it.readText() }
        } catch (e: Exception) {
            return Triple(null, "", "no disc embedded (bare ELF project)")
        }
        fun metaField(key: String): String =
            Regex("\\\"$key\"\\s*:\\s*\\\"?([^\\\",}\\n]*)")
                .find(meta)?.groupValues?.get(1) ?: ""
        fun metaList(key: String): List<String> =
            Regex("\\\"$key\"\\s*:\\s*\\[([^\\]]*)\\]").find(meta)
                ?.groupValues?.get(1)
                ?.let { Regex("\\\"([^\\\"]+)\\\"").findAll(it)
                            .map { m -> m.groupValues[1] }.toList() }
                ?: emptyList()

        val volumeId = metaField("volume_id")
        val embedded = metaField("embedded") != "false"
        val split = metaField("split") == "true"
        val totalSize = metaField("size").toLongOrNull() ?: 0L
        val partSize = metaField("part_size").toLongOrNull() ?: 268435456L
        val dstDir = File(ctx.filesDir, "disc")
        val dst = File(dstDir, "game.iso")
        val marker = File(dstDir, "marker.txt")

        // ---- mode 1: too large for APK assets -> use the pushed copy ----
        if (!embedded) {
            val extDir = File(ctx.getExternalFilesDir(null), "disc")
            val pushed = File(extDir, "game.iso")
            val note = "disc not embedded in APK\n" +
                "push disc/game.iso to:\n" + pushed.absolutePath
            if (pushed.exists()) {
                val len = pushed.length()
                if (totalSize == 0L || len == totalSize)
                    return Triple(pushed.absolutePath, volumeId,
                        "using disc pushed to storage ($len bytes)")
                return Triple(null, volumeId,
                    note + "\nsize mismatch: have $len, want $totalSize")
            }
            return Triple(null, volumeId, note)
        }

        // ---- already installed for THIS disc.json? (marker matches + size) ----
        if (dst.exists() && marker.exists() && marker.readText() == meta &&
            (totalSize == 0L || dst.length() == totalSize)) {
            return Triple(dst.absolutePath, volumeId,
                "disc ready (installed earlier)")
        }

        dstDir.mkdirs()
        val tmp = File(dstDir, "game.iso.tmp")
        try {
            if (split) {
                val parts = metaList("parts")
                if (parts.isEmpty())
                    return Triple(null, volumeId, "disc.json lists no parts")
                val shas = metaList("sha256_parts")
                tmp.outputStream().use { out ->
                    parts.forEachIndexed { i, part ->
                        val want = i < shas.size && shas[i].isNotEmpty()
                        val md = if (want)
                            MessageDigest.getInstance("SHA-256") else null
                        ctx.assets.open("disc/parts/$part").use { input ->
                            val dis = java.security.DigestInputStream(input, md)
                            val buf = ByteArray(BUF)
                            var done = 0L
                            while (true) {
                                val n = dis.read(buf)
                                if (n < 0) break
                                out.write(buf, 0, n)
                                done += n
                                onProgress?.update(
                                    "merging disc part ${i + 1}/$parts.size",
                                    (i.toDouble() +
                                     done.toDouble() / partSize) / parts.size)
                            }
                        }
                        if (want) {
                            val got = md!!.digest().joinToString("") { "%02x".format(it) }
                            if (!got.equals(shas[i], ignoreCase = true))
                                throw IllegalStateException(
                                    "part $part failed sha256 check " +
                                    "(have $got, want ${shas[i]})")
                        }
                    }
                }
            } else {
                onProgress?.update("copying disc from APK assets", 0.5)
                ctx.assets.open("disc/game.iso").use { input ->
                    tmp.outputStream().use { input.copyTo(it, BUF) }
                }
            }
        } catch (e: Exception) {
            tmp.delete()
            return Triple(null, volumeId, "disc install failed: ${e.message}")
        }

        if (totalSize != 0L && tmp.length() != totalSize) {
            tmp.delete()
            return Triple(null, volumeId,
                "disc size mismatch: have ${tmp.length()}, want $totalSize")
        }
        if (dst.exists()) dst.delete()
        if (!tmp.renameTo(dst))
            return Triple(null, volumeId, "cannot finalize $dst")
        marker.writeText(meta)
        onProgress?.update("disc ready", 1.0)
        return Triple(dst.absolutePath, volumeId,
            "disc installed (${dst.length()} bytes)")
    }
}
