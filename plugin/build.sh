#!/bin/bash
# Build lumivita.skprx via cmd.exe (WSL interop can't spawn cc1 directly)
set -e
cd "$(dirname "$0")"
WINPATH=$(wslpath -w "$(pwd)")
cmd.exe /c "cd /d $WINPATH && build.bat"
