#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Thin shim installed as apps/android/gradlew after `gradle wrapper` runs.
# Keeps environment self-contained: pins JAVA_HOME-agnostic behavior and
# documents that the wrapper jar is part of the Peanuts bundle.
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec java -cp "$DIR/gradle/wrapper/gradle-wrapper.jar" org.gradle.wrapper.GradleWrapperMain "$@"
