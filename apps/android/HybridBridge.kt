// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

/** JNI bridge to the pn-hybrid native runtime (libpnhybrid.so). */
object HybridBridge {
    init {
        System.loadLibrary("pnhybrid")
    }

    /** boots the hybrid runtime (dispatcher + fallback core) if not running */
    external fun nativeInit(): Boolean

    /**
     * Installs the project's disc image into the runtime disc VFS
     * (ISO9660 reader shared with the fallback core). The path must point
     * at a plain 2048-byte image as produced by `pnrecomp package`
     * (assets/disc/game.iso, copied to filesDir by ProjectInstaller).
     */
    external fun nativeInstallDisc(path: String): Boolean

    /** hands the Vulkan GS surface to the renderer */
    external fun nativeSetSurface(surface: Any)

    /** renders one frame at the current scale/MSAA settings */
    external fun nativeRenderFrame()

    /** swapchain lost: release renderer objects */
    external fun nativeSurfaceDestroyed()

    /** internal GS resolution multiplier: 1..4 (upscaler) */
    external fun nativeSetRenderScale(scale: Int)

    /** MSAA antialiasing: 1, 2 or 4 samples ("up to 4x") */
    external fun nativeSetMSAA(samples: Int)

    /** controller state: pad bit mask + analog axes (-1..1) */
    external fun nativeInput(padBits: Int, lx: Float, ly: Float,
                             rx: Float, ry: Float)

    /** [nativeBlocks, fallbackBlocks, cycles, exitCode, mailbox] */
    external fun nativeStats(): IntArray

    // settings persistence is Kotlin-side; the native side gets the values
    fun applySettings(scale: Int, msaa: Int) {
        nativeSetRenderScale(scale)
        nativeSetMSAA(msaa)
    }
}
