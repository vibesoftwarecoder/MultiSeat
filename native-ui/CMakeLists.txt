cmake_minimum_required(VERSION 3.20)
project(MultiSeatNative LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_executable(MultiSeatNative WIN32
  src/main.cpp
  src/app.cpp
  src/theme.cpp
  src/http.cpp
  src/api.cpp
  src/config.cpp
  src/backend.cpp
  src/app.rc
)

target_include_directories(MultiSeatNative PRIVATE src)

target_link_libraries(MultiSeatNative PRIVATE
  dwmapi
  uxtheme
  winhttp
  crypt32
  comctl32
  shell32
  ole32
  advapi32
  shlwapi
  gdi32
  user32
)

set_target_properties(MultiSeatNative PROPERTIES
  OUTPUT_NAME "MultiSeat.App"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(MSVC)
  target_compile_options(MultiSeatNative PRIVATE /WX)
  # app.rc already embeds app.manifest; stop the linker from generating a second one.
  target_link_options(MultiSeatNative PRIVATE /MANIFEST:NO)
endif()
