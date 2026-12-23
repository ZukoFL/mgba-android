# Settings and third party libraries for the version with the touch interface.
# Included from the main CMakeLists.txt when MGBA_TOUCH_UI is on.
#
#   Android:  .github/workflows/android.yml has all of the options
#   Desktop:  cmake -B build-pc -DMGBA_TOUCH_UI=ON && cmake --build build-pc
#             gives the same program, to work on the interface without a phone

# The picture is painted by Qt. The OpenGL display of mGBA would need a native window
# inside of the main window, which Android does not mix with ordinary Qt widgets.
foreach(option BUILD_GL BUILD_GLES2 BUILD_GLES3 USE_EPOXY USE_FFMPEG USE_DISCORD_RPC USE_EDITLINE
        USE_MINIZIP USE_LIBZIP USE_ELF USE_JSON_C USE_FREETYPE BUILD_SHARED)
	set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
set(BUILD_STATIC ON CACHE BOOL "" FORCE)

if(NOT ANDROID)
	return()
endif()

# pkg-config would find the libraries of the computer that builds this
set(PKG_CONFIG_EXECUTABLE /bin/false CACHE FILEPATH "" FORCE)

set(MGBA_ANDROID_VERSION_CODE 1 CACHE STRING "Number that has to grow with every published APK")
set(MGBA_ANDROID_VERSION_NAME "0.11" CACHE STRING "Version shown to the user")

include(FetchContent)

# ---- SDL2: sound output and gamepads. The window belongs to Qt. ----
set(SDL_SHARED ON  CACHE BOOL "" FORCE)      # Java has to load it, see EmulatorActivity
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST   OFF CACHE BOOL "" FORCE)
set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)      # would need the Bluetooth permission
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL2
	GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
	GIT_TAG        release-2.32.10
	GIT_SHALLOW    ON)
FetchContent_MakeAvailable(SDL2)
FetchContent_GetProperties(SDL2 SOURCE_DIR MGBA_SDL2_SOURCE_DIR)
set_target_properties(SDL2 PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/sdl2)
set(SDL_VERSION 2)
set(SDL_INCLUDE_DIR "")                      # comes with the target
set(SDL_LIBRARY SDL2::SDL2)

# ---- Lua, for the scripting window ----
FetchContent_Declare(lua
	GIT_REPOSITORY https://github.com/lua/lua.git
	GIT_TAG        v5.4.7
	GIT_SHALLOW    ON)
FetchContent_MakeAvailable(lua)
FetchContent_GetProperties(lua SOURCE_DIR MGBA_LUA_SOURCE_DIR)
file(GLOB LUA_SOURCES ${MGBA_LUA_SOURCE_DIR}/*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac|onelua|ltests)\\.c$")
add_library(lua STATIC ${LUA_SOURCES})
target_compile_definitions(lua PRIVATE LUA_USE_POSIX LUA_USE_DLOPEN)
set_target_properties(lua PROPERTIES POSITION_INDEPENDENT_CODE ON)
# What find_package(Lua) would have set
set(Lua_FOUND ON)
set(LUA_FOUND ON)
set(LUA_INCLUDE_DIR ${MGBA_LUA_SOURCE_DIR})
set(LUA_LIBRARY lua)
set(LUA_LIBRARIES lua)
set(LUA_VERSION_MAJOR 5)
set(LUA_VERSION_MINOR 4)

# ---- The APK ----
function(mgba_android_package target)
	# The Java half of SDL has to match the C half, so it is taken from the same checkout
	set(package_dir ${CMAKE_BINARY_DIR}/android-package)
	file(REMOVE_RECURSE ${package_dir})
	file(COPY ${CMAKE_SOURCE_DIR}/android/package/ DESTINATION ${package_dir})
	file(COPY ${MGBA_SDL2_SOURCE_DIR}/android-project/app/src/main/java/org/libsdl
		DESTINATION ${package_dir}/src/org)
	file(COPY ${CMAKE_SOURCE_DIR}/res/nointro.dat ${CMAKE_SOURCE_DIR}/res/scripts ${CMAKE_SOURCE_DIR}/LICENSE
		DESTINATION ${package_dir}/assets)

	set_target_properties(${target} PROPERTIES
		QT_ANDROID_PACKAGE_SOURCE_DIR ${package_dir}
		QT_ANDROID_MIN_SDK_VERSION    28
		QT_ANDROID_TARGET_SDK_VERSION 34
		QT_ANDROID_VERSION_CODE       ${MGBA_ANDROID_VERSION_CODE}
		QT_ANDROID_VERSION_NAME       ${MGBA_ANDROID_VERSION_NAME})
	set_property(TARGET ${target} APPEND PROPERTY
		QT_ANDROID_EXTRA_LIBS ${CMAKE_BINARY_DIR}/sdl2/libSDL2.so)
	target_link_libraries(${target} PRIVATE log)
endfunction()
