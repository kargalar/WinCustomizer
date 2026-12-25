<p align="center">
  <img src="docs/banner.svg" alt="WinCustomizer" width="100%"/>
</p>

<p align="center">
  <a href="https://github.com/kargalar/WinCustomizer/releases/latest">
    <img src="https://img.shields.io/github/v/release/kargalar/WinCustomizer?style=flat-square&color=3B82F6&label=Download" alt="Latest Release"/>
  </a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square" alt="C++20"/>
  <img src="https://img.shields.io/badge/Windows-10%20%2F%2011-0078D6?style=flat-square" alt="Windows 10/11"/>
  <img src="https://img.shields.io/badge/UI-Direct2D%20%2F%20Win32-18181B?style=flat-square" alt="Direct2D"/>
  <img src="https://img.shields.io/badge/Languages-English%20%7C%20T%C3%BCrk%C3%A7e-22C55E?style=flat-square" alt="Languages"/>
</p>

<p align="center">
  <b>WinCustomizer</b> is a lightweight, single-binary, dark-themed modular customization suite for Windows.<br/>
  Built with pure <b>C++20, Native Win32, Direct2D, and Shell COM</b> — zero external runtimes, no DLL injection.
</p>

---

## Features

| Module | Highlights |
| :--- | :--- |
| **Custom Start Menu** | Free or grid pin layout, instant app & Windows Settings search, custom colors & size (`Win`) |
| **Custom File Explorer** | Tabbed dark explorer, breadcrumbs, live filter, custom folder icons, `Win+E` integration |
| **Custom Taskbar** | Full bar or floating dock, opacity/color, live CPU/RAM/GPU/Net stats, tray groups & mouse gestures |
| **Window Manager** | Tiling zones, `Alt`+Drag/Resize, magnetic snap, always-on-top colored border (`Alt+F`) |
| **Context Menu** | Dark right-click menu with drag-and-drop editor, submenu groups, extension filters & custom commands |
| **Clipboard History** | Text, image & file history with pinning, search, and auto-paste (`Win+V`) |
| **Screen OCR** | Select any screen region to copy text via Windows OCR (`Alt+Q`) |
| **Shortcuts & Automations** | Text expander, global key/mouse shortcuts, and automation scripts |
| **Notifications & Media** | Dark toast cards & Notification Center (`Win+N`), Volume/Brightness/Media HUD & Monitor Presets |
| **File Locksmith** | Find and close processes locking any file or folder in one click |

> **Multilingual:** English by default; switch to **Türkçe** anytime under *Control Center → System & Performance*.

---

## Download

Grab the latest portable build from [**Releases**](https://github.com/kargalar/WinCustomizer/releases/latest) — no installation required, just run `WinCustomizer.exe`.

```powershell
.\WinCustomizer.exe              # Launch with Control Center
.\WinCustomizer.exe --minimized  # Start silently in the system tray
.\WinCustomizer.exe --open "C:\" # Open a folder in Custom Explorer
```

---

## Build from Source

Requires **Visual Studio (MSVC)** with **CMake** and **Ninja**:

```powershell
$vs = "C:\Program Files\Microsoft Visual Studio\18\Community"
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
cmd /c "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" && `"$cmake`" -S . -B build -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=Release && `"$cmake`" --build build"
```
