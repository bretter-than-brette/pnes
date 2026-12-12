@echo off
rem Regenerate the Tiled metatile tileset (demo\tiled\tilesheets\metatiles.png/.tsx).
rem Reads from a debug build (NES pass-1 ELF or linux debug), so build one first.
rem Needs Pillow. Extra options pass through to the script (see --help).
rem   demo\scripts\update-tiled-graphics.bat [options]
python "%~dp0..\tiled\metatiles_to_tileset.py" %*
exit /b %errorlevel%
