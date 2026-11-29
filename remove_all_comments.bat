@echo off
setlocal

REM ===== НАСТРОЙКИ =====
set "TARGET=D:\SKKVPN\GEODE_MODS\code-rel-skkBot2\src"
set "UNCOMMENT=uncomment"

REM Если uncomment.exe не в PATH, укажите полный путь:
REM set "UNCOMMENT=C:\Tools\uncomment\uncomment.exe"

REM ===== ПРОВЕРКА =====
where "%UNCOMMENT%" >nul 2>nul
if errorlevel 1 (
    echo [ERROR] uncomment not found in PATH.
    echo Change UNCOMMENT variable in this .bat file.
    pause
    exit /b 1
)

if not exist "%TARGET%" (
    echo [ERROR] Target folder not found:
    echo %TARGET%
    pause
    exit /b 1
)

echo ============================================================
echo Removing ALL comments from:
echo %TARGET%
echo WARNING: --no-default-ignores may also remove license headers
echo          and linter directives. Make a backup or git commit first.
echo ============================================================
echo.

"%UNCOMMENT%" --no-default-ignores --remove-todo --remove-fixme --remove-doc "%TARGET%"
if errorlevel 1 (
    echo.
    echo [ERROR] Removal failed.
    pause
    exit /b 1
)

echo.
echo Done.
pause