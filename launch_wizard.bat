@echo off
setlocal
cd /d "%~dp0"

set "ARGS=--lang es"
if not "%~1"=="" (
    set "ARGS=--config "%~1" --lang es"
)

where py >nul 2>nul
if %errorlevel%==0 (
    py -3 "%~dp0tools\o2o_wizard.py" %ARGS%
    goto :done
)

where python >nul 2>nul
if %errorlevel%==0 (
    python "%~dp0tools\o2o_wizard.py" %ARGS%
    goto :done
)

echo [error] Python 3 no encontrado en el PATH.
echo Instala Python 3 desde https://www.python.org/downloads/
pause
exit /b 1

:done
if %errorlevel% neq 0 (
    echo.
    echo [error] El wizard termino con codigo %errorlevel%.
    pause
    exit /b %errorlevel%
)
