# SPDX-License-Identifier: GPL-3.0-or-later
# Keep the generated blocks + runtime internals visible for research builds.
-keep class com.pnhybrid.app.HybridBridge { *; }
-dontwarn org.slf4j.**
