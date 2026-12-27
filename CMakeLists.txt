cmake_minimum_required(VERSION 3.24)
project(smash_tennis LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-2.32.10
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(SDL2)

add_executable(smash_tennis
    src/main.cpp
    src/assets/asset_loader.cpp
    src/sim/ball.cpp
    src/sim/match.cpp
    src/render/player_sprite.cpp
    src/render/renderer.cpp
    src/audio/audio.cpp
)

target_include_directories(smash_tennis PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(smash_tennis PRIVATE SDL_MAIN_HANDLED)

if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(smash_tennis PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(smash_tennis PRIVATE SDL2::SDL2-static)

enable_testing()
add_test(
    NAME verify_extracted_assets_and_sim
    COMMAND smash_tennis --verify-assets --assets "${CMAKE_CURRENT_SOURCE_DIR}/assets/extracted"
)
