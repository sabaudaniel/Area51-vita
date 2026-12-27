@echo off
setlocal
title Area 51 for PS Vita - setup
if "%~1"=="" (
  echo Drag your own Area 51 Xbox ^(USA^) disc image onto this file.
  pause
  exit /b 1
)
rem Try each name Python may have, and run it: that leaves out one that is missing or too old.
set "PY="
for %%P in ("py -3" "python" "python3") do if not defined PY (
  %%~P -c "import sys; sys.exit(sys.version_info < (3, 8))" >nul 2>nul && set "PY=%%~P"
)
if not defined PY (
  echo Python 3.8 or newer was not found. Install it from https://www.python.org/downloads/ and try again.
  pause
  exit /b 1
)
%PY% -I "%~dp0setup.py" %*
echo.
pause
