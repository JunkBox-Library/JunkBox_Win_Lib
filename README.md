# JunkBox_Win_Lib
C++ Static Library for MS Windows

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
* All libraries linked into an application (JunkBox_Lib++, libjpeg and so on) should be built with the same toolset and the same static CRT (/MT or /MTd).
  Libraries built with /GL (whole program optimization) can be linked only by the same or a newer toolset.

### Visual Studio Community 2022 (C++, MFC)
* **JunkBox_Win_Lib_2022.sln** (PlatformToolset v143) is kept for VS2022.
* Output: Debug, Release (Win32), Debug64, Release64 (x64).

### DX9 SDK
* **directx_Jun2010_redist.exe**
   * https://www.microsoft.com/en-us/download/details.aspx?id=8109

## Documents
* [Wiki](https://polaris.star-dust.jp/pukiwiki/?JunkBox_Win_Lib)
* [Doxygen](https://polaris.star-dust.jp/doxygen/JunkBox_Win_Lib/)

