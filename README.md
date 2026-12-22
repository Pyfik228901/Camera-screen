# Camera-Screen

Кроссплатформенное десктопное приложение на C++20 для аппаратной записи экрана, микрофона и звонков Discord на **Windows 10/11 (DirectX 12)** и **Linux Wayland / X11 (Vulkan + PipeWire)**.

## Архитектура

- `src/core/`, `src/audio/`, `src/encoder/`, `src/ui/` — единая кроссплатформенная бизнес-логика, тема интерфейса, DSP-обработка микрофона (Gain / Noise Gate / Limiter), lock-free кольцевые буферы, WAV / RFC 9639 FLAC / Matroska EBML мультиплексор и монотонные часы (`std::chrono::steady_clock`).
- `src/platform/` — чистые C++20 интерфейсы PAL (`IGraphicsBackend`, `IScreenCapture`, `IAudioStreamCapture`, `IProcessAudioCapture`, `IVideoEncoder`, `ICompressedAudioWriter`, `IPlatformSystem`).
- `src/platform/windows/` — DirectX 12, HLSL Compute BGRA->NV12, WGC + DXGI Desktop Duplication (Zero-Copy NT Shared Handles), WASAPI + Process-Specific Loopback (`Discord.exe`), Media Foundation GPU H.264/HEVC, Win32 системный трей и глобальные горячие клавиши.
- `src/platform/linux/` — Vulkan + GLFW3 (Wayland/X11), GLSL->SPIR-V Compute BGRA->NV12, Wayland XDG Desktop Portal ScreenCast + PipeWire DMA-BUF (`VK_EXT_external_memory_dma_buf`), X11 XComposite / MIT-SHM / XFixes fallback, PipeWire + PulseAudio fallback, изолированный захват аудио-нод Discord (`Discord`, `DiscordCanary`, `DiscordPTB`, `Vesktop`, `WebCord`, `ArmCord`, `Equibop`, `Dorion`), FFmpeg GPU (VA-API / NVENC / Vulkan Video), D-Bus StatusNotifierItem трей, XDG GlobalShortcuts / X11 `XGrabKey` и XDG Base Directory.

---

## Сборка под Linux

### 1. Установка зависимостей

#### Ubuntu / Debian (22.04+ / 24.04+)
```bash
sudo apt update
sudo apt install -y \
  build-essential cmake ninja-build pkg-config git \
  libvulkan-dev glslc glslang-tools \
  libglfw3-dev libpng-dev \
  libpipewire-0.3-dev libpulse-dev libdbus-1-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswresample-dev \
  libx11-dev libxrandr-dev libxcomposite-dev libxext-dev libxfixes-dev \
  fonts-noto-core zenity
```

#### Arch Linux / Manjaro / EndeavourOS
```bash
sudo pacman -S --needed \
  base-devel cmake ninja pkgconf git \
  vulkan-headers vulkan-icd-loader shaderc \
  glfw libpng pipewire libpulse dbus ffmpeg \
  libx11 libxrandr libxcomposite libxext libxfixes \
  noto-fonts zenity
```

#### Fedora (39+ / 40+ / 41+)
```bash
sudo dnf install -y \
  gcc-c++ cmake ninja-build pkgconf-pkg-config git \
  vulkan-loader-devel vulkan-headers glslc \
  glfw-devel libpng-devel \
  pipewire-devel pulseaudio-libs-devel dbus-devel \
  ffmpeg-free-devel \
  libX11-devel libXrandr-devel libXcomposite-devel libXext-devel libXfixes-devel \
  google-noto-sans-fonts zenity
```
> На Fedora для проприетарных кодеков H.264/HEVC (включая `h264_vaapi` / `hevc_vaapi`) рекомендуется подключить RPM Fusion и установить `ffmpeg-devel` и `mesa-va-drivers-freeworld` (для AMD) или `intel-media-driver` (для Intel).

### 2. Конфигурация, сборка и установка
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/camera-screen
```

Системная установка (добавляет бинарник, иконку `camera-screen.png` и пункт меню `camera-screen.desktop`):
```bash
sudo cmake --install build --prefix /usr
```

- Конфигурация сохраняется в `~/.config/Camera-Screen/config.json` (с автоматической миграцией старого конфига при наличии).
- Видеозаписи сохраняются в `~/Videos/Camera-Screen`, голосовые записи — в `~/Music/Camera-Screen`.

---

## Сборка под Windows 10 / 11

### Visual Studio 2022+ (MSVC)
```powershell
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64
cmake --build build-msvc --config Release -j
.\build-msvc\Release\Camera-Screen.exe
```

### MinGW-W64 UCRT + Ninja
```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
.\build\Camera-Screen.exe
```

### Сборка Windows-установщика (Inno Setup 6)
Скрипт установщика находится в `installer/Camera-Screen.iss` (поддерживает русский и английский языки, выбор установки для текущего пользователя или всех пользователей и опцию создания ярлыка на рабочем столе). Для автоматической сборки Release-версии и установщика в один шаг используйте `build_installer.bat`:

```powershell
# Собрать Release и упаковать установщик одной командой:
.\build_installer.bat

# Или только пересобрать установщик без повторной компиляции C++:
.\build_installer.bat --skip-build

# Либо вызвать ISCC вручную:
& "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\Camera-Screen.iss
```
Готовый установщик сохраняется в `dist\Camera-Screen-Setup-1.1.0-win64.exe`.
