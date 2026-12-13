@rem Builds it8888ctl_fake.exe: it8888ctl compiled with IT8888CTL_FAKE.  open_dev()
@rem returns a dummy handle and every DeviceIoControl goes to a simulated
@rem IT8888 + PicoGUS SB (core\isa8888_backend_sim.c).  No CreateFile on the
@rem driver, no device name in the exe; the check below refuses an exe that has one.
@rem Output: sim\fakectl\it8888ctl_fake.exe (never into tools\it8888ctl\x64).
@setlocal
@set T=%~dp0..\..\it8888vdma_win10_predosbox\tools\it8888ctl
@set C=%~dp0..\core
@set O=%~dp0fakectl
@if not exist "%O%" mkdir "%O%"
@call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%O%" || exit /b 1
cl /nologo /W3 /O2 /DIT8888CTL_FAKE /I"%C%" /Fe:it8888ctl_fake.exe "%T%\it8888ctl.c" "%T%\fake\it8888_fake.c" "%C%\isa8888_backend_sim.c" setupapi.lib cfgmgr32.lib advapi32.lib wevtapi.lib > build.txt 2>&1
echo exit %ERRORLEVEL% >> build.txt
findstr /c:"exit" build.txt
powershell -NoProfile -Command "$b=[IO.File]::ReadAllBytes('%O%\it8888ctl_fake.exe'); $t=[Text.Encoding]::GetEncoding(28591).GetString($b); $u=[Text.Encoding]::Unicode.GetString($b); if ($t.Contains('IT8888VDMA') -or $t.Contains('\\.\IT8888') -or $u.ToUpper().Contains('IT8888VDMA')) { Remove-Item '%O%\it8888ctl_fake.exe'; 'REFUSED: device name found, exe deleted'; exit 1 } else { 'checked: no device name in it8888ctl_fake.exe' }"
