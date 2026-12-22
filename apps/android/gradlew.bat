@rem SPDX-License-Identifier: GPL-3.0-or-later
@rem Gradle wrapper launcher (optional rebuild path only: `pnrecomp package`
@rem produces app-debug.apk without any Gradle/SDK - this file exists so a
@rem full Android Studio rebuild also works from the packaged project).
@if "%DEBUG%"=="" @echo off
@rem ##########################################################################
@rem
@rem  Gradle startup script for Windows
@rem
@rem ##########################################################################

@rem Set local scope for the variables with windows NT shell
if "%OS%"=="Windows_NT" setlocal

set DIRNAME=%~dp0
if "%DIRNAME%"=="" set DIRNAME=.
@rem this is normally unix
if exist "%DIRNAME%\gradle\wrapper\gradle-wrapper.jar" goto execute

echo.
echo ERROR: gradle-wrapper.jar was not found in %DIRNAME%\gradle\wrapper.
echo.
exit /b 1

:execute
@rem Setup the command line
set JAVA_EXE=java.exe
if not defined JAVA_HOME goto findJavaFromPath

if not exist "%JAVA_HOME%\bin\java.exe" goto findJavaFromPath
set JAVA_EXE=%JAVA_HOME%\bin\java.exe

:findJavaFromPath
where %JAVA_EXE% >nul 2>nul || (
  echo ERROR: JAVA_HOME is not set and no 'java' command could be found in your PATH.
  exit /b 1
)

@rem Execute Gradle
"%JAVA_EXE%" -cp "%DIRNAME%\gradle\wrapper\gradle-wrapper.jar" org.gradle.wrapper.GradleWrapperMain %*

:end
@rem End local scope for the variables with windows NT shell
if "%OS%"=="Windows_NT" endlocal

:omega
exit /b %ERRORLEVEL%
