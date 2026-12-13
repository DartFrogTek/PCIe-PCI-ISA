@rem Builds the SIMULATOR-ONLY DOSBox-X: compiled with ISA8888_NO_DRIVER, so the
@rem win32 backend is only stubs (no device name, no CreateFile on the driver).
@rem Output: <dosbox-x>\bin\x64\SimOnly\dosbox-x.exe (never the normal Release SDL2 exe).
@rem The isa8888 sources must already be copied into <dosbox-x>\src\hardware.
@rem Usage: build_simonly_dosbox.cmd [path to the dosbox-x checkout]
@setlocal
@set DBX=%~1
@if "%DBX%"=="" set DBX=%~dp0..\..\..\..\dosbox-x
@call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%DBX%\vs" || exit /b 1
set CL=/DISA8888_NO_DRIVER
msbuild dosbox-x.vcxproj /m /nologo /v:m /p:Configuration="Release SDL2" /p:Platform=x64 /p:PlatformToolset=v143 /p:SolutionDir="%DBX%\vs\\" /p:OutDir="%DBX%\bin\x64\SimOnly\\" /p:IntDir="%DBX%\obj\dosbox-x-simonly\\" /p:BuildProjectReferences=false > "%~dp0simbuild.log" 2>&1
echo exit %ERRORLEVEL% >> "%~dp0simbuild.log"
type "%~dp0simbuild.log" | findstr /c:"exit"
