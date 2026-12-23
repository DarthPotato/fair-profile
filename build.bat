@echo off
rem Builds FairProfile.asi with MSVC (x64). Run from any folder.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
set M=
if "%1"=="measure" set M=/DMEASURE
cl /nologo /O2 /MT /std:c++17 /EHsc /W4 /DNDEBUG %M% /I sdk\inc src\fairprofile.cpp /Fo:build\ /link /DLL /OUT:build\FairProfile.asi sdk\lib\ViceHook.lib user32.lib || exit /b 1
