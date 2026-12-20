# JunkBox_Win_Lib
C++ Static Library for MS Windows

* Version: **v1.6.0** (see ChangeLog)

## DownLoad
```
git clone https://github.com/JunkBox-Library/JunkBox_Win_Lib.git
```

## [JunkBox_Lib++](https://github.com/JunkBox-Library/JunkBox_Libpp) is required
```
git clone https://github.com/JunkBox-Library/JunkBox_Libpp.git JunkBox_Lib++
```
* JunkBox_Lib++ **v1.11.3 (commit 4e57c0f) or later** is required.
   * CBVHTool::getPosData() / getQuaternion() return arrays allocated with new[], and JunkBox_Win_Lib frees them with delete[].
   * Mixing with older JunkBox_Lib++ is not supported.

## Needed external Tool/SDK
### Visual Studio Community 2026 (C++, MFC) : main build environment
* Use **JunkBox_Win_Lib_2026.sln** (PlatformToolset v145).
* Configurations: Debug / Release (Win32, x64). Unicode, static MFC, static CRT (/MTd, /MT).
* Output: VS2026\Debug, VS2026\Release (Win32), VS2026\Debug64, VS2026\Release64 (x64). The library name is JunkBox_Win_Lib.lib.
* Command line example:
```
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" JunkBox_Win_Lib_2026.sln -p:Configuration=Release -p:Platform=x64
```
* MFC is needed for **JunkBox_Win_Lib** later.
   * https://visualstudio.microsoft.com/en-us/vs/community/
* All static libraries linked into an application (JunkBox_Lib++, libjpeg and so on) should be built with the same toolset (v145),
  the same architecture (Win32 / x64), the same configuration and the same static CRT (Release: /MT, Debug: /MTd).
* Objects and static libraries built with /GL (whole program optimization) must be compiled and finally linked
  by exactly the same MSVC build tools, including the minor version. A newer linker can NOT always read them.
  JunkBox_Win_Lib_2026 does not use /GL. Rebuild such dependencies without /GL, or with exactly the same build tools.
   * https://learn.microsoft.com/en-us/cpp/porting/binary-compat-2015-2017

### Directory layout and dependencies (VS2026)
* Put the repositories side by side. The projects refer to `..\JunkBox_Lib++`.
```
<work>\JunkBox_Win_Lib
<work>\JunkBox_Lib++
```
* Static libraries (must match toolset, architecture, configuration and CRT):
   * JunkBox_Lib++.lib (built from JunkBox_Lib++)
   * libjpeg.lib (used by JpegTool of JunkBox_Lib++)
* DLL import libraries (no CRT objects inside, the CRT setting does not matter, but the architecture must match and the DLL is needed at run time if used):
   * zlib.lib / zlibd.lib, openjp2.lib, libpng16.lib
* Do not overwrite existing build outputs of the dependencies. Build into a separate output directory.

### Rebuilding libjpeg with v145 and the static CRT (example)
* Run in "x64 Native Tools Command Prompt for VS 2026" (or "x86 Native Tools ..." for Win32).
* Copy the .c files used by libjpeg.vcxproj and all .h files of jpeg-9e into a new directory (keep the original), then:
```
rem Release (/MT).  For Debug use: /MTd /Od /Z7 /D_DEBUG
cl /nologo /c /W3 /MT /O2 /DNDEBUG /DWIN32 /D_LIB /D_CRT_SECURE_NO_WARNINGS *.c
lib /nologo /OUT:<output dir>\libjpeg.lib *.obj
```
* Do not use /GL. Check the result with `dumpbin /directives libjpeg.lib` (LIBCMT for /MT, LIBCMTD for /MTd).
* Add the output directory to the library path of the application. Do not use /NODEFAULTLIB or /FORCE to hide CRT conflicts (LNK4098).

### Visual Studio Community 2022 (C++, MFC)
* **JunkBox_Win_Lib_2022.sln** (PlatformToolset v143) is kept for VS2022.
* Output: Debug, Release (Win32), Debug64, Release64 (x64).

### DX9 SDK
* **directx_Jun2010_redist.exe**
   * https://www.microsoft.com/en-us/download/details.aspx?id=8109

## Documents
* [Wiki](https://polaris.star-dust.jp/pukiwiki/?JunkBox_Win_Lib)
* [Doxygen](https://polaris.star-dust.jp/doxygen/JunkBox_Win_Lib/)

