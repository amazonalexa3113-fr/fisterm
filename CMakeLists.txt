cmake_minimum_required(VERSION 3.20)

project(fistermpromax
    VERSION 0.3
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(fistermpromax
    src/main.cpp
    src/Renderer.cpp
    src/Terminal.cpp
    src/PTY.cpp
)

if(UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    pkg_check_modules(SDL2_TTF REQUIRED IMPORTED_TARGET SDL2_ttf)
    pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm)
    pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)

    target_link_libraries(fistermpromax PRIVATE
        PkgConfig::SDL2
        PkgConfig::SDL2_TTF
        PkgConfig::VTERM
        PkgConfig::FONTCONFIG
        util
    )
else()
    find_package(PkgConfig QUIET)

    # SDL2
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
    endif()
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(fistermpromax PRIVATE PkgConfig::SDL2)
    else()
        find_package(SDL2 CONFIG QUIET)
        if(TARGET SDL2::SDL2main)
            target_link_libraries(fistermpromax PRIVATE SDL2::SDL2main)
        endif()
        if(TARGET SDL2::SDL2)
            target_link_libraries(fistermpromax PRIVATE SDL2::SDL2)
        elseif(TARGET SDL2::SDL2-static)
            target_link_libraries(fistermpromax PRIVATE SDL2::SDL2-static)
        else()
            find_path(SDL2_INCLUDE_DIR SDL.h PATH_SUFFIXES SDL2 REQUIRED)
            find_library(SDL2_LIBRARY NAMES SDL2 REQUIRED)
            if(WIN32)
                find_library(SDL2MAIN_LIBRARY NAMES SDL2main)
                if(SDL2MAIN_LIBRARY)
                    if(MINGW)
                        target_link_libraries(fistermpromax PRIVATE mingw32)
                    endif()
                    target_link_libraries(fistermpromax PRIVATE "${SDL2MAIN_LIBRARY}")
                endif()
            endif()
            target_include_directories(fistermpromax PRIVATE "${SDL2_INCLUDE_DIR}")
            target_link_libraries(fistermpromax PRIVATE "${SDL2_LIBRARY}")
        endif()
    endif()

    # SDL2_ttf
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(SDL2_TTF QUIET IMPORTED_TARGET SDL2_ttf)
    endif()
    if(TARGET PkgConfig::SDL2_TTF)
        target_link_libraries(fistermpromax PRIVATE PkgConfig::SDL2_TTF)
    else()
        find_package(SDL2_ttf CONFIG QUIET)
        if(TARGET SDL2_ttf::SDL2_ttf)
            target_link_libraries(fistermpromax PRIVATE SDL2_ttf::SDL2_ttf)
        elseif(TARGET SDL2_ttf::SDL2_ttf-static)
            target_link_libraries(fistermpromax PRIVATE SDL2_ttf::SDL2_ttf-static)
        else()
            find_path(SDL2_TTF_INCLUDE_DIR SDL_ttf.h PATH_SUFFIXES SDL2 REQUIRED)
            find_library(SDL2_TTF_LIBRARY NAMES SDL2_ttf REQUIRED)
            target_include_directories(fistermpromax PRIVATE "${SDL2_TTF_INCLUDE_DIR}")
            target_link_libraries(fistermpromax PRIVATE "${SDL2_TTF_LIBRARY}")
        endif()
    endif()

    # libvterm
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(VTERM QUIET IMPORTED_TARGET vterm)
    endif()
    if(TARGET PkgConfig::VTERM)
        target_link_libraries(fistermpromax PRIVATE PkgConfig::VTERM)
    else()
        find_path(VTERM_INCLUDE_DIR vterm.h REQUIRED)
        find_library(VTERM_LIBRARY NAMES vterm libvterm REQUIRED)
        target_include_directories(fistermpromax PRIVATE "${VTERM_INCLUDE_DIR}")
        target_link_libraries(fistermpromax PRIVATE "${VTERM_LIBRARY}")
    endif()

    if(APPLE)
        find_library(CORETEXT_FRAMEWORK CoreText REQUIRED)
        find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
        target_link_libraries(fistermpromax PRIVATE
            "${CORETEXT_FRAMEWORK}"
            "${COREFOUNDATION_FRAMEWORK}"
        )
    elseif(WIN32)
        set_target_properties(fistermpromax PROPERTIES WIN32_EXECUTABLE TRUE)
        target_link_libraries(fistermpromax PRIVATE advapi32)
    endif()
endif()

install(TARGETS fistermpromax
    RUNTIME DESTINATION bin
)
