cmake_minimum_required(VERSION 3.22)
project(Camera-Screen VERSION 1.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32 AND NOT (UNIX AND NOT APPLE))
    message(FATAL_ERROR "Camera-Screen supports Windows 10/11 (DirectX 12) and Linux (Vulkan / PipeWire).")
endif()

include(FetchContent)

# 1. Dear ImGui (MIT License)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.8
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imgui)

# 2. nlohmann/json (MIT License, header-only)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# Cross-platform shared sources (zero OS-specific headers)
set(CAMERASCREEN_COMMON_SOURCES
    src/core/Logger.cpp
    src/core/Clock.cpp
    src/core/Config.cpp
    src/audio/AudioProcessor.cpp
    src/audio/AudioEngine.cpp
    src/audio/ui_sounds.cpp
    src/encoder/WavWriter.cpp
    src/encoder/FlacWriter.cpp
    src/encoder/MkvMuxer.cpp
    src/encoder/AudioFileEncoder.cpp
    src/encoder/RecordingSession.cpp
    src/ui/Theme.cpp
    src/ui/Icons.cpp
    src/ui/AppUI.cpp
    src/App.cpp
    src/main.cpp
)

if(WIN32)
    # =========================================================================
    # Windows Backend: DirectX 12 + WGC/DXGI + WASAPI + Media Foundation
    # =========================================================================
    add_library(imgui_backend STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
    )
    target_include_directories(imgui_backend PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_compile_definitions(imgui_backend PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
    target_link_libraries(imgui_backend PUBLIC d3d12 dxgi dwmapi)

    set(CAMERASCREEN_PLATFORM_SOURCES
        src/platform/windows/D3D12Context.cpp
        src/platform/windows/ColorConverter.cpp
        src/platform/windows/WinWindow.cpp
        src/platform/windows/WinSystemMetrics.cpp
        src/platform/windows/WinGraphicsBackend.cpp
        src/platform/windows/WinCaptureTargets.cpp
        src/platform/windows/DxgiDuplicator.cpp
        src/platform/windows/WgcCapture.cpp
        src/platform/windows/RegionOverlay.cpp
        src/platform/windows/WinScreenCapture.cpp
        src/platform/windows/WasapiCapture.cpp
        src/platform/windows/ProcessLoopbackCapture.cpp
        src/platform/windows/D3D12VideoProbe.cpp
        src/platform/windows/MediaFoundationEncoder.cpp
        src/platform/windows/WinAudioEncoder.cpp
        src/platform/windows/WinHotkeys.cpp
        src/platform/windows/WinTrayIcon.cpp
        src/platform/windows/WinPlatformSystem.cpp
        src/platform/windows/WinFactory.cpp
    )

    if(MINGW)
        set(CAMERASCREEN_RC_OBJ "${CMAKE_CURRENT_BINARY_DIR}/app_rc.o")
        add_custom_command(
            OUTPUT "${CAMERASCREEN_RC_OBJ}"
            COMMAND "${CMAKE_RC_COMPILER}" -O coff -i app.rc -o "${CAMERASCREEN_RC_OBJ}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources"
            DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc"
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/resource.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest"
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/app_icon.ico"
            COMMENT "Compiling Windows resources (icon, manifest, version info)"
        )
        list(APPEND CAMERASCREEN_PLATFORM_SOURCES "${CAMERASCREEN_RC_OBJ}")
    else()
        list(APPEND CAMERASCREEN_PLATFORM_SOURCES resources/app.rc)
    endif()

    add_executable(Camera-Screen WIN32
        ${CAMERASCREEN_COMMON_SOURCES}
        ${CAMERASCREEN_PLATFORM_SOURCES}
    )

    target_include_directories(Camera-Screen PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/resources
    )

    target_compile_definitions(Camera-Screen PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A00000C
        CAMERASCREEN_APP_VERSION="1.1.0"
    )

    if(MSVC)
        target_compile_options(Camera-Screen PRIVATE
            /W4 /permissive- /utf-8 /EHsc
            $<$<CONFIG:Release>:/O2>
        )
        set_target_properties(Camera-Screen PROPERTIES LINK_FLAGS "/MANIFEST:NO")
    elseif(MINGW)
        target_compile_options(Camera-Screen PRIVATE
            -Wall -Wextra -Wpedantic
            -Wno-unknown-pragmas -Wno-missing-field-initializers
            -municode
            $<$<CONFIG:Release>:-O2>
        )
        target_link_options(Camera-Screen PRIVATE -municode -static -static-libgcc -static-libstdc++)
    endif()

    target_link_libraries(Camera-Screen PRIVATE
        imgui_backend
        nlohmann_json::nlohmann_json
        d3d12 d3d11 dxgi dxguid d3dcompiler dwmapi
        mmdevapi avrt mfplat mfreadwrite mfuuid
        ole32 oleaut32 uuid shell32 comdlg32 shlwapi
        gdi32 user32 psapi pdh runtimeobject winmm windowscodecs
    )

    add_custom_command(TARGET Camera-Screen POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets"
            "$<TARGET_FILE_DIR:Camera-Screen>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            "$<TARGET_FILE_DIR:Camera-Screen>/shaders"
        COMMENT "Copying runtime assets and HLSL shaders"
    )

elseif(UNIX AND NOT APPLE)
    # =========================================================================
    # Linux Backend: Vulkan + GLFW3 (Wayland/X11) + PipeWire + D-Bus + FFmpeg
    # =========================================================================
    find_package(Threads REQUIRED)
    find_package(Vulkan REQUIRED)
    find_package(PkgConfig REQUIRED)

    pkg_check_modules(GLFW3      REQUIRED IMPORTED_TARGET glfw3)
    pkg_check_modules(PIPEWIRE   REQUIRED IMPORTED_TARGET libpipewire-0.3)
    pkg_check_modules(DBUS       REQUIRED IMPORTED_TARGET dbus-1)
    pkg_check_modules(AVCODEC    REQUIRED IMPORTED_TARGET libavcodec)
    pkg_check_modules(AVFORMAT   REQUIRED IMPORTED_TARGET libavformat)
    pkg_check_modules(AVUTIL     REQUIRED IMPORTED_TARGET libavutil)
    pkg_check_modules(SWRESAMPLE REQUIRED IMPORTED_TARGET libswresample)
    pkg_check_modules(LIBPNG     REQUIRED IMPORTED_TARGET libpng)
    pkg_check_modules(X11        REQUIRED IMPORTED_TARGET x11 xrandr xcomposite xext xfixes)
    pkg_check_modules(PULSE      IMPORTED_TARGET libpulse-simple)

    # Compile GLSL Compute Shaders (bgra_to_nv12.comp & bg_blur.comp) to SPIR-V
    find_program(GLSLC_EXE glslc)
    find_program(GLSLANG_EXE glslangValidator)
    set(SHADERS_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    set(NV12_SPV "${SHADERS_OUT_DIR}/bgra_to_nv12.comp.spv")
    set(BLUR_SPV "${SHADERS_OUT_DIR}/bg_blur.comp.spv")
    file(MAKE_DIRECTORY "${SHADERS_OUT_DIR}")

    if(GLSLC_EXE)
        add_custom_command(
            OUTPUT "${NV12_SPV}"
            COMMAND "${GLSLC_EXE}" -O "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bgra_to_nv12.comp" -o "${NV12_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bgra_to_nv12.comp"
            COMMENT "Compiling Vulkan Compute Shader (bgra_to_nv12.comp -> SPIR-V)"
        )
        add_custom_command(
            OUTPUT "${BLUR_SPV}"
            COMMAND "${GLSLC_EXE}" -O "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bg_blur.comp" -o "${BLUR_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bg_blur.comp"
            COMMENT "Compiling Vulkan Compute Shader (bg_blur.comp -> SPIR-V)"
        )
    elseif(GLSLANG_EXE)
        add_custom_command(
            OUTPUT "${NV12_SPV}"
            COMMAND "${GLSLANG_EXE}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bgra_to_nv12.comp" -o "${NV12_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bgra_to_nv12.comp"
            COMMENT "Compiling Vulkan Compute Shader (bgra_to_nv12.comp -> SPIR-V)"
        )
        add_custom_command(
            OUTPUT "${BLUR_SPV}"
            COMMAND "${GLSLANG_EXE}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bg_blur.comp" -o "${BLUR_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bg_blur.comp"
            COMMENT "Compiling Vulkan Compute Shader (bg_blur.comp -> SPIR-V)"
        )
    else()
        message(FATAL_ERROR "Neither 'glslc' (shaderc) nor 'glslangValidator' was found to compile Vulkan GLSL compute shaders to SPIR-V.")
    endif()
    add_custom_target(camerascreen_shaders DEPENDS "${NV12_SPV}" "${BLUR_SPV}")

    add_library(imgui_backend STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
    )
    target_include_directories(imgui_backend PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(imgui_backend PUBLIC Vulkan::Vulkan PkgConfig::GLFW3)

    set(CAMERASCREEN_PLATFORM_SOURCES
        src/platform/linux/PngLoader.cpp
        src/platform/linux/VulkanGraphicsBackend.cpp
        src/platform/linux/WaylandPortalCapture.cpp
        src/platform/linux/X11ScreenCapture.cpp
        src/platform/linux/LinuxScreenCapture.cpp
        src/platform/linux/PipeWireAudioCapture.cpp
        src/platform/linux/FFmpegVideoEncoder.cpp
        src/platform/linux/FFmpegAudioEncoder.cpp
        src/platform/linux/LinuxPlatformSystem.cpp
        src/platform/linux/LinuxFactory.cpp
    )

    add_executable(Camera-Screen
        ${CAMERASCREEN_COMMON_SOURCES}
        ${CAMERASCREEN_PLATFORM_SOURCES}
    )
    set_target_properties(Camera-Screen PROPERTIES OUTPUT_NAME "camera-screen")
    add_dependencies(Camera-Screen camerascreen_shaders)

    target_include_directories(Camera-Screen PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_compile_definitions(Camera-Screen PRIVATE
        CAMERASCREEN_APP_VERSION="1.1.0"
        $<$<BOOL:${PULSE_FOUND}>:CAMERASCREEN_HAS_PULSEAUDIO=1>
    )
    target_compile_options(Camera-Screen PRIVATE
        -Wall -Wextra -Wpedantic
        -Wno-missing-field-initializers
        $<$<CONFIG:Release>:-O2>
    )

    target_link_libraries(Camera-Screen PRIVATE
        imgui_backend
        nlohmann_json::nlohmann_json
        Threads::Threads
        Vulkan::Vulkan
        PkgConfig::GLFW3
        PkgConfig::PIPEWIRE
        PkgConfig::DBUS
        PkgConfig::AVCODEC
        PkgConfig::AVFORMAT
        PkgConfig::AVUTIL
        PkgConfig::SWRESAMPLE
        PkgConfig::LIBPNG
        PkgConfig::X11
        $<$<BOOL:${PULSE_FOUND}>:PkgConfig::PULSE>
    )

    add_custom_command(TARGET Camera-Screen POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets"
            "$<TARGET_FILE_DIR:Camera-Screen>/assets"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:Camera-Screen>/shaders"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NV12_SPV}"
            "$<TARGET_FILE_DIR:Camera-Screen>/shaders/bgra_to_nv12.comp.spv"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${BLUR_SPV}"
            "$<TARGET_FILE_DIR:Camera-Screen>/shaders/bg_blur.comp.spv"
        COMMENT "Copying Linux assets and compiled SPIR-V shaders"
    )

    # Freedesktop Linux install rules (binary, assets, icon, .desktop menu entry)
    include(GNUInstallDirs)
    install(TARGETS Camera-Screen RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets" DESTINATION "${CMAKE_INSTALL_DATADIR}/camera-screen")
    install(FILES "${NV12_SPV}" "${BLUR_SPV}" DESTINATION "${CMAKE_INSTALL_DATADIR}/camera-screen/shaders")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/app_icon.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps"
            RENAME "camera-screen.png")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/camera-screen.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
endif()
