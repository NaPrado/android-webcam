cmake_minimum_required(VERSION 3.20)
project(PhoneWebcamSource CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(PhoneWebcamSource SHARED
    src/common.h
    src/FrameReader.h
    src/FrameReader.cpp
    src/MediaSource.h
    src/MediaSource.cpp
    src/Activate.cpp
    src/vcam.def
)

target_compile_definitions(PhoneWebcamSource PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PhoneWebcamSource PRIVATE /W4 /permissive- /wd4100)
target_link_libraries(PhoneWebcamSource PRIVATE mfplat mfuuid mfsensorgroup ole32 advapi32)

# Builds reproducibles: si el codigo no cambia, la DLL queda identica (evita "actualizar" innecesarios)
target_compile_options(PhoneWebcamSource PRIVATE /Brepro)
target_link_options(PhoneWebcamSource PRIVATE /Brepro)

# Decodificador H.264 usado por la app de Windows
add_library(PhoneWebcamDecoder SHARED
    src/Decoder.cpp
    src/decoder.def
)
target_compile_definitions(PhoneWebcamDecoder PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PhoneWebcamDecoder PRIVATE /W4 /permissive- /Brepro)
target_link_options(PhoneWebcamDecoder PRIVATE /Brepro)
target_link_libraries(PhoneWebcamDecoder PRIVATE mfplat mfuuid wmcodecdspuuid ole32)
